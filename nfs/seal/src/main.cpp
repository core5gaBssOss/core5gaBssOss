// nfs/seal: the SEAL server (ADR-1088), services that applications of vertical industries (VAL)
// share: the group management server and the configuration management server so far.
//
// Stage 2: TS 23.434 V19.8.0 clauses 10 and 11. Stage 3: TS 29.549 V19.9.0 7.2.1, 7.3.1 and 7.3.2
// (TS29549_SS_GroupManagement.yaml, TS29549_SS_UserProfileRetrieval.yaml,
// TS29549_SS_VALServiceData.yaml); specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6. It
// registers with the NRF as an AF: TS29510_Nnrf_NFManagement.yaml has no NFType for a SEAL server.
//
// DISCLOSED, not hidden: no SEAL client on phones (GM-UU, CM-UU). No interface writes profiles;
// they are the setting `val_services`. No groups by place, no events.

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
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29549_SS_GroupManagement.hpp"
#include "TS29549_SS_UserProfileRetrieval.hpp"
#include "capif_aef/exposer.hpp"
#include "exposure_charging/exposure_charging.hpp"
#include "groups.hpp"
#include "mns_core/live.hpp"
#include "nef_lan.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "val_services.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/seal/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/seal/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kGroups = "/ss-gm/v1/group-documents";
constexpr const char* kProfiles = "/ss-upr/v1/val-services";
constexpr const char* kServiceData = "/ss-vsd/v1/val-servdata";
constexpr const char* kMergePatch = "application/merge-patch+json";

sbi_core::http2::TlsConfig seal_tls() {
    return {.cert_path = CERTS_DIR "/seal/cert.pem",
            .key_path = CERTS_DIR "/seal/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(seal_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "seal",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("seal: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("seal: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response refuse(const seal::Refusal& refusal) {
    switch (refusal.status) {
        case 403:
            return problem_response(403, "Forbidden", refusal.why, std::nullopt);
        case 404:
            return problem_response(404, "Not Found", refusal.why, std::nullopt);
        case 500:
            return problem_response(
                500, "Internal Server Error", refusal.why, "INSUFFICIENT_RESOURCES");
        case 503:
            return problem_response(503, "Service Unavailable", refusal.why, std::nullopt);
        default:
            return problem_response(
                400,
                "Bad Request",
                refusal.why,
                "OPTIONAL_IE_INCORRECT",
                {sbi_core::invalid_body_ie(json::json_pointer(refusal.where), refusal.why)});
    }
}
Response wrong_query(const std::string& why, const char* cause) {
    return problem_response(400, "Bad Request", why, cause);
}
std::string query(const Request& req, const char* name) {
    const auto found = req.query_params.find(name);
    return found == req.query_params.end() ? "" : found->second;
}
std::set<std::string> query_all(const Request& req, const char* name) {
    std::set<std::string> out;
    const auto [first, last] = req.query_params.equal_range(name);
    for (auto one = first; one != last; ++one) {
        if (!one->second.empty()) {
            out.insert(one->second);
        }
    }
    return out;
}

} // namespace

int main() {
    sbi_core::init_logging("seal");
    sbi_core::init_tracing("seal");
    const auto config = nf_config::load("seal", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "SEAL_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "SEAL_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "SEAL_NRF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "SEAL_SELF_BASE_URL");
    const auto most_groups = nf_config::require<std::size_t>(config, "max_groups");
    auto services = seal::parse_val_services(nf_config::require<json>(config, "val_services"));
    if (!services.has_value() || most_groups < 1) {
        spdlog::critical("seal: the settings cannot be used: {}",
                         services.has_value() ? "max_groups" : "val_services: " + services.error());
        return 1;
    }
    mns::Live val_services(*std::move(services));
    // Other SEAL servers, which may ask for the users of every service. Empty: nobody.
    mns::Live seal_servers(nf_config::require<std::set<std::string>>(config, "seal_servers"));
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "seal",
        nf_config::require<std::string>(config, "advertised_ipv4", "SEAL_ADVERTISED_IPV4"),
        nrf_base);

    auto valkey = nf_config::state_valkey(config, "SEAL", "seal");
    if (!valkey.has_value()) {
        spdlog::critical("seal: redis_url is needed, the groups are kept there");
        return 1;
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "SEAL_STATE_NAME").value_or("seal"));

    sbi_core::init_metrics(metrics_bind_address);
    auto requests_total = sbi_core::get_meter("seal")->CreateUInt64Counter(
        "seal_requests_total", "Requests of application servers, by operation and result");

    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    std::unique_ptr<seal::NefLan> lan; // 5G LAN groups, when there is a NEF
    if (const auto nef_base =
            nf_config::require<std::string>(config, "nef_base_url", "SEAL_NEF_BASE_URL");
        !nef_base.empty()) {
        lan = std::make_unique<seal::NefLan>(
            seal::NefLan::Settings{.nef_base = nef_base,
                                   .af_id = nf_config::require<std::string>(config, "nef_af_id"),
                                   .nrf_base = nrf_base,
                                   .instance_id = instance_id},
            seal_tls());
    }
    std::optional<seal::Groups> groups;
    try {
        groups.emplace(*state.map("groups"),
                       most_groups,
                       lan.get(),
                       nf_config::require<std::string>(config, "external_group_domain"));
    } catch (const std::exception& e) {
        spdlog::critical("seal: its state cannot be read: {}", e.what());
        return 1;
    }

    boost::asio::io_context ioc;
    auto server_tls = seal_tls();
    std::unique_ptr<capif::Exposer> capif_exposer; // ADR-0994
    try {
        capif_exposer = capif::make_exposer(
            config, CERTS_DIR, "seal", {"/ss-gm/", "/ss-upr/", "/ss-vsd/"}, server_tls);
    } catch (const std::exception& e) {
        spdlog::critical("{}", e.what());
        return 1;
    }
    sbi_core::http2::Server server(ioc, bind_address, port, server_tls);
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "AF",
            .nf_instance_id = instance_id,
            .first = [&capif_exposer](const sbi_core::http2::Request& req)
                -> std::optional<sbi_core::http2::Authorization> {
                return capif_exposer ? capif_exposer->authorize(req) : std::nullopt;
            },
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }
    const auto route =
        [&](const char* method, const std::string& path, const char* operation, auto handler) {
            server.add_route(
                method, path, [&, operation, handler = std::move(handler)](const Request& req) {
                    auto resp = handler(req);
                    requests_total->Add(
                        1, {{"operation", operation}, {"result", std::to_string(resp.status)}});
                    return resp;
                });
        };

    // --- SS_GroupManagement, TS 29.549 5.3.1 and 7.2.1 ---
    const auto shown = [&](json document, const std::string& id) {
        document["resUri"] = self_base + kGroups + "/" + id;
        return document;
    };
    route("POST", kGroups, "create_group", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::VALGroupDocument>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto created = groups->create(*val_services.now(), req.token_sub, json(*body));
        if (!created.has_value()) {
            return refuse(created.error());
        }
        const auto document = shown(created->document, created->id);
        auto resp = Response::json(201, document.dump());
        resp.headers.emplace("location", document.at("resUri").get<std::string>());
        return resp;
    });
    route("GET", kGroups, "query_groups", [&](const Request& req) {
        json out = json::array();
        for (const auto& [id, document] : groups->list(*val_services.now(),
                                                       req.token_sub,
                                                       query(req, "val-group-id"),
                                                       query(req, "val-service-id"))) {
            out.push_back(shown(document, id));
        }
        return Response::json(200, out.dump());
    });
    const auto one_group = std::string(kGroups) + "/{id}";
    route("GET", one_group, "query_group", [&](const Request& req) {
        const auto& id = req.path_params.at("id");
        const auto document = groups->read(*val_services.now(), req.token_sub, id);
        if (!document.has_value()) {
            return refuse(document.error());
        }
        const auto members = query(req, "group-members");
        const auto configuration = query(req, "group-configuration");
        for (const auto& flag : {members, configuration}) {
            if (!flag.empty() && flag != "true" && flag != "false") {
                return wrong_query("group-members and group-configuration are true or false",
                                   "OPTIONAL_QUERY_PARAM_INCORRECT");
            }
        }
        return Response::json(
            200,
            seal::selected(shown(*document, id), members == "true", configuration == "true")
                .dump());
    });
    const auto answer = [&](const Request& req, const tl::expected<json, seal::Refusal>& document) {
        return document.has_value()
                   ? Response::json(200, shown(*document, req.path_params.at("id")).dump())
                   : refuse(document.error());
    };
    route("PUT", one_group, "update_group", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::VALGroupDocument>(req, no);
        return body.has_value() ? answer(req,
                                         groups->replace(*val_services.now(),
                                                         req.token_sub,
                                                         req.path_params.at("id"),
                                                         json(*body)))
                                : no;
    });
    route("PATCH", one_group, "update_group", [&](const Request& req) {
        const auto type = req.headers.find("content-type");
        if (type == req.headers.end() || !type->second.starts_with(kMergePatch)) {
            auto resp = problem_response(415,
                                         "Unsupported Media Type",
                                         std::string("PATCH needs ") + kMergePatch,
                                         std::nullopt);
            resp.headers.emplace("accept-patch", kMergePatch);
            return resp;
        }
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::VALGroupDocumentPatch>(req, no);
        return body.has_value() // only what VALGroupDocumentPatch has
                   ? answer(req,
                            groups->change(*val_services.now(),
                                           req.token_sub,
                                           req.path_params.at("id"),
                                           json(*body)))
                   : no;
    });
    route("DELETE", one_group, "delete_group", [&](const Request& req) {
        const auto removed =
            groups->remove(*val_services.now(), req.token_sub, req.path_params.at("id"));
        if (!removed.has_value()) {
            return refuse(removed.error());
        }
        Response resp;
        resp.status = 204;
        return resp;
    });

    // --- SS_UserProfileRetrieval, TS 29.549 5.4.1 and 7.3.1 ---
    route("GET", kProfiles, "user_profile", [&](const Request& req) {
        const auto asked = query(req, "val-tgt-ue");
        if (asked.empty()) {
            return wrong_query("val-tgt-ue is missing", "MANDATORY_QUERY_PARAM_MISSING");
        }
        json target;
        try {
            target = json(json::parse(asked).get<sbi_gen::ValTargetUe>());
        } catch (const json::exception& e) {
            return wrong_query(e.what(), "MANDATORY_QUERY_PARAM_INCORRECT");
        }
        if (target.contains("valUserId") == target.contains("valUeId")) {
            return wrong_query("val-tgt-ue is a user or a UE", "MANDATORY_QUERY_PARAM_INCORRECT");
        }
        const auto known = val_services.now();
        auto of = seal::services_of(*known, req.token_sub);
        if (const auto service = query(req, "val-service-id"); !service.empty()) {
            of = of.contains(service) ? std::set{service} : std::set<std::string>{};
        }
        return of.empty()
                   ? problem_response(
                         403, "Forbidden", "the caller does not act for the service", std::nullopt)
                   : Response::json(200, seal::profiles(*known, of, target).dump());
    });

    // --- SS_VALServiceData, TS 29.549 5.4.3 and 7.3.2, for other SEAL servers ---
    route("GET", kServiceData, "service_data", [&](const Request& req) {
        if (!seal_servers.now()->contains(req.token_sub)) {
            return problem_response(
                403, "Forbidden", "the caller is no SEAL server of the operator", std::nullopt);
        }
        json out{{"valServData",
                  seal::service_data(*val_services.now(),
                                     query_all(req, "val-tgt-ues"),
                                     query_all(req, "val-tgt-users"),
                                     query_all(req, "val-service-ids"))}};
        if (req.query_params.contains("supp-feats")) {
            out["suppFeats"] = "0"; // table 7.3.2.7-1: no feature of it is there
        }
        return Response::json(200, out.dump());
    });

    auto services_offered = json::array();
    for (const auto& [name, version] :
         {std::pair{"ss-gm", "1.3.0"}, {"ss-upr", "1.3.0"}, {"ss-vsd", "1.0.0"}}) {
        services_offered.push_back(
            sbi_core::nrf::service_entry(name, "v1", version, profile_ipv4, port));
    }
    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "AF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices", std::move(services_offered)}};
    // TS 32.254 5.4: who calls an API pays for it.
    std::unique_ptr<exposure_charging::ExposureCharging> charging;
    if (const auto wanted = exposure_charging::parse_exposure_charging(
            nf_config::require<json>(config, "exposure_charging"));
        !wanted.has_value()) {
        nf_config::fatal("seal: exposure_charging: " + wanted.error());
    } else if (wanted->enabled) {
        charging = std::make_unique<exposure_charging::ExposureCharging>(
            *wanted, "seal", instance_id, nrf_base, server_tls, "/ss-");
        server.set_interceptor([&charging](const Request& req,
                                           const std::string& path,
                                           const sbi_core::http2::Handler& handler) {
            return charging->on_request(req, path, handler);
        });
    }
    if (capif_exposer) {
        capif_exposer->start(server);
    }
    // ADR-1087: services, their users and who acts for them, from the next request on.
    const auto live_services =
        nf_config::on_change({"val_services", "seal_servers"}, [&](const json& settings) {
            auto wanted = seal::parse_val_services(settings.at("val_services"));
            if (!wanted.has_value()) {
                throw std::runtime_error("val_services: " + wanted.error());
            }
            auto servers = settings.at("seal_servers").get<std::set<std::string>>();
            val_services.set(*std::move(wanted));
            seal_servers.set(std::move(servers));
            spdlog::info("seal: the services and their users are new");
        });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("seal: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
