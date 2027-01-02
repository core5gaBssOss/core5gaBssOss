// nfs/msggw: the message gateways of the MSGin5G service (ADR-1107). They bring a message to a
// phone as an SMS, to another device through the platform it belongs to, and to all phones of an
// area as a cell broadcast; and what phones and devices answer to the applications. TS 23.554
// V19.8.0 5.3.4 and 8.6, TS 29.538 V19.4.0 clause 6.
//
// Generated from specs/5G_APIs-REL-19/TS29538_MSGG_L3GDelivery.yaml, TS29538_MSGG_N3GDelivery.yaml
// and TS29538_MSGG_BGDelivery.yaml, forge.3gpp.org REL-19, commit bca84b6. The MSGS_MSGDelivery
// API of the server is called here.
//
// DISCLOSED, not hidden:
//   * Phones get SMS only, not NIDD and no device trigger, and of 1 to 160 characters: a longer
//     payload is refused, the gateway does not cut it. A report to a phone goes nowhere.
//   * 3GPP leaves open how other devices get messages. Here it is a POST of our own JSON to the
//     platform of the devices, and the same back: docs/operations/messages-for-machines.md.
//   * A broadcast goes out as a warning of the CBCF, which has no other kind: phones show it as
//     one. No area is set as shipped. The message topic and the priority of it change nothing.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29538_MSGG_BGDelivery.hpp"
#include "TS29538_MSGG_L3GDelivery_grp.hpp" // DeliveryStatusReport is in this group
#include "TS29538_MSGG_N3GDelivery.hpp"
#include "gateway.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/msggw/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/msggw/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kOwn = "/msggw/v1"; // for the SMS centre and the platforms of devices

sbi_core::http2::TlsConfig msggw_tls() {
    return {.cert_path = CERTS_DIR "/msggw/cert.pem",
            .key_path = CERTS_DIR "/msggw/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(msggw_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "msggw",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("msggw: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("msggw: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

// Tokens for the servers that this one calls: they are all NF type AF, which the table of
// sbi-core does not know (TS 29.510 has no NF type for them).
class Tokens {
public:
    Tokens(std::string endpoint, std::string instance_id)
        : client_(msggw_tls()), endpoint_(std::move(endpoint)),
          instance_id_(std::move(instance_id)) {}

    std::optional<std::string> get(const std::string& api) {
        sbi_core::OAuth2Client* one = nullptr;
        {
            const std::scoped_lock lock(mutex_);
            auto& entry = all_[api];
            if (!entry) {
                entry = std::make_unique<sbi_core::OAuth2Client>(
                    client_, endpoint_, instance_id_, api, "AF");
            }
            one = entry.get();
        }
        const auto token = one->get_bearer_token();
        if (!token) {
            spdlog::warn("msggw: no access token for {}: {}", api, token.error());
            return std::nullopt;
        }
        return *token;
    }

    sbi_core::http2::Client& client() { return client_; }

private:
    sbi_core::http2::Client client_;
    const std::string endpoint_;
    const std::string instance_id_;
    std::mutex mutex_;
    std::map<std::string, std::unique_ptr<sbi_core::OAuth2Client>> all_;
};

Response refuse(const msggw::Refusal& refusal) {
    return problem_response(refusal.status,
                            refusal.status == 400   ? "Bad Request"
                            : refusal.status == 403 ? "Forbidden"
                            : refusal.status == 404 ? "Not Found"
                            : refusal.status == 503 ? "Service Unavailable"
                                                    : "Gateway Timeout",
                            refusal.why,
                            refusal.status == 400
                                ? std::optional<std::string>("MANDATORY_IE_INCORRECT")
                            : refusal.status == 503 ? std::optional<std::string>("NF_CONGESTION")
                                                    : std::nullopt);
}

} // namespace

int main() {
    sbi_core::init_logging("msggw");
    sbi_core::init_tracing("msggw");
    const auto config = nf_config::load("msggw", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "MSGGW_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "MSGGW_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MSGGW_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "msggw",
        nf_config::require<std::string>(config, "advertised_ipv4", "MSGGW_ADVERTISED_IPV4"),
        nrf_base);
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("msggw: ") + name + " must be at least 1");
        }
        return value;
    };
    std::atomic<std::shared_ptr<const msggw::Settings>> settings;
    if (auto read = msggw::parse_settings(config)) {
        settings = std::make_shared<const msggw::Settings>(*std::move(read));
    } else {
        nf_config::fatal("msggw: " + read.error());
    }
    const auto server_caller = nf_config::require<std::string>(config, "server_caller");
    const auto smsc_caller = nf_config::require<std::string>(config, "smsc_caller");

    auto valkey = nf_config::state_valkey(config, "MSGGW", "msggw");
    if (!valkey.has_value()) {
        nf_config::fatal("msggw: redis_url is needed, reports that wait are kept there");
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "MSGGW_STATE_NAME")
            .value_or("msggw"));
    sbi_core::init_metrics(metrics_bind_address);
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    const auto messages_total = sbi_core::get_meter("msggw")->CreateUInt64Counter(
        "msggw_messages_total", "Messages and reports, by operation and result");

    Tokens tokens(nrf_base + "/oauth2/token", instance_id);
    sbi_core::OAuth2Client smsc_token(
        tokens.client(), nrf_base + "/oauth2/token", instance_id, "smsc-admin", "SMS_IWMSC");
    sbi_core::http2::Client client(msggw_tls());
    client.set_timeouts(std::chrono::seconds(3),
                        std::chrono::seconds(at_least_1("device_answer_seconds")));
    const msggw::Peers peers{
        .server_base =
            nf_config::require<std::string>(config, "msgin5g_base_url", "MSGGW_MSGIN5G_BASE_URL"),
        .smsc_base =
            nf_config::require<std::string>(config, "smsc_base_url", "MSGGW_SMSC_BASE_URL"),
        .broadcast_base =
            nf_config::require<std::string>(config, "cbcf_base_url", "MSGGW_CBCF_BASE_URL"),
        .ask = [&](const std::string& url, const json& body) -> std::optional<msggw::Answer> {
            sbi_core::http2::ClientRequest out;
            out.method = body.is_null() ? "GET" : "POST";
            out.url = url;
            // The platforms of devices and the CBCF know this gateway by its certificate.
            std::optional<std::string> token;
            if (url.contains("/msgs-msgdelivery/")) {
                token = tokens.get("msgs-msgdelivery");
            } else if (url.contains("/smsc-admin/")) {
                if (const auto one = smsc_token.get_bearer_token()) {
                    token = *one;
                } else {
                    spdlog::warn("msggw: no access token for the SMS centre: {}", one.error());
                }
            }
            if (token) {
                out.headers.emplace("authorization", "Bearer " + *token);
            }
            if (!body.is_null()) {
                out.headers.emplace("content-type", "application/json");
                out.body = body.dump();
            }
            const auto resp = client.send(out);
            if (!resp) {
                spdlog::warn("msggw: no answer: {}", resp.error());
                return std::nullopt;
            }
            return msggw::Answer{.status = static_cast<int>(resp->status),
                                 .body = json::parse(resp->body, nullptr, false)};
        }};
    std::optional<msggw::Reports> reports;
    try {
        reports.emplace(*state.map("reports"),
                        static_cast<std::size_t>(at_least_1("max_waiting_reports")),
                        std::chrono::seconds(at_least_1("sms_report_seconds")),
                        std::chrono::seconds(at_least_1("max_report_seconds")),
                        peers);
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("msggw: it cannot start: ") + e.what());
    }

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, msggw_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "AF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }
    // By its certificate.
    const auto is = [](const Request& req, const std::string& name) {
        return !name.empty() && name != "localhost" &&
               (req.peer_cert_cn == name ||
                std::ranges::find(req.peer_cert_dns_names, name) != req.peer_cert_dns_names.end());
    };
    const auto answer = [&messages_total](const std::string& operation, const msggw::Done& done) {
        messages_total->Add(1, {{"operation", operation}, {"result", done ? "ok" : "refused"}});
        if (!done) {
            spdlog::info("msggw: {}: {}", operation, done.error().why);
            return refuse(done.error());
        }
        Response resp;
        resp.status = 204;
        return resp;
    };
    const auto from_server = [&](const std::string& path, auto type, auto handler) {
        server.add_route("POST", path, [&, path, type, handler](const Request& req) {
            if (!is(req, server_caller)) {
                return refuse({403, "only the MSGin5G server sends messages here", ""});
            }
            Response no;
            const auto body =
                sbi_core::http2::parse_json_body<std::decay_t<decltype(type)>>(req, no);
            return body.has_value() ? answer(path, handler(json(*body), *settings.load())) : no;
        });
    };
    const auto wants_report = [](const json& message) {
        return message.value("delivStReqInd", false);
    };

    // --- MSGG_L3GDelivery, TS 29.538 6.2 and 9.1 ---
    from_server("/msgg-l3gdelivery/v1/deliver-message",
                sbi_gen::L3gMessageDelivery{},
                [&](const json& message, const msggw::Settings& now) -> msggw::Done {
                    const auto id = msggw::send_sms(now, peers, message);
                    if (!id) {
                        return tl::unexpected(id.error());
                    }
                    if (wants_report(message)) {
                        reports->expect_sms(*id, message);
                    }
                    return {};
                });
    from_server("/msgg-l3gdelivery/v1/deliver-report",
                sbi_gen::DeliveryStatusReport{},
                [](const json&, const msggw::Settings&) -> msggw::Done { return {}; });

    // --- MSGG_N3GDelivery, 6.3 and 9.2 ---
    from_server("/msgg-n3gdelivery/v1/deliver-message",
                sbi_gen::N3gMessageDelivery{},
                [&](const json& message, const msggw::Settings& now) -> msggw::Done {
                    auto done = msggw::send_to_device(now, peers, message);
                    const auto to = message.at("destAddr").at("addr").get<std::string>();
                    const auto platform = now.platforms.find(to.substr(to.rfind('@') + 1));
                    if (done && wants_report(message) && platform != now.platforms.end() &&
                        !platform->second.reports) {
                        reports->send(msggw::report_on(message, ""));
                    }
                    return done;
                });
    from_server("/msgg-n3gdelivery/v1/deliver-report",
                sbi_gen::DeliveryStatusReport{},
                [&](const json& report, const msggw::Settings& now) {
                    return msggw::report_to_device(now, peers, report);
                });

    // --- MSGG_BGDelivery, 6.4 and 9.3 ---
    from_server("/msgg-bgdelivery/v1/deliver-message",
                sbi_gen::BgMessageDelivery{},
                [&](const json& message, const msggw::Settings& now) {
                    auto done = msggw::send_broadcast(now, peers, message, msggw::Clock::now());
                    if (done && wants_report(message)) {
                        reports->send(msggw::report_on(message, ""));
                    }
                    return done;
                });

    // --- Our own, for who is not part of 3GPP: known by their certificates, not by tokens ---
    const auto from_outside = [&](const std::string& path, auto handler) {
        server.add_route(
            "POST",
            kOwn + path,
            [&, path, handler](const Request& req) {
                const auto body = json::parse(req.body, nullptr, false);
                if (!body.is_object()) {
                    return refuse({400, "the body must be a JSON object", ""});
                }
                try {
                    return answer(path, handler(req, body, *settings.load()));
                } catch (const json::exception& e) {
                    return refuse({400, e.what(), ""});
                }
            },
            sbi_core::http2::RouteAuth::None);
    };
    from_outside("/sms", [&](const Request& req, const json& sms, const msggw::Settings& now) {
        return is(req, smsc_caller) ? msggw::sms_from_phone(now, peers, sms)
                                    : msggw::Done(tl::unexpected(msggw::Refusal{
                                          403, "only the SMS centre sends SMS here", ""}));
    });
    from_outside("/messages",
                 [&](const Request& req, const json& message, const msggw::Settings& now) {
                     return msggw::message_from_device(
                         now, peers, [&](const auto& name) { return is(req, name); }, message);
                 });
    from_outside("/reports",
                 [&](const Request& req, const json& report, const msggw::Settings& now) {
                     return msggw::report_from_device(
                         now, peers, [&](const auto& name) { return is(req, name); }, report);
                 });

    const auto live_settings = nf_config::on_change(
        {"sms_domain", "application_numbers", "device_platforms", "broadcast_areas"},
        [&settings](const json& changed) {
            auto read = msggw::parse_settings(changed);
            if (!read) {
                throw std::runtime_error(read.error());
            }
            settings = std::make_shared<const msggw::Settings>(*std::move(read));
            spdlog::info("msggw: the numbers, platforms and areas are new");
        });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& changed) {
            sbi_core::apply_common_settings(server, changed);
        });
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "AF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", 30},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("msgg-l3gdelivery", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("msgg-n3gdelivery", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "msgg-bgdelivery", "v1", "1.1.0", profile_ipv4, port)})}};
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("msggw: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
