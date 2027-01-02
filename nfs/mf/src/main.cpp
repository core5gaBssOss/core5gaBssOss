// nfs/mf: the Media Function (ADR-1104). The data channels of calls end here, or go through:
// between phones, towards the DCSF (MDC1) and towards applications (MDC2). TS 23.228 V19.8.0
// AC.2.2.3 and AC.6.
//
// Generated from specs/5G_APIs-REL-19/TS29176_Nmf_MRM.yaml (TS 29.176 V19.7.0),
// forge.3gpp.org REL-19, commit bca84b6.
//
// DISCLOSED, not hidden: data channels only, no sound, no pictures, no AR, no avatars. No ICE, IPv4
// only. The connections are in this process, so its contexts end with it.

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

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29175_Nimsas_ImsSessionManagement_grp.hpp" // TS 29.176 is in this group
#include "data_channel/engine.hpp"
#include "http_lines.hpp"
#include "media_contexts.hpp"
#include "nf_config/nf_config.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/mf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/mf/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kContexts = "/nmf-mrm/v1/contexts";

sbi_core::http2::TlsConfig mf_tls() {
    return {.cert_path = CERTS_DIR "/mf/cert.pem",
            .key_path = CERTS_DIR "/mf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(mf_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "mf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("mf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("mf: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response refuse(const mf::Refusal& refusal) {
    return problem_response(refusal.status,
                            refusal.status == 400   ? "Bad Request"
                            : refusal.status == 403 ? "Forbidden"
                            : refusal.status == 404 ? "Not Found"
                            : refusal.status == 409 ? "Conflict"
                                                    : "Internal Server Error",
                            refusal.why,
                            refusal.cause);
}

} // namespace

int main() {
    sbi_core::init_logging("mf");
    sbi_core::init_tracing("mf");
    const auto config = nf_config::load("mf", CONFIG_DIR);
    const auto port = nf_config::require<std::uint16_t>(config, "port", "MF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "mf",
        nf_config::require<std::string>(config, "advertised_ipv4", "MF_ADVERTISED_IPV4"),
        nrf_base);
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("mf: ") + name + " must be at least 1");
        }
        return value;
    };
    const auto address = [&](const char* name) {
        auto value = nf_config::require<std::string>(config, name);
        return value == "auto" ? profile_ipv4 : value;
    };
    sbi_core::init_metrics(
        nf_config::require<std::string>(config, "metrics_bind_address", "MF_METRICS_BIND_ADDRESS"));

    const auto first_port = at_least_1("first_media_port");
    const auto ports = at_least_1("media_ports");
    if (first_port + ports > 65536) {
        nf_config::fatal("mf: first_media_port and media_ports need ports below 65536");
    }
    std::optional<data_channel::Certificate> certificate;
    std::optional<data_channel::Engine> engine;
    std::optional<mf::HttpLines> lines;
    std::optional<mf::MediaContexts> contexts;
    try {
        certificate.emplace();
        const auto most_octets = static_cast<std::size_t>(at_least_1("max_message_octets"));
        engine.emplace(
            *certificate,
            data_channel::Engine::Settings{
                .most_octets = most_octets,
                .most_waiting = most_octets * 4,
                .longest_setup = std::chrono::seconds(at_least_1("connection_setup_seconds")),
                .heartbeat = std::chrono::seconds(at_least_1("heartbeat_seconds"))});
        lines.emplace(*certificate);
        contexts.emplace(
            mf::MediaContexts::Settings{
                .mb_address = address("mb_address"),
                .mdc_address = address("mdc_address"),
                .first_port = static_cast<std::uint16_t>(first_port),
                .last_port = static_cast<std::uint16_t>(first_port + ports - 1),
                .most = static_cast<std::size_t>(at_least_1("max_contexts")),
                .unused = std::chrono::seconds(at_least_1("unused_context_seconds"))},
            *certificate,
            *engine,
            *lines);
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mf: it cannot start: ") + e.what());
    }

    const auto meter = sbi_core::get_meter("mf");
    const auto requests_total = meter->CreateUInt64Counter(
        "mf_requests_total", "Requests to the MF, by operation and result");
    using opentelemetry::metrics::ObserverResult;
    const auto tell = [](ObserverResult& result, std::size_t value) {
        opentelemetry::nostd::get<opentelemetry::nostd::shared_ptr<
            opentelemetry::metrics::ObserverResultT<std::int64_t>>>(result)
            ->Observe(static_cast<std::int64_t>(value));
    };
    static const auto observed = tell;
    const auto contexts_now =
        meter->CreateInt64ObservableGauge("mf_media_contexts", "Media contexts that there are now");
    contexts_now->AddCallback(
        [](ObserverResult result, void* of) {
            observed(result, static_cast<mf::MediaContexts*>(of)->counts().contexts);
        },
        &*contexts);
    const auto up_now = meter->CreateInt64ObservableGauge(
        "mf_data_connections", "Connections for data channels that are up now");
    up_now->AddCallback(
        [](ObserverResult result, void* of) {
            observed(result, static_cast<mf::MediaContexts*>(of)->counts().up);
        },
        &*contexts);

    const std::string instance_id = sbi_core::generate_uuid_v4();
    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, mf_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "MF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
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
    const auto nothing = [] {
        Response resp;
        resp.status = 204;
        return resp;
    };
    const auto api_root = "https://" + profile_ipv4 + ":" + std::to_string(port);

    // Nmf_MRM, TS 29.176 5.2.2.
    route("POST", kContexts, "create", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::MediaContext>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = contexts->create(req.token_sub, json::parse(req.body));
        if (!made.has_value()) {
            return refuse(made.error());
        }
        auto resp = Response::json(201, made->dump());
        resp.headers.emplace("location",
                             api_root + kContexts + "/" + made->at("contextId").get<std::string>());
        return resp;
    });
    const auto one_context = std::string(kContexts) + "/{contextId}";
    route("PATCH", one_context, "update", [&](const Request& req) {
        const auto changes = sbi_core::http2::parse_json_patch_body(req);
        if (!changes.has_value()) {
            return changes.error();
        }
        const auto after =
            contexts->update(req.token_sub, req.path_params.at("contextId"), *changes);
        if (!after.has_value()) {
            return refuse(after.error());
        }
        return after->has_value() ? Response::json(200, (*after)->dump()) : nothing();
    });
    route("DELETE", one_context, "delete", [&](const Request& req) {
        const auto no = contexts->remove(req.token_sub, req.path_params.at("contextId"));
        return no.has_value() ? refuse(*no) : nothing();
    });

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "MF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices",
                        json::array({sbi_core::nrf::service_entry(
                            "nmf-mrm", "v1", "1.1.1", profile_ipv4, port)})}};
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& changed) {
            sbi_core::apply_common_settings(server, changed);
        });
    server.start();
    const std::jthread sweeper([&contexts](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            contexts->sweep(mf::MediaContexts::Clock::now());
        }
    });
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("mf: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
