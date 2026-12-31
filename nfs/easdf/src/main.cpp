// EASDF, the function that answers the DNS queries of phones so that they find the nearest edge
// application server: TS 23.501 6.2.23 and TS 23.548 6.2.3 (ADR-0913). Generated from
// specs/5G_APIs-REL-19/TS29556_Neasdf_DNSContext.yaml and TS29556_Neasdf_BaselineDNSPattern.yaml
// (TS 29.556 V19.4.0, for the SMF: N88), commit bca84b60a37773133bcae97e5c6c0d10a93b47b6.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "TS29556_Neasdf_BaselineDNSPattern.hpp"
#include "TS29556_Neasdf_DNSContext.hpp"
#include "dns_server.hpp"
#include "nf_config/nf_config.hpp"
#include "resolver.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kContexts = "/neasdf-dnscontext/v1/dns-contexts";
constexpr const char* kPatternApi = "/neasdf-baselinednspattern/v1";

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       const json& dns_address,
                       std::uint16_t port) {
    sbi_core::http2::Client http_client({.cert_path = CERTS_DIR "/easdf/cert.pem",
                                         .key_path = CERTS_DIR "/easdf/key.pem",
                                         .ca_path = CERTS_DIR "/ca/ca.crt",
                                         .verify = {}});
    // ADR-0499 phase 3: the NRF takes heartbeats with a token only.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);
    constexpr int kHeartbeatSeconds = 30;
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "EASDF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        {"easdfInfoList", {{"1", {{"easdfN6IpAddressList", json::array({dns_address})}}}}},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("neasdf-dnscontext", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "neasdf-baselinednspattern", "v1", "1.2.0", profile_ipv4, port)})},
    };
    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        const auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("easdf: registered with NRF (HTTP {})", put_resp->status);
            sbi_core::clear_default_token_backoff();
            break;
        }
        // The NRF may start at the same time: soon again.
        spdlog::warn("easdf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(
                stop, std::chrono::milliseconds(put_resp.has_value() ? 5000 : 500))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .profile = profile,
                                   .log_name = "easdf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// Tells SMFs what phones ask. The reports of one context stay in order, and one slow SMF does not
// hold those of all the others. TS 33.501 13.4.1.0: a notification needs no token.
class Reporter {
public:
    explicit Reporter(sbi_core::http2::Client& client) : client_(client) {}

    void report(const std::string& context,
                const std::string& uri,
                const std::string& body,
                const std::function<void(const std::string&)>& gone) {
        auto& worker = workers_[std::hash<std::string>{}(context) % workers_.size()];
        if (!worker.try_post(
                [this, context, uri, body, gone] { send(context, uri, body, gone); })) {
            spdlog::error("easdf: too many reports wait, one to {} is lost", uri);
        }
    }

private:
    void send(const std::string& context,
              const std::string& uri,
              const std::string& body,
              const std::function<void(const std::string&)>& gone) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = uri;
        req.headers.emplace("content-type", "application/json");
        req.body = body;
        // Once more only: later the phone has its answer without the SMF.
        for (int attempt = 0; attempt < 2; ++attempt) {
            const auto resp = client_.send(req);
            if (resp.has_value() && resp->status >= 200 && resp->status < 300) {
                return;
            }
            if (resp.has_value() && resp->status == 404) {
                const auto problem = json::parse(resp->body, nullptr, false);
                if (problem.is_object() && problem.value("cause", json()) ==
                                               "DNS_CONTEXT_NOT_FOUND") { // TS 29.556 5.2.2.5
                    gone(context);
                }
                return;
            }
            spdlog::warn("easdf: report to {}: {}",
                         uri,
                         resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        }
    }
    sbi_core::http2::Client& client_;
    struct Worker : sbi_core::BoundedWorker {
        Worker() : BoundedWorker(2000) {}
    };
    std::array<Worker, 8> workers_; // last: ends before what it uses
};

Response problem_of(const easdf::Problem& problem) {
    const char* title = problem.status == 404   ? "Not Found"
                        : problem.status == 503 ? "Service Unavailable"
                                                : "Bad Request";
    return problem_response(problem.status, title, problem.detail, problem.cause);
}

Response no_content() {
    Response resp;
    resp.status = 204;
    return resp;
}

// Checks the body against the generated type and gives it as JSON.
template <typename T> std::optional<json> body_of(const Request& req, Response& err) {
    if (!sbi_core::http2::parse_json_body<T>(req, err).has_value()) {
        return std::nullopt;
    }
    return std::make_optional<json>(json::parse(req.body));
}

// "192.0.2.1", "192.0.2.1:5353" or "[2001:db8::1]:53".
std::optional<easdf::DnsServerAddress> server_of(const std::string& text) {
    easdf::DnsServerAddress out;
    out.address = easdf::address_of(text);
    if (!out.address.empty()) {
        return out;
    }
    const auto colon = text.rfind(':');
    if (colon == std::string::npos) {
        return std::nullopt;
    }
    auto host = text.substr(0, colon);
    if (host.starts_with('[') && host.ends_with(']')) {
        host = host.substr(1, host.size() - 2);
    }
    out.address = easdf::address_of(host);
    const auto port = std::strtoul(text.c_str() + colon + 1, nullptr, 10);
    if (out.address.empty() || port < 1 || port > 65535) {
        return std::nullopt;
    }
    out.port = static_cast<unsigned short>(port);
    return out;
}

} // namespace

int main() {
    sbi_core::init_logging("easdf");
    sbi_core::init_tracing("easdf");
    const auto config = nf_config::load("easdf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "EASDF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "EASDF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "EASDF_NRF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "EASDF_SELF_BASE_URL");

    easdf::DnsServer::Config dns;
    dns.listen = nf_config::require<std::vector<std::string>>(config, "dns_bind_addresses");
    dns.port = nf_config::require<unsigned short>(config, "dns_port", "EASDF_DNS_PORT");
    dns.timeout =
        std::chrono::milliseconds(nf_config::require<int>(config, "dns_server_timeout_ms"));
    std::vector<easdf::Network> phones;
    easdf::Resolver::Limits limits;
    limits.contexts = nf_config::require<std::size_t>(config, "max_contexts");
    limits.buffered = nf_config::require<std::size_t>(config, "max_buffered_messages");
    limits.buffer_time =
        std::chrono::milliseconds(nf_config::require<int>(config, "smf_answer_time_ms"));
    limits.answer_ttl = nf_config::require<std::uint32_t>(config, "answer_ttl_seconds");
    for (const auto& text : nf_config::require<std::vector<std::string>>(config, "dns_servers")) {
        const auto server = server_of(text);
        if (!server.has_value()) {
            spdlog::critical("easdf: dns_servers: {} is not an address", text);
            return 1;
        }
        dns.servers.push_back(*server);
    }
    for (const auto& text :
         nf_config::require<std::vector<std::string>>(config, "phone_networks")) {
        const auto network = easdf::network_of(text);
        if (!network.has_value()) {
            spdlog::critical("easdf: phone_networks: {} is not a network", text);
            return 1;
        }
        phones.push_back(*network);
    }
    if (dns.timeout.count() < 1 || limits.buffer_time.count() < 1) {
        spdlog::critical("easdf: dns_server_timeout_ms or smf_answer_time_ms cannot be used");
        return 1;
    }
    if (dns.servers.empty()) {
        spdlog::warn("easdf: no dns_servers, so only names with a rule of their own are answered");
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "easdf",
        nf_config::require<std::string>(config, "advertised_ipv4", "EASDF_ADVERTISED_IPV4"),
        nrf_base);
    // "auto": the address of the SBI.
    auto for_phones = nf_config::require<std::string>(
        config, "dns_address_for_phones", "EASDF_DNS_ADDRESS_FOR_PHONES");
    if (for_phones == "auto") {
        for_phones = profile_ipv4;
    }
    const auto for_phones_octets = easdf::address_of(for_phones);
    if (for_phones_octets.empty()) {
        spdlog::critical("easdf: dns_address_for_phones is not an address: {}", for_phones);
        return 1;
    }

    sbi_core::init_metrics(metrics_bind_address);
    auto queries_total = sbi_core::get_meter("easdf")->CreateUInt64Counter(
        "easdf_dns_queries_total", "DNS queries of phones, by result");
    auto reports_total = sbi_core::get_meter("easdf")->CreateUInt64Counter(
        "easdf_reports_total", "DNS messages reported to an SMF");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    const sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/easdf/cert.pem",
        .key_path = CERTS_DIR "/easdf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
        .verify = {},
    };
    sbi_core::http2::Client client(tls);
    client.set_token_source([](const std::string&) { return std::nullopt; });

    boost::asio::io_context ioc;
    std::unique_ptr<easdf::DnsServer> dns_server;
    std::unique_ptr<easdf::Resolver> resolver;
    auto reporter = std::make_unique<Reporter>(client);
    resolver = std::make_unique<easdf::Resolver>(
        easdf::Resolver::Outside{
            .ask =
                [&](const std::vector<easdf::Bytes>& servers,
                    const easdf::Bytes& query,
                    easdf::Resolver::Answered answered) {
                    dns_server->ask(servers, query, std::move(answered));
                },
            .report =
                [&](const std::string& context,
                    const std::string& uri,
                    const sbi_gen::DnsContextNotification& notification) {
                    reports_total->Add(1);
                    reporter->report(
                        context, uri, json(notification).dump(), [&](const std::string& id) {
                            spdlog::info("easdf: the SMF does not know DNS context {} any more",
                                         id);
                            static_cast<void>(resolver->remove(id));
                        });
                }},
        limits);
    try {
        dns_server = std::make_unique<easdf::DnsServer>(
            ioc,
            dns,
            [&](const easdf::Bytes& from,
                const easdf::Bytes& packet,
                easdf::DnsServer::Reply reply) {
                // Not a DNS server for everybody: it would serve attacks on others.
                if (std::ranges::none_of(phones,
                                         [&](const auto& network) { return network.has(from); })) {
                    queries_total->Add(1, {{"result", "not_a_phone"}});
                    return;
                }
                queries_total->Add(1, {{"result", "taken"}});
                resolver->query(from, packet, std::move(reply));
            });
    } catch (const std::exception& e) {
        spdlog::critical("easdf: no DNS server at port {}: {}", dns.port, e.what());
        return 1;
    }

    sbi_core::http2::Server server(ioc, bind_address, port, tls);
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "EASDF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }

    const json dns_address{{for_phones_octets.size() == 4 ? "ipv4Addr" : "ipv6Addr", for_phones}};
    std::mutex changes; // a PATCH reads and writes

    // Neasdf_DNSContext, TS 29.556 5.2.2.
    server.add_route("POST", kContexts, [&](const Request& req) {
        Response err;
        const auto data = body_of<sbi_gen::DnsContextCreateData>(req, err);
        if (!data.has_value()) {
            return err;
        }
        const auto id = resolver->create(*data);
        if (!id.has_value()) {
            return problem_of(id.error());
        }
        json created{
            {for_phones_octets.size() == 4 ? "easdfIpv4Addr" : "easdfIpv6Addr", for_phones}};
        if (data->contains("supportedFeatures")) {
            created["supportedFeatures"] = "0";
        }
        auto resp = Response::json(201, created.dump());
        resp.headers.emplace("location", self_base + kContexts + "/" + *id);
        return resp;
    });
    const auto one = std::string(kContexts) + "/{dnsContextId}";
    server.add_route("PUT", one, [&](const Request& req) {
        Response err;
        const auto data = body_of<sbi_gen::DnsContextCreateData>(req, err);
        if (!data.has_value()) {
            return err;
        }
        const std::lock_guard lock(changes);
        const auto problem = resolver->replace(req.path_params.at("dnsContextId"), *data);
        return problem.has_value() ? problem_of(*problem) : no_content();
    });
    server.add_route("PATCH", one, [&](const Request& req) {
        const std::lock_guard lock(changes);
        const auto& id = req.path_params.at("dnsContextId");
        const auto now = resolver->get(id);
        if (!now.has_value()) {
            return problem_of({404, "no DNS context " + id, "DNS_CONTEXT_NOT_FOUND"});
        }
        const auto changed = sbi_core::http2::apply_json_patch_body(req, *now);
        if (!changed.has_value()) {
            return changed.error();
        }
        const auto problem = resolver->replace(id, *changed);
        return problem.has_value() ? problem_of(*problem) : no_content();
    });
    server.add_route("DELETE", one, [&](const Request& req) {
        const auto& id = req.path_params.at("dnsContextId");
        return resolver->remove(id)
                   ? no_content()
                   : problem_of({404, "no DNS context " + id, "DNS_CONTEXT_NOT_FOUND"});
    });

    // Neasdf_BaselineDNSPattern, TS 29.556 5.3.2: an SMF names its patterns, with one segment or
    // more after its own ID.
    const auto patterns = std::string(kPatternApi) + "/base-dns-patterns/{smfId}/**";
    const auto key_of = [](const Request& req) {
        return req.path.substr(std::string(kPatternApi).size());
    };
    const auto no_pattern = [](const std::string& key) {
        return problem_of({404, "no " + key, "BASELINE_DNS_PATTERN_NOT_FOUND"});
    };
    server.add_route("PUT", patterns, [&, key_of](const Request& req) {
        Response err;
        const auto data = body_of<sbi_gen::BaseDnsPatternCreateData>(req, err);
        if (!data.has_value()) {
            return err;
        }
        const std::lock_guard lock(changes);
        const auto created = resolver->put_pattern(key_of(req), *data);
        if (!created.has_value()) {
            return problem_of(created.error());
        }
        if (!*created) {
            return no_content();
        }
        auto resp = Response::json(201, json::object().dump());
        resp.headers.emplace("location", self_base + req.path);
        return resp;
    });
    server.add_route("PATCH", patterns, [&, key_of, no_pattern](const Request& req) {
        const std::lock_guard lock(changes);
        const auto now = resolver->pattern(key_of(req));
        if (!now.has_value()) {
            return no_pattern(key_of(req));
        }
        const auto changed = sbi_core::http2::apply_json_patch_body(req, *now);
        if (!changed.has_value()) {
            return changed.error();
        }
        const auto done = resolver->put_pattern(key_of(req), *changed);
        return done.has_value() ? no_content() : problem_of(done.error());
    });
    server.add_route("DELETE", patterns, [&, key_of, no_pattern](const Request& req) {
        const std::lock_guard lock(changes);
        return resolver->remove_pattern(key_of(req)) ? no_content() : no_pattern(key_of(req));
    });

    boost::asio::steady_timer timer(ioc);
    std::function<void()> tick = [&] {
        timer.expires_after(std::chrono::milliseconds(100));
        timer.async_wait([&](const boost::system::error_code& stopped) {
            if (!stopped) {
                resolver->tick(easdf::Clock::now());
                tick();
            }
        });
    };
    tick();

    const std::jthread nrf_lifecycle(
        run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4, dns_address, std::uint16_t{port});
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("easdf: DNS at port {}, listening on https://{}:{}",
                 dns_server->port(),
                 bind_address,
                 port);
    sbi_core::run_multi_threaded(ioc);
    reporter.reset(); // before what it calls
    return 0;
}
