// nfs/scp: SCP (Service Communication Proxy), Nscp_EventExposure service. Source:
// specs/5G_APIs-REL-19/TS29570_Nscp_EventExposure.yaml (v1.0.1), commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6. This project's twelfth NF, fourth built under the
// continuous move-to-next-NF process (docs/DECISIONS.md ADR-0184).
//
// The SCP's defining role, forwarding the messages of other NFs (TS 29.500 6.10, models C and D of
// TS 23.501 Annex E), is in relay.hpp since ADR-0883; ADR-0186 had left it out. An NF uses it once
// its config has `scp_base_url` (sbi_core/indirect.hpp).
//
// Also here: `Nscp_EventExposure`, the one real YAML-backed SCP service that exists as
// an actual origin-server REST API (SCP's own operational-statistics exposure to subscribers --
// e.g. request/response counts, failure causes, reselection stats an SCP instance would report
// about its own forwarding activity). All 3 real operations:
//   POST  {apiRoot}/subscriptions                  CreateSubscription
//   PATCH {apiRoot}/subscriptions/{subscriptionId}  ModifySubscription
//   DELETE {apiRoot}/subscriptions/{subscriptionId} DeleteSubscription
// Plus the real `onScpEventExposureNotification` callback CreateSubscription's own POST declares.
//
// Disclosed gap: `onScpEventExposureNotification` is never sent. The subscriptions are stored, but
// the relay does not gather `ScpSignallingInfo` (counts, failure causes, reselections) for them.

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
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

#include "TS29570_Nscp_EventExposure.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "relay.hpp"
#include "stores.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/scp/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/scp/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "SCP";
constexpr const char* kApiRoot = "/nscp-ee/v1";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/ausf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019).
// The thread is a std::jthread that main() stops and joins before it returns, as the UDR's
// (ADR-0757): detached, it could still be inside OpenSSL while the exit handlers freed OpenSSL's
// locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& scp_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/scp/cert.pem",
        .key_path = CERTS_DIR "/scp/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client http_client(std::move(client_tls));

    for (int attempt = 0; attempt < 300; ++attempt) {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = nrf_base + "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000000";
        if (http_client.send(probe).has_value()) {
            break;
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            return;
        }
    }

    // ADR-0499 phase 3: tokens on this client only -- a relay must not put its own token on
    // the requests it forwards.
    sbi_core::TokenSource nrf_tokens(http_client, nrf_base + "/oauth2/token", scp_instance_id);
    sbi_core::attach_tokens(http_client, nrf_tokens);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", scp_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    // Every service with routes here, with info.version of its YAML: others find this NF by them,
    // and the NRF grants a token only for a service in the list.
    for (const auto& [name, version, full] : {std::array{"nscp-ee", "v1", "1.0.1"}}) {
        profile["nfServices"].push_back(
            sbi_core::nrf::service_entry(name, version, full, profile_ipv4, port));
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + scp_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("scp: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            nrf_tokens.clear_backoff();
            break;
        }
        spdlog::warn("scp: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = scp_instance_id,
                                   .profile = profile,
                                   .log_name = "scp",
                                   .on_registered = [&nrf_tokens] { nrf_tokens.clear_backoff(); }},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

int main() {
    sbi_core::init_logging("scp");
    sbi_core::init_tracing("scp");

    // ADR-0077 (user-directed, mandatory, project-wide): no DB URL/connection/deployment
    // parameter may be a hardcoded literal default in source -- real values live in the
    // checked-in config/scp.json, with an env var override per key still available.
    const auto config = nf_config::load("scp", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "SCP_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "scp",
        nf_config::require<std::string>(config, "advertised_ipv4", "SCP_ADVERTISED_IPV4"),
        nrf_base);

    sbi_core::init_metrics(metrics_bind_address);

    const std::string scp_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("scp: starting, nfInstanceId={}", scp_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/scp/cert.pem",
        .key_path = CERTS_DIR "/scp/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // ADR-1111: what this function knows is there after a restart.
    nf_config::NfState state(
        nf_config::state_valkey(config, "SCP", "scp"),
        nf_config::optional<std::string>(config, "state_name", "SCP_STATE_NAME").value_or("scp"));
    scp::ScpEventSubscriptionStore subscriptions{state.map("subscriptions"), state.first_id()};

    auto meter = sbi_core::get_meter("scp");
    auto sub_create_counter =
        meter->CreateUInt64Counter("scp_ee_sub_create_total", "Total CreateSubscription calls");
    auto sub_modify_counter =
        meter->CreateUInt64Counter("scp_ee_sub_modify_total", "Total ModifySubscription calls");
    auto sub_delete_counter =
        meter->CreateUInt64Counter("scp_ee_sub_delete_total", "Total DeleteSubscription calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service (the
    // apiName's scope) unless `oauth2_required` is false. What is relayed is not checked here: its
    // token is for the producer.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "SCP_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = scp_instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));

    // P15 / P4.12 (ADR-0280): optional TPS ceiling from this NF's own config (`max_tps`,
    // `tps_burst`), overridable per deployment via SBI_MAX_TPS. Absent means unlimited, so this
    // changes nothing until an operator opts in.
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
        spdlog::info("TPS ceiling active: {} req/s sustained, burst {}",
                     tps_limit.sustained_tps,
                     tps_limit.burst > 0.0 ? tps_limit.burst : tps_limit.sustained_tps);
    }

    // --- Nscp_EventExposure: subscriptions ---

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/subscriptions",
        [&subscriptions, &sub_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::ScpEventExposureSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }

            sub_create_counter->Add(1);
            const auto id = subscriptions.create(json(*body));

            sbi_gen::ScpEventExposureSubsResp resp_body;
            resp_body.expiryTime = body->expiry;

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kApiRoot) + "/subscriptions/" + id);
            resp.body = json(resp_body).dump();
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kApiRoot) + "/subscriptions/{subscriptionId}",
        [&subscriptions, &sub_modify_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            json patch_ops;
            try {
                patch_ops = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            auto patched = subscriptions.patch(id, patch_ops);
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            sub_modify_counter->Add(1);

            sbi_gen::ScpEventExposureSubsResp resp_body;
            try {
                resp_body.expiryTime = patched->get<sbi_gen::ScpEventExposureSubscription>().expiry;
            } catch (const json::exception&) {
                // Real, disclosed: a patch that produces a document no longer matching
                // ScpEventExposureSubscription's own shape still succeeded as a raw RFC 6902
                // patch (same precedent as nfs/nrf's NfRegistry::apply_patch) -- the response is
                // just missing the optional expiryTime echo in that case, not an error.
            }
            return sbi_core::http2::Response::json(200, json(resp_body).dump());
        });

    server.add_route("DELETE",
                     std::string(kApiRoot) + "/subscriptions/{subscriptionId}",
                     [&subscriptions, &sub_delete_counter](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         if (!subscriptions.remove(id)) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No subscription " + id,
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sub_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Indirect communication (ADR-0883): every other path is for somebody else. ---

    const auto fqdn = nf_config::require<std::string>(config, "fqdn", "SCP_FQDN");
    const auto relay_threads = nf_config::require<int>(config, "relay_threads");
    if (relay_threads < 16 || relay_threads > 1024) {
        nf_config::fatal("scp: relay_threads must be 16 to 1024");
    }
    const sbi_core::http2::TlsConfig relay_tls{
        .cert_path = CERTS_DIR "/scp/cert.pem",
        .key_path = CERTS_DIR "/scp/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client target_client(relay_tls); // no token of its own, see relay.hpp
    sbi_core::http2::Client nrf_client(relay_tls);
    sbi_core::TokenSource nrf_tokens(nrf_client, nrf_base + "/oauth2/token", scp_instance_id);
    sbi_core::attach_tokens(nrf_client, nrf_tokens);
    scp::Relay relay(
        {.fqdn = fqdn,
         .nrf_base = nrf_base,
         .max_in_flight = static_cast<std::size_t>(relay_threads) - 8},
        [&target_client](const auto& r) { return target_client.send(r); },
        [&nrf_client](const auto& r) { return nrf_client.send(r); });
    auto relayed_counter = meter->CreateUInt64Counter(
        "scp_relayed_total", "Requests of other NFs, by the status they were answered with");
    server.add_route(
        "*",
        "/**",
        [&relay, &relayed_counter](const sbi_core::http2::Request& req) {
            auto resp = relay.handle(req);
            relayed_counter->Add(1, {{"status", std::to_string(resp.status)}});
            return resp;
        },
        sbi_core::http2::RouteAuth::None);
    // Each relayed request keeps a thread while its target works on it.
    ::setenv("SBI_WORKER_THREADS", std::to_string(relay_threads).c_str(), 0);

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle, scp_instance_id, nrf_base, profile_ipv4, port);

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("scp: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("scp: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
