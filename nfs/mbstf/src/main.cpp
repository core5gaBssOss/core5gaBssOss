// nfs/mbstf: the MBSTF (ADR-1098), which takes the files and streams of a content provider in and
// sends them to the MB-UPF for all phones of a broadcast. TS 26.502 V19 4.2.3 and 6, TS 26.517 V19
// 6 and 7.
//
// Generated from specs/5G_APIs-REL-19/TS29581_Nmbstf_DistSession.yaml (TS 29.581 V19),
// forge.3gpp.org REL-19, commit bca84b6.
//
// DISCLOSED, not hidden: no mode STREAMING (DASH), no forward error correction, no object repair,
// no MBMS-GW, IPv4 only, objects over HTTPS only and without redirects.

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
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "TS29580_Nmbsf_MBSUserDataIngestSession_grp.hpp" // TS 29.581 is in this group
#include "content_source.hpp"
#include "dist_sessions.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/mbstf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/mbstf/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kSessions = "/nmbstf-distsession/v1/dist-sessions";
constexpr const char* kObjects = "/mbstf-objects/v1/"; // reference point Nmb8, not an SBI API

sbi_core::http2::TlsConfig mbstf_tls() {
    return {.cert_path = CERTS_DIR "/mbstf/cert.pem",
            .key_path = CERTS_DIR "/mbstf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(mbstf_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "mbstf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("mbstf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("mbstf: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

// Throws std::runtime_error for settings that cannot be used.
mbstf::ContentRules rules_of(const json& settings) {
    mbstf::ContentRules out{.hosts = settings.at("content_hosts").get<std::vector<std::string>>(),
                            .most_octets =
                                settings.at("max_object_mbytes").get<std::size_t>() * 1'000'000};
    if (out.most_octets == 0) {
        throw std::runtime_error("max_object_mbytes must be at least 1");
    }
    return out;
}

Response refuse(const mbstf::Refusal& refusal) {
    return problem_response(refusal.status,
                            refusal.status == 400   ? "Bad Request"
                            : refusal.status == 403 ? "Forbidden"
                            : refusal.status == 404 ? "Not Found"
                                                    : "Internal Server Error",
                            refusal.why,
                            refusal.cause);
}

} // namespace

int main() {
    sbi_core::init_logging("mbstf");
    sbi_core::init_tracing("mbstf");
    const auto config = nf_config::load("mbstf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "MBSTF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "MBSTF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MBSTF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "mbstf",
        nf_config::require<std::string>(config, "advertised_ipv4", "MBSTF_ADVERTISED_IPV4"),
        nrf_base);
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("mbstf: ") + name + " must be at least 1");
        }
        return value;
    };

    auto valkey = nf_config::state_valkey(config, "MBSTF", "mbstf");
    if (!valkey.has_value()) {
        nf_config::fatal("mbstf: redis_url is needed, the sessions are kept there");
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "MBSTF_STATE_NAME")
            .value_or("mbstf"));
    sbi_core::init_metrics(metrics_bind_address);
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());

    // The own address comes from the SBI by itself; the data of providers can have another one.
    const auto ingest = nf_config::require<std::string>(config, "ingest_address");
    const auto own = mbstf::ipv4_of(ingest == "auto" ? profile_ipv4 : ingest);
    if (!own.has_value()) {
        nf_config::fatal("mbstf: ingest_address is auto or an IPv4 address");
    }
    const auto first_port = at_least_1("first_ingest_port");
    const auto symbol = at_least_1("flute_packet_octets");
    const auto most = at_least_1("max_sessions");
    if (first_port + most > 65536 || symbol < 64 || symbol > 1400) {
        nf_config::fatal("mbstf: first_ingest_port and max_sessions need ports below 65536, and "
                         "flute_packet_octets is 64 to 1400");
    }
    mbstf::DistSessions::Settings settings{
        .most = static_cast<std::size_t>(most),
        .work = {.own = *own,
                 .first_port = static_cast<std::uint16_t>(first_port),
                 .last_port = static_cast<std::uint16_t>(first_port + most - 1),
                 .symbol_length = static_cast<std::uint16_t>(symbol),
                 .table_again = std::chrono::milliseconds(at_least_1("file_table_interval_ms")),
                 .carousel = std::chrono::milliseconds(at_least_1("carousel_interval_ms")),
                 .silent = std::chrono::seconds(at_least_1("silent_provider_seconds")),
                 .fetch_again = std::chrono::seconds(at_least_1("fetch_retry_seconds")),
                 .most_objects = static_cast<std::size_t>(at_least_1("max_objects_per_session"))},
        .push_base = "https://" + profile_ipv4 + ":" + std::to_string(port) + kObjects};

    // Without tokens: what follows are the servers of providers, and notifications (TS 33.501
    // 13.4.1.0).
    sbi_core::http2::Client outside(mbstf_tls());
    outside.set_timeouts(std::chrono::seconds(3),
                         std::chrono::seconds(at_least_1("fetch_timeout_seconds")));
    std::optional<mbstf::ContentSource> source;
    std::optional<ue_tracking::Mailbox> news;
    std::optional<mbstf::DistSessions> sessions;
    try {
        source.emplace(outside, rules_of(config));
        news.emplace(
            *state.map("subscriptions"),
            ue_tracking::Mailbox::Settings{
                .most = static_cast<std::size_t>(at_least_1("max_subscriptions")),
                .longest = std::chrono::seconds(at_least_1("max_subscription_seconds")),
                .most_waiting = static_cast<std::size_t>(at_least_1("max_waiting_notifications")),
                .again = std::chrono::milliseconds(at_least_1("notification_retry_ms"))},
            [&outside](const std::string&, const std::string& uri, const json& notification) {
                sbi_core::http2::ClientRequest out;
                out.method = "POST";
                out.url = uri;
                out.headers.emplace("content-type", "application/json");
                out.body = notification.dump();
                const auto resp = outside.send(out);
                return resp.has_value() && resp->status < 300;
            },
            [](const std::string&, const json& some) { return mbstf::status_notification(some); });
        sessions.emplace(*state.map("sessions"),
                         settings,
                         *news,
                         [&source](const std::string& url) { return source->get(url); });
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbstf: it cannot start: ") + e.what());
    }

    const auto meter = sbi_core::get_meter("mbstf");
    const auto requests_total = meter->CreateUInt64Counter(
        "mbstf_requests_total", "Requests to the MBSTF, by operation and result");
    const auto observe = [&sessions](opentelemetry::metrics::ObservableInstrument& instrument,
                                     opentelemetry::metrics::ObservableCallbackPtr read) {
        instrument.AddCallback(read, &*sessions);
    };
    using Counts = mbstf::DistSessions;
    const auto sessions_now = meter->CreateInt64ObservableGauge(
        "mbstf_sessions", "Distribution sessions that there are now");
    observe(*sessions_now, [](opentelemetry::metrics::ObserverResult result, void* of) {
        opentelemetry::nostd::get<opentelemetry::nostd::shared_ptr<
            opentelemetry::metrics::ObserverResultT<std::int64_t>>>(result)
            ->Observe(static_cast<std::int64_t>(static_cast<Counts*>(of)->counts().sessions));
    });
    const auto octets = meter->CreateInt64ObservableCounter("mbstf_octets_sent_total",
                                                            "Octets that were sent to the MB-UPF");
    observe(*octets, [](opentelemetry::metrics::ObserverResult result, void* of) {
        opentelemetry::nostd::get<opentelemetry::nostd::shared_ptr<
            opentelemetry::metrics::ObserverResultT<std::int64_t>>>(result)
            ->Observe(static_cast<std::int64_t>(static_cast<Counts*>(of)->counts().octets));
    });
    const auto dropped = meter->CreateInt64ObservableCounter(
        "mbstf_packets_dropped_total",
        "Packets of providers that were not sent: of a stranger, before the start, or broken");
    observe(*dropped, [](opentelemetry::metrics::ObserverResult result, void* of) {
        opentelemetry::nostd::get<opentelemetry::nostd::shared_ptr<
            opentelemetry::metrics::ObserverResultT<std::int64_t>>>(result)
            ->Observe(static_cast<std::int64_t>(static_cast<Counts*>(of)->counts().dropped));
    });

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, mbstf_tls());
    server.set_max_body_bytes(rules_of(config).most_octets);
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "MBSTF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }
    const auto route = [&](const char* method,
                           const std::string& path,
                           const std::string& operation,
                           auto handler) {
        server.add_route(method, path, [&requests_total, operation, handler](const Request& req) {
            auto resp = handler(req);
            requests_total->Add(
                1, {{"operation", operation}, {"result", resp.status < 300 ? "ok" : "refused"}});
            return resp;
        });
    };
    const auto api_root = "https://" + profile_ipv4 + ":" + std::to_string(port);
    const auto created = [&api_root](const std::string& path, const json& body) {
        auto resp = Response::json(201, body.dump());
        resp.headers.emplace("location", api_root + path);
        return resp;
    };
    const auto nothing = [] {
        Response resp;
        resp.status = 204;
        return resp;
    };
    const auto one_session = std::string(kSessions) + "/{distSessionRef}";
    const auto subscriptions = one_session + "/subscriptions";
    const auto path_of = [](const Request& req) {
        return std::string(kSessions) + "/" + req.path_params.at("distSessionRef");
    };

    // Nmbstf_MBSDistributionSession, TS 29.581 5.2.2.
    route("POST", kSessions, "create", [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::CreateReqData_Nmbstf_DistSession>(req, no);
        if (!body.has_value()) {
            return no;
        }
        auto made = sessions->create(req.token_sub, json(body->distSession));
        if (!made.has_value()) {
            return refuse(made.error());
        }
        const auto at = std::string(kSessions) + "/" + made->ref;
        if (made->session.contains("distSessionSubscription")) {
            auto& uri = made->session["distSessionSubscription"]["distSessionSubscUri"];
            uri = api_root + at + "/subscriptions/" + uri.get<std::string>();
        }
        return created(at, {{"distSession", made->session}});
    });
    route("GET", one_session, "retrieve", [&](const Request& req) {
        const auto one = sessions->get(req.token_sub, req.path_params.at("distSessionRef"));
        return one.has_value() ? Response::json(200, one->dump()) : refuse(one.error());
    });
    route("PATCH", one_session, "update", [&](const Request& req) {
        const auto changes = sbi_core::http2::parse_json_patch_body(req);
        if (!changes.has_value()) {
            return changes.error();
        }
        const auto after =
            sessions->update(req.token_sub, req.path_params.at("distSessionRef"), *changes);
        return after.has_value() ? Response::json(200, after->dump()) : refuse(after.error());
    });
    route("DELETE", one_session, "destroy", [&](const Request& req) {
        const auto no = sessions->destroy(req.token_sub, req.path_params.at("distSessionRef"));
        return no.has_value() ? refuse(*no) : nothing();
    });
    route("POST", subscriptions, "subscribe", [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::StatusSubscribeReqData_Nmbstf_DistSession>(
                req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = sessions->subscribe(
            req.token_sub, req.path_params.at("distSessionRef"), json(body->subscription));
        return made.has_value() ? created(path_of(req) + "/subscriptions/" + made->ref,
                                          {{"subscription", made->session}})
                                : refuse(made.error());
    });
    route("PATCH",
          subscriptions + "/{subscriptionId}",
          "subscription_change",
          [&](const Request& req) {
              const auto changes = sbi_core::http2::parse_json_patch_body(req);
              if (!changes.has_value()) {
                  return changes.error();
              }
              const auto after = sessions->change_subscription(req.token_sub,
                                                               req.path_params.at("distSessionRef"),
                                                               req.path_params.at("subscriptionId"),
                                                               *changes);
              return after.has_value() ? Response::json(200, after->dump()) : refuse(after.error());
          });
    route("DELETE", subscriptions + "/{subscriptionId}", "unsubscribe", [&](const Request& req) {
        const auto no = sessions->unsubscribe(req.token_sub,
                                              req.path_params.at("distSessionRef"),
                                              req.path_params.at("subscriptionId"));
        return no.has_value() ? refuse(*no) : nothing();
    });

    // What a provider pushes (TS 26.502 6.1). It has no token of the NRF: the address that its
    // session got is the secret, and the server asks everyone for a certificate.
    server.add_route(
        "PUT",
        std::string(kObjects) + "{key}/{name}",
        [&](const Request& req) {
            const auto header = [&req](const char* name) {
                const auto it = req.headers.find(name);
                return it != req.headers.end() ? it->second : std::string{};
            };
            const bool taken = sessions->push(req.path_params.at("key"),
                                              req.path_params.at("name"),
                                              {.content = {req.body.begin(), req.body.end()},
                                               .type = header("content-type"),
                                               .etag = header("etag")});
            requests_total->Add(1, {{"operation", "object"}, {"result", taken ? "ok" : "refused"}});
            return taken ? nothing()
                         : problem_response(404,
                                            "Not Found",
                                            "no session takes this object",
                                            "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        },
        sbi_core::http2::RouteAuth::None);

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "MBSTF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices",
                        json::array({sbi_core::nrf::service_entry(
                            "nmbstf-distsession", "v1", "1.2.1", profile_ipv4, port)})}};
    const auto live_rules = nf_config::on_change({"content_hosts", "max_object_mbytes"},
                                                 [&source, &server](const json& changed) {
                                                     const auto rules = rules_of(changed);
                                                     source->set(rules);
                                                     server.set_max_body_bytes(rules.most_octets);
                                                 });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& changed) {
            sbi_core::apply_common_settings(server, changed);
        });
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("mbstf: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
