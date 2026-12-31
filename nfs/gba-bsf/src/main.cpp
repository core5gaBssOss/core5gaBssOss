// GBA BSF, the bootstrapping server function (ADR-0911): TS 33.220 V19.1.0 with annex N, TS 33.223
// V19.0.0, TS 24.109 V19.0.0, TS 29.309 V19.1.0. A UE proves on Ub that it has the SIM; an
// application function (NAF) then gets a key from here that the UE has too. Serves
//
//   Ub (HTTP/1.1)               GET /                             HTTP Digest AKA, TS 24.109 4.2
//   {apiRoot}/nbsp-gba/v1       POST /bootstrapping-info-retrieval   N66
//                               POST /push-info-retrieval            N67
//
// from specs/5G_APIs-REL-19/TS29309_Nbsp_GBA.yaml, commit bca84b60a37773133bcae97e5c6c0d10a93b47b6,
// and uses the HSS (N65) or the UDM (N68), see subscribers.hpp.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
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
#include <spdlog/spdlog.h>

#include <chrono>
#include <memory>
#include <set>
#include <stop_token>
#include <string>
#include <thread>

#include "bootstrapping.hpp"
#include "naf_service.hpp"
#include "nf_config/nf_config.hpp"
#include "subscribers.hpp"
#include "ub_listener.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::Request;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake"
#endif

constexpr const char* kApiRoot = "/nbsp-gba/v1";

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port) {
    sbi_core::http2::Client http_client({.cert_path = CERTS_DIR "/gba-bsf/cert.pem",
                                         .key_path = CERTS_DIR "/gba-bsf/key.pem",
                                         .ca_path = CERTS_DIR "/ca/ca.crt",
                                         .verify = {}});
    constexpr int kHeartbeatSeconds = 30;
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "GBA_BSF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("nbsp-gba", "v1", "1.2.0", profile_ipv4, port)})},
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
            spdlog::info("gba-bsf: registered with NRF (HTTP {})", put_resp->status);
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("gba-bsf: NRF registration attempt failed, retrying in 2s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(2))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .profile = profile,
                                   .log_name = "gba-bsf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

int main() {
    sbi_core::init_logging("gba-bsf");
    sbi_core::init_tracing("gba-bsf");
    const auto config = nf_config::load("gba-bsf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "GBA_BSF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "GBA_BSF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "GBA_BSF_NRF_BASE_URL");
    const auto ub_address = nf_config::require<std::string>(config, "ub_bind_address");
    const auto ub_port = nf_config::require<unsigned short>(config, "ub_port", "GBA_BSF_UB_PORT");
    const auto key_seconds = nf_config::require<int>(config, "key_lifetime_seconds");
    const auto push_seconds = nf_config::require<int>(config, "push_key_max_seconds");
    const auto challenge_seconds = nf_config::require<int>(config, "challenge_seconds");
    const auto failures = nf_config::require<unsigned int>(config, "max_failures");
    const auto most = nf_config::require<std::size_t>(config, "max_keys");
    const auto timeout = nf_config::require<int>(config, "timeout_ms");
    const auto mnc_digits = nf_config::require<std::size_t>(config, "mnc_digits");
    const gba_bsf::SbiSubscribers::Config sources{
        .hss_base = nf_config::require<std::string>(config, "hss_base_url", "GBA_BSF_HSS_BASE_URL"),
        .udm_base = nf_config::require<std::string>(config, "udm_base_url", "GBA_BSF_UDM_BASE_URL"),
        .mnc_digits = mnc_digits,
        .timeout = std::chrono::milliseconds(timeout)};
    gba_bsf::Bootstrapping::Config rules;
    std::vector<gba_bsf::Naf> nafs;
    try {
        rules.names = nf_config::require<json>(config, "bsf_names").get<std::set<std::string>>();
        nafs = gba_bsf::nafs_of(nf_config::require<json>(config, "nafs"));
    } catch (const std::exception& e) {
        spdlog::critical("gba-bsf: bsf_names or nafs: {}", e.what());
        return 1;
    }
    if (rules.names.empty() || key_seconds < 1 || push_seconds < 1 || challenge_seconds < 1 ||
        failures < 1 || most < 1 || timeout < 1 || mnc_digits < 2 || mnc_digits > 3 ||
        (sources.hss_base.empty() && sources.udm_base.empty())) {
        spdlog::critical(
            "gba-bsf: bsf_names, a lifetime or limit, mnc_digits, or both hss_base_url "
            "and udm_base_url cannot be used");
        return 1;
    }
    rules.key_lifetime = std::chrono::seconds(key_seconds);
    rules.challenge_lifetime = std::chrono::seconds(challenge_seconds);
    rules.most_failures = failures;
    rules.most_sessions = most;
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "gba-bsf",
        nf_config::require<std::string>(config, "advertised_ipv4", "GBA_BSF_ADVERTISED_IPV4"),
        nrf_base);

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("gba-bsf");
    auto ub_total =
        meter->CreateUInt64Counter("gba_bsf_ub_requests_total", "Requests of UEs on Ub, by result");
    auto naf_total = meter->CreateUInt64Counter("gba_bsf_naf_requests_total",
                                                "Requests of NAFs, by operation and status");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    const sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/gba-bsf/cert.pem",
        .key_path = CERTS_DIR "/gba-bsf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::install_default_token_source(tls, nrf_base + "/oauth2/token", instance_id);
    gba_bsf::SbiSubscribers subscribers(sources, tls);
    gba_bsf::Bootstrapping bootstrapping(rules, subscribers);
    gba_bsf::NafService naf_service(
        std::move(nafs), std::chrono::seconds(push_seconds), bootstrapping, subscribers);

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, tls);
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }
    // TS 29.309 6.1.9: a token of the NRF for nbsp-gba.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required =
                nf_config::optional<bool>(config, "oauth2_required", "GBA_BSF_OAUTH2_REQUIRED")
                    .value_or(true),
            .nf_type = "GBA_BSF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  "5ba9a927-1d31-4c8e-8a10-000000000001")));
    using Operation = sbi_core::http2::Response (gba_bsf::NafService::*)(
        const Request&, gba_bsf::Clock::time_point);
    const auto add = [&](const char* path, const char* name, Operation operation) {
        server.add_route(
            "POST", std::string(kApiRoot) + path, [&, name, operation](const Request& req) {
                auto resp = (naf_service.*operation)(req, gba_bsf::Clock::now());
                naf_total->Add(1, {{"operation", name}, {"status", std::to_string(resp.status)}});
                resp.headers.emplace("cache-control", "no-store");
                return resp;
            });
    };
    add("/bootstrapping-info-retrieval",
        "bootstrapping-info",
        &gba_bsf::NafService::bootstrapping_info);
    add("/push-info-retrieval", "push-info", &gba_bsf::NafService::push_info);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();

    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4, port);
    try {
        const gba_bsf::UbListener ub(
            {.address = ub_address, .port = ub_port}, [&](const gba_bsf::UbRequest& req) {
                gba_bsf::UbResponse out;
                try {
                    out = bootstrapping.handle(req, gba_bsf::Clock::now());
                } catch (const std::exception& e) {
                    spdlog::error("gba-bsf: a request on Ub failed: {}", e.what());
                }
                ub_total->Add(1, {{"result", out.result}});
                return out;
            });
        spdlog::info("gba-bsf: listening on https://{}:{} and for UEs on http://{}:{}",
                     bind_address,
                     port,
                     ub_address,
                     ub.port());
        sbi_core::run_multi_threaded(ioc);
    } catch (const boost::system::system_error& e) {
        spdlog::critical(
            "gba-bsf: cannot listen on http://{}:{}: {}", ub_address, ub_port, e.what());
        return 1;
    }
    return 0;
}
