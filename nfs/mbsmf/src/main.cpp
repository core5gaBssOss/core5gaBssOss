// nfs/mbsmf: the MB-SMF (ADR-1094), the function that looks after multicast and broadcast sessions.
// Step A: it gives out their group identities (TMGI), TS 23.247 V19.3.0 7.1.1.
//
// Generated from specs/5G_APIs-REL-19/TS29532_Nmbsmf_TMGI.yaml (TS 29.532 V19.3.0), forge.3gpp.org
// REL-19, commit bca84b6.
//
// DISCLOSED, not hidden: no sessions yet (Nmbsmf_MBSSession), nothing towards the AMF and the UPF.
// Two MB-SMFs of one network need ranges of their own: they do not share what they gave out.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/datetime.hpp"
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
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29532_Nmbsmf_TMGI.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "tmgis.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/mbsmf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/mbsmf/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kTmgis = "/nmbsmf-tmgi/v1/tmgi";

sbi_core::http2::TlsConfig mbsmf_tls() {
    return {.cert_path = CERTS_DIR "/mbsmf/cert.pem",
            .key_path = CERTS_DIR "/mbsmf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(mbsmf_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "mbsmf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("mbsmf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("mbsmf: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

mbsmf::Time now() {
    return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
}

// Throws std::runtime_error for limits that cannot be used.
mbsmf::Tmgis::Limits limits_of(const json& settings) {
    const auto positive = [&](const char* name) {
        const auto value = settings.at(name).get<std::int64_t>();
        if (value < 1) {
            throw std::runtime_error(std::string(name) + " must be at least 1");
        }
        return value;
    };
    return {.lifetime = std::chrono::seconds(positive("tmgi_lifetime_seconds")),
            .most = static_cast<std::size_t>(positive("max_tmgis")),
            .most_per_consumer = static_cast<std::size_t>(positive("max_tmgis_per_consumer"))};
}

// The setting `service_areas` as array(Tai) of TS 29.571.
json areas_of(const json& setting) {
    auto out = json::array();
    for (const auto& one : setting) {
        out.push_back(
            {{"plmnId", {{"mcc", one.at("mcc")}, {"mnc", one.at("mnc")}}}, {"tac", one.at("tac")}});
    }
    return out;
}

Response refuse(const mbsmf::Refusal& refusal) {
    return problem_response(refusal.status,
                            refusal.status == 403   ? "Forbidden"
                            : refusal.status == 404 ? "Not Found"
                                                    : "Internal Server Error",
                            refusal.why,
                            refusal.cause);
}

} // namespace

int main() {
    sbi_core::init_logging("mbsmf");
    sbi_core::init_tracing("mbsmf");
    const auto config = nf_config::load("mbsmf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "MBSMF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "MBSMF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MBSMF_NRF_BASE_URL");
    const auto ranges = mbsmf::parse_ranges(nf_config::require<json>(config, "tmgi_ranges"));
    if (!ranges.has_value()) {
        nf_config::fatal("mbsmf: tmgi_ranges: " + ranges.error());
    }
    const auto nid = nf_config::require<std::string>(config, "nid");
    mbsmf::Tmgis::Limits limits;
    json areas;
    try {
        limits = limits_of(config);
        areas = areas_of(nf_config::require<json>(config, "service_areas"));
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: the settings cannot be used: ") + e.what());
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "mbsmf",
        nf_config::require<std::string>(config, "advertised_ipv4", "MBSMF_ADVERTISED_IPV4"),
        nrf_base);

    auto valkey = nf_config::state_valkey(config, "MBSMF", "mbsmf");
    if (!valkey.has_value()) {
        nf_config::fatal("mbsmf: redis_url is needed, the group identities are kept there");
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "MBSMF_STATE_NAME")
            .value_or("mbsmf"));

    sbi_core::init_metrics(metrics_bind_address);
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    std::optional<mbsmf::Tmgis> tmgis;
    try {
        tmgis.emplace(*state.map("tmgis"), *ranges, limits);
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: its state cannot be read: ") + e.what());
    }
    const auto meter = sbi_core::get_meter("mbsmf");
    const auto requests_total = meter->CreateUInt64Counter(
        "mbsmf_requests_total", "Requests to the MB-SMF, by operation and result");
    const auto in_use = meter->CreateInt64ObservableGauge(
        "mbsmf_tmgis_in_use", "Group identities (TMGI) that are given out now");
    in_use->AddCallback(
        [](opentelemetry::metrics::ObserverResult result, void* of) {
            if (auto out = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&result)) {
                (*out)->Observe(
                    static_cast<std::int64_t>(static_cast<mbsmf::Tmgis*>(of)->in_use(now())));
            }
        },
        &*tmgis);

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, mbsmf_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "MB_SMF",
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

    // Nmbsmf_TMGI_Allocate, TS 29.532 5.2.2.2: new ones, or a new lifetime for those it names.
    route("POST", kTmgis, "tmgi_allocate", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::TmgiAllocate>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto wanted = json(*body);
        if (wanted.contains("tmgiNumber") == wanted.contains("tmgiList")) {
            return problem_response(400,
                                    "Bad Request",
                                    "one of tmgiNumber and tmgiList is needed, and only one",
                                    wanted.contains("tmgiList") ? "OPTIONAL_IE_INCORRECT"
                                                                : "MANDATORY_IE_MISSING");
        }
        const auto given = wanted.contains("tmgiList")
                               ? tmgis->refresh(wanted.at("tmgiList"), now())
                               : tmgis->allocate(req.token_sub, *body->tmgiNumber, now());
        if (!given.has_value()) {
            return refuse(given.error());
        }
        json out{{"tmgiList", given->tmgis},
                 {"expirationTime", sbi_core::format_rfc3339(given->until)}};
        if (!nid.empty()) {
            out["nid"] = nid;
        }
        return Response::json(200, out.dump());
    });

    // Nmbsmf_TMGI_Deallocate, 5.2.2.3: those it names, or all of the caller.
    route("DELETE", kTmgis, "tmgi_deallocate", [&](const Request& req) {
        Response done;
        done.status = 204;
        const auto named = req.query_params.find("tmgi-list");
        if (named == req.query_params.end()) {
            tmgis->deallocate_all(req.token_sub, now());
            return done;
        }
        json list;
        try {
            list = json(json::parse(named->second).get<std::vector<sbi_gen::Tmgi>>());
        } catch (const json::exception& e) {
            return problem_response(
                400, "Bad Request", e.what(), "MANDATORY_QUERY_PARAM_INCORRECT");
        }
        if (list.empty()) {
            return problem_response(
                400, "Bad Request", "tmgi-list names no TMGI", "MANDATORY_QUERY_PARAM_INCORRECT");
        }
        const auto refused = tmgis->deallocate(list, now());
        return refused.has_value() ? refuse(*refused) : done;
    });

    json info{{"tmgiRangeList", mbsmf::ranges_for_nrf(*ranges, nid)}};
    if (!areas.empty()) {
        info["taiList"] = areas;
    }
    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "MB_SMF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"mbSmfInfo", std::move(info)},
                       {"nfServices",
                        json::array({sbi_core::nrf::service_entry(
                            "nmbsmf-tmgi", "v1", "1.1.0", profile_ipv4, port)})}};
    const auto live_limits = nf_config::on_change(
        {"tmgi_lifetime_seconds", "max_tmgis", "max_tmgis_per_consumer"},
        [&tmgis](const json& settings) {
            tmgis->set(limits_of(settings));
            spdlog::info("mbsmf: the lifetime and the limits of group identities are new");
        });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("mbsmf: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
