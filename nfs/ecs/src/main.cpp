// nfs/ecs: the Edge Configuration Server (ADR-1032). Edge enabler servers (EES) register here;
// phones (their Edge Enabler Client) and other servers ask which of them to use, once or with a
// subscription that tells them of changes.
//
// Stage 2: TS 23.558 V19.10.0 8.3.3, 8.4.4 and 8.8.3.3. Stage 3: TS 29.558 V19.8.0 6.2 and 6.3
// (TS29558_Eecs_EESRegistration.yaml, TS29558_Eecs_TargetEESDiscovery.yaml) and TS 24.558 V19.5.0
// 7.2 (TS24558_Eecs_ServiceProvisioning.yaml); specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit
// bca84b6. It registers with the NRF as an AF: TS29510_Nnrf_NFManagement.yaml has no NFType for an
// ECS. TS 32.257 V19.0.0 charges what an EES does and names nothing of an ECS: nothing is charged.
//
// DISCLOSED, not hidden: no partner ECS and no roaming (step 2 of ADR-1032), no groups with a
// common server and no bundles, no trigger to a phone that has no address for notifications, no
// tunnel information, no load. An area of a server in coordinates or addresses is passed on and
// not compared with the place of a phone. No optional feature is negotiated. A phone comes with a
// token of the NRF or of CAPIF, not with the key of its SIM, and gets no token for the EES
// (TS 33.558 V19.0.0 6.2).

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

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS24558_Eecs_ServiceProvisioning_grp.hpp"
#include "TS29558_Eecs_ACREvents.hpp"
#include "TS29558_Eecs_EASInfoManagement.hpp"
#include "TS29558_Eecs_ECSDiscovery.hpp"
#include "TS29558_Eecs_ECSServiceProvisioning.hpp"
#include "TS29558_Eecs_EESRegistration_grp.hpp"
#include "capif_aef/exposer.hpp"
#include "mns_core/live.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "overload.hpp"
#include "provisioning.hpp"
#include "subscriptions.hpp"

namespace {

using ecs::Clock;
using ecs::Kept;
using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/ecs/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/ecs/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kRegistrations = "/eecs-eesregistration/v1/registrations";
constexpr const char* kProfiles = "/eecs-targeteesdiscovery/v1/ees-profiles";
constexpr const char* kRequest = "/eecs-serviceprovisioning/v1/request";
constexpr const char* kSubscriptions = "/eecs-serviceprovisioning/v1/subscriptions";
constexpr const char* kPartnerRequest = "/eecs-esp/v1/request";
constexpr const char* kPartnerSubscriptions = "/eecs-esp/v1/subscriptions";
constexpr const char* kBindings = "/eecs-eim/v1/bindings";
constexpr const char* kDiscover = "/eecs-ecsdiscovery/v1/ecs-info/discover";
constexpr const char* kAcrEvents = "/eecs-ae/v1/subscriptions";
constexpr const char* kLoadCallback = "/ecs-callback/v1/edge-load";
constexpr const char* kCallback = "/ecs-callback/v1/monitoring";
constexpr const char* kMergePatch = "application/merge-patch+json";

sbi_core::http2::TlsConfig ecs_tls() {
    return {.cert_path = CERTS_DIR "/ecs/cert.pem",
            .key_path = CERTS_DIR "/ecs/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(ecs_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "ecs",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("ecs: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("ecs: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response wrong(const std::string& detail, const char* cause, const std::string& where = "") {
    return problem_response(400,
                            "Bad Request",
                            detail,
                            cause,
                            {sbi_core::invalid_body_ie(json::json_pointer(where), detail)});
}
Response wrong_query(const std::string& name, const std::string& detail) {
    return problem_response(400,
                            "Bad Request",
                            name + ": " + detail,
                            "OPTIONAL_QUERY_PARAM_INCORRECT",
                            {sbi_core::invalid_query_param(name, detail)});
}
Response not_there(const char* what) {
    return problem_response(404, "Not Found", std::string("no such ") + what, std::nullopt);
}
Response forbidden(const std::string& detail) {
    return problem_response(403, "Forbidden", detail, std::nullopt);
}
Response too_many(const char* what) {
    return problem_response(
        500, "Internal Server Error", std::string("too many ") + what, "INSUFFICIENT_RESOURCES");
}
Response no_content() {
    Response out;
    out.status = 204;
    return out;
}
std::optional<Response> wrong_patch_type(const Request& req) {
    const auto type = req.headers.find("content-type");
    if (type != req.headers.end() && type->second.starts_with(kMergePatch)) {
        return std::nullopt;
    }
    auto resp = problem_response(
        415, "Unsupported Media Type", std::string("PATCH needs ") + kMergePatch, std::nullopt);
    resp.headers.emplace("accept-patch", kMergePatch);
    return resp;
}

json registration_of(const Kept& kept) {
    json out{{"eesProf", kept.content}};
    if (kept.expires.has_value()) {
        out["expTime"] = sbi_core::format_rfc3339(*kept.expires);
    }
    return out;
}
json subscription_of(const Kept& kept) {
    auto out = kept.content;
    if (kept.expires.has_value()) {
        out["expTime"] = sbi_core::format_rfc3339(*kept.expires);
    }
    if (out.contains("suppFeat")) {
        out["suppFeat"] = "0"; // no optional feature is there
    }
    return out;
}

// The time in `body`: false when it is none to come.
bool read_time(const json& body, std::optional<Clock::time_point>& asked) {
    asked.reset();
    if (body.contains("expTime")) {
        asked = sbi_core::parse_rfc3339(body.at("expTime").get<std::string>());
        return asked.has_value() && *asked > Clock::now();
    }
    return true;
}
// "If the expiration time is not present, [it] never expires", unless this server has a limit.
std::optional<Clock::time_point> granted(std::optional<Clock::time_point> asked,
                                         std::chrono::seconds longest) {
    if (longest.count() == 0) {
        return asked;
    }
    const auto latest = Clock::now() + longest;
    return asked.has_value() ? std::min(*asked, latest) : latest;
}

// The query of Eecs_TargetEESDiscovery_Request; the refusal when it cannot be used.
std::optional<Response> read_query(const Request& req, ecs::Wanted& wanted, std::string& gpsi) {
    const auto one = [&](const char* name) -> std::optional<std::string> {
        const auto it = req.query_params.find(name);
        return it == req.query_params.end() ? std::nullopt : std::optional(it->second);
    };
    for (const char* name : {"ees-id", "eas-id"}) {
        if (one(name).value_or("").empty()) {
            return problem_response(400,
                                    "Bad Request",
                                    std::string(name) + " is needed",
                                    "MANDATORY_QUERY_PARAM_MISSING",
                                    {sbi_core::invalid_query_param(name, "is needed")});
        }
    }
    for (const char* name :
         {"cand-dnais-info", "bdl-id", "bdl-type", "eas-ids-list", "app-grp-id", "tunnel-info"}) {
        if (one(name).has_value()) {
            return wrong_query(name, "is not supported");
        }
    }
    if (one("ens-ind").value_or("false") != "false") {
        return wrong_query("ens-ind", "is not supported");
    }
    wanted.not_ees = *one("ees-id");
    wanted.dnai = one("target-dnai").value_or("");
    gpsi = one("ue-id").value_or("");
    json client{{"acId", ""}, {"eass", json::array({{{"easId", *one("eas-id")}}})}};
    const auto all = [&](const char* name) {
        json out = json::array();
        const auto [first, last] = req.query_params.equal_range(name);
        for (auto it = first; it != last; ++it) {
            out.push_back(it->second);
        }
        return out;
    };
    client["acSvcContSupp"] = all("ac-svc-cont-supp");
    wanted.ac_profiles.push_back(std::move(client));
    // eec-srv-cont-supp and serving-mno-info are objects without a style in the YAML, so each of
    // their members is a parameter (OpenAPI 3.0.3, style form with explode).
    if (one("srvContSupp") != "false") {
        wanted.scenarios = all("acrScenarios");
    }
    if (one("mcc").has_value() && one("mnc").has_value()) {
        json network{{"mcc", *one("mcc")}, {"mnc", *one("mnc")}};
        if (one("nid").has_value()) {
            network["nid"] = *one("nid");
        }
        wanted.place.plmns.push_back(std::move(network));
    }
    if (const auto text = one("ue-location")) {
        try {
            const json area = json::parse(*text).get<sbi_gen::LocationArea5G>();
            ecs::add_area(wanted.place, area.value("nwAreaInfo", json::object()));
        } catch (const json::exception& e) {
            return wrong_query("ue-location", e.what());
        }
    }
    return std::nullopt;
}

} // namespace

int main() {
    sbi_core::init_logging("ecs");
    sbi_core::init_tracing("ecs");
    const auto config = nf_config::load("ecs", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "ECS_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address", "ECS_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "ECS_NRF_BASE_URL");
    const auto nef_base =
        nf_config::require<std::string>(config, "nef_base_url", "ECS_NEF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "ECS_SELF_BASE_URL");
    const auto most_servers = nf_config::require<std::size_t>(config, "max_registrations");
    const auto servers_longest =
        std::chrono::seconds(nf_config::require<int>(config, "registration_max_lifetime_seconds"));
    const auto most_phones = nf_config::require<std::size_t>(config, "max_subscriptions");
    const auto most_bindings = nf_config::require<std::size_t>(config, "max_common_servers");
    const auto phones_longest =
        std::chrono::seconds(nf_config::require<int>(config, "subscription_max_lifetime_seconds"));
    const auto valid =
        std::chrono::seconds(nf_config::require<int>(config, "answer_lifetime_seconds"));
    // Which callers may register servers of a provider, and which may ask. Empty: not checked.
    mns::Live providers(
        nf_config::require<std::map<std::string, std::set<std::string>>>(config, "providers"));
    mns::Live consumers(nf_config::require<std::set<std::string>>(config, "consumers"));
    const auto edns = ecs::parse_edns(nf_config::require<json>(config, "edge_data_networks"));
    auto partners = ecs::parse_partners(nf_config::require<json>(config, "partners")); // ADR-1045
    if (!partners.has_value()) {
        spdlog::critical("ecs: the settings cannot be used: partners: {}", partners.error());
        return 1;
    }
    auto edge_load = ecs::parse_overload(nf_config::require<json>(config, "edge_load")); // ADR-1078
    if (!edge_load.has_value()) {
        spdlog::critical("ecs: the settings cannot be used: edge_load: {}", edge_load.error());
        return 1;
    }
    if (const char* url = std::getenv("ECS_ADAES_BASE_URL"); url != nullptr) {
        edge_load->adaes_base = url;
    }
    if (!edns.has_value() || most_servers < 1 || most_phones < 1 || most_bindings < 1 ||
        servers_longest.count() < 0 || phones_longest.count() < 0 || valid.count() < 0) {
        spdlog::critical("ecs: the settings cannot be used: {}",
                         edns.has_value() ? "a limit or a lifetime"
                                          : "edge_data_networks: " + edns.error());
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "ecs",
        nf_config::require<std::string>(config, "advertised_ipv4", "ECS_ADVERTISED_IPV4"),
        nrf_base);

    auto valkey = nf_config::state_valkey(config, "ECS", "ecs");
    if (!valkey.has_value()) {
        spdlog::critical("ecs: redis_url is needed, the registrations are kept there");
        return 1;
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "ECS_STATE_NAME").value_or("ecs"));

    sbi_core::init_metrics(metrics_bind_address);
    auto requests_total = sbi_core::get_meter("ecs")->CreateUInt64Counter(
        "ecs_requests_total", "Requests of servers and phones, by operation and result");

    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    std::optional<ue_tracking::Resources> servers;
    std::optional<ue_tracking::Resources> subscriptions;
    std::optional<ue_tracking::Resources> of_partners;
    std::optional<ue_tracking::Resources> bindings;
    std::optional<ue_tracking::Resources> acr_events;
    std::optional<ecs::Overload> overload;
    std::optional<ecs::Provisioning> provisioning;
    try {
        servers.emplace(*state.map("servers"), most_servers);
        subscriptions.emplace(*state.map("subscriptions"), most_phones);
        bindings.emplace(*state.map("common-servers"), most_bindings);
        of_partners.emplace(*state.map("partner-subscriptions"), most_phones);
        acr_events.emplace(*state.map("acr-events"), most_servers);
        overload.emplace(std::move(*edge_load),
                         *edns,
                         nrf_base,
                         instance_id,
                         self_base + kLoadCallback,
                         *acr_events,
                         ecs_tls());
        provisioning.emplace(ecs::Settings{.edns = *edns,
                                           .valid = valid,
                                           .nef_base = nef_base,
                                           .nrf_base = nrf_base,
                                           .instance_id = instance_id,
                                           .callback_base = self_base + kCallback,
                                           .partners = std::move(*partners)},
                             *servers,
                             *subscriptions,
                             *of_partners,
                             *state.map("phones"),
                             ecs_tls());
    } catch (const std::exception& e) {
        spdlog::critical("ecs: its state cannot be read: {}", e.what());
        return 1;
    }

    boost::asio::io_context ioc;
    auto server_tls = ecs_tls();
    std::unique_ptr<capif::Exposer> capif_exposer; // ADR-0994
    try {
        capif_exposer = capif::make_exposer(config, CERTS_DIR, "ecs", {"/eecs-"}, server_tls);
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
    // The resource in the path, if it is the caller's; else the answer to give.
    const auto of_caller = [](const Request& req,
                              const ue_tracking::Resources& resources,
                              const char* what,
                              Response& no) -> std::optional<Kept> {
        const auto stored = resources.get(req.path_params.at("id"));
        auto kept = stored.has_value() ? std::optional(ecs::kept_of(*stored)) : std::nullopt;
        if (!kept.has_value() || kept->over(Clock::now())) {
            no = not_there(what);
            return std::nullopt;
        }
        if (kept->owner != req.token_sub) {
            no = forbidden(std::string("the ") + what + " is of another caller");
            return std::nullopt;
        }
        return kept;
    };

    // Eecs_EESRegistration, TS 29.558 6.2.
    constexpr const char* kRegistration = "registration";
    std::mutex registering; // one server is registered once
    // Checks an EESRegistration; what is kept of it, or the refusal.
    const auto check_registration = [&](const Request& req,
                                        const json& wanted) -> tl::expected<Kept, Response> {
        const auto& profile = wanted.at("eesProf");
        if (const auto error = ecs::profile_error(profile)) {
            return tl::make_unexpected(wrong(*error, "MANDATORY_IE_INCORRECT", "/eesProf"));
        }
        if (const auto known = providers.now(); !known->empty()) {
            const auto provider = known->find(profile.value("provId", ""));
            if (provider == known->end() || !provider->second.contains(req.token_sub)) {
                return tl::make_unexpected(forbidden("the caller may not act for this provider"));
            }
        }
        std::optional<Clock::time_point> asked;
        if (!read_time(wanted, asked)) {
            return tl::make_unexpected(
                wrong("it is not a time to come", "OPTIONAL_IE_INCORRECT", "/expTime"));
        }
        return Kept{
            .owner = req.token_sub, .expires = granted(asked, servers_longest), .content = profile};
    };
    route("POST", kRegistrations, "register", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EESRegistration>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto kept = check_registration(req, json(*body));
        if (!kept.has_value()) {
            return kept.error();
        }
        const std::lock_guard lock(registering);
        // One that has lost its registration comes again: this one takes the place of the old one.
        std::optional<std::string> id;
        for (const auto& [old, stored] : servers->all()) {
            const auto other = ecs::kept_of(stored);
            if (other.content.at("eesId") != kept->content.at("eesId")) {
                continue;
            }
            if (other.owner != req.token_sub && !other.over(Clock::now())) {
                return forbidden("another caller has registered this eesId");
            }
            if (servers->replace(old, ecs::to_json(*kept))) {
                id = old;
            }
        }
        if (!id.has_value()) {
            id = servers->add(ecs::to_json(*kept));
        }
        if (!id.has_value()) {
            return too_many("registrations");
        }
        provisioning->changed();
        auto out = registration_of(*kept);
        if (body->suppFeat.has_value()) {
            out["suppFeat"] = "0";
        }
        auto resp = Response::json(201, out.dump());
        resp.headers.emplace("location", self_base + kRegistrations + "/" + *id);
        return resp;
    });
    const auto one_server = std::string(kRegistrations) + "/{id}";
    const auto update_server = [&](const Request& req, const Kept& before, const json& wanted) {
        const auto kept = check_registration(req, wanted);
        if (!kept.has_value()) {
            return kept.error();
        }
        if (kept->content.at("eesId") != before.content.at("eesId")) {
            return wrong("it cannot change", "MANDATORY_IE_INCORRECT", "/eesProf/eesId");
        }
        if (!servers->replace(req.path_params.at("id"), ecs::to_json(*kept))) {
            return not_there(kRegistration);
        }
        provisioning->changed();
        return Response::json(200, registration_of(*kept).dump());
    };
    route("GET", one_server, "read", [&](const Request& req) {
        Response no;
        const auto kept = of_caller(req, *servers, kRegistration, no);
        return kept.has_value() ? Response::json(200, registration_of(*kept).dump()) : no;
    });
    route("PUT", one_server, "update", [&](const Request& req) {
        Response no;
        const auto kept = of_caller(req, *servers, kRegistration, no);
        if (!kept.has_value()) {
            return no;
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EESRegistration>(req, no);
        return body.has_value() ? update_server(req, *kept, json(*body)) : no;
    });
    route("PATCH", one_server, "update", [&](const Request& req) {
        if (const auto no = wrong_patch_type(req)) {
            return *no;
        }
        Response no;
        const auto kept = of_caller(req, *servers, kRegistration, no);
        // EESRegistrationPatch: a whole EESProfile, and a DateTimeRm where null removes the time.
        if (!kept.has_value() ||
            !sbi_core::http2::parse_json_body<sbi_gen::EESRegistrationPatch>(req, no).has_value()) {
            return no;
        }
        const auto sent = json::parse(req.body);
        auto wanted = registration_of(*kept);
        for (const char* name : {"eesProf", "expTime"}) {
            if (sent.contains(name)) {
                wanted.merge_patch({{name, sent.at(name)}});
            }
        }
        try {
            wanted = json(wanted.get<sbi_gen::EESRegistration>());
        } catch (const json::exception& e) {
            return wrong(e.what(), "MANDATORY_IE_INCORRECT");
        }
        return update_server(req, *kept, wanted);
    });
    route("DELETE", one_server, "deregister", [&](const Request& req) {
        Response no;
        if (!of_caller(req, *servers, kRegistration, no).has_value()) {
            return no;
        }
        if (!servers->remove(req.path_params.at("id"))) {
            return not_there(kRegistration);
        }
        provisioning->changed();
        return no_content();
    });

    // Eecs_ServiceProvisioning, TS 24.558 7.2.
    const auto may_ask = [&](const Request& req) {
        const auto may = consumers.now();
        return may->empty() || may->contains(req.token_sub);
    };
    const auto refusal = [](const json& body) -> std::optional<Response> {
        if (const auto name = ecs::not_supported(body)) {
            return wrong(*name + " is not supported", "OPTIONAL_IE_INCORRECT");
        }
        return std::nullopt;
    };
    route("POST", kRequest, "provision", [&](const Request& req) {
        if (!may_ask(req)) {
            return forbidden("the caller is no consumer of this server");
        }
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ECSServProvReq>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const json request = *body;
        if (request.contains("acProfs") && request.contains("appInfo")) {
            return wrong("either acProfs or appInfo", "OPTIONAL_IE_INCORRECT", "/appInfo");
        }
        if (const auto refused = refusal(request)) {
            return *refused;
        }
        auto wanted = ecs::wanted_of(request);
        wanted.user_location = request.value("/locInf/userLocation"_json_pointer, json::object());
        ecs::add_user_location(wanted.place, wanted.user_location);
        const auto found = provisioning->answer(std::move(wanted), request.value("ueId", ""));
        // "do not match any EDN configuration information [...] 204 No Content"
        return found.empty() ? no_content()
                             : Response::json(200, json{{"ednCnfgInfo", found}}.dump());
    });

    constexpr const char* kSubscription = "subscription";
    // Checks an ECSServProvSubscription; what is kept of it, or the refusal.
    const auto check_subscription = [&](const Request& req,
                                        const json& wanted) -> tl::expected<Kept, Response> {
        if (const auto refused = refusal(wanted)) {
            return tl::make_unexpected(*refused);
        }
        if (!wanted.value("notificationDestination", "").starts_with("https://")) {
            return tl::make_unexpected(wrong("an https URI is needed, there is no other way to "
                                             "tell a phone",
                                             "OPTIONAL_IE_INCORRECT",
                                             "/notificationDestination"));
        }
        Kept kept;
        kept.owner = req.token_sub;
        kept.content = wanted;
        std::optional<Clock::time_point> asked;
        if (!read_time(wanted, asked)) {
            return tl::make_unexpected(
                wrong("it is not a time to come", "OPTIONAL_IE_INCORRECT", "/expTime"));
        }
        kept.expires = granted(asked, phones_longest);
        kept.content.erase("expTime");
        const auto found = provisioning->answer(kept);
        if (found.empty()) { // "the ECS shall reject the service provisioning subscription request"
            return tl::make_unexpected(forbidden("no edge enabler server serves this phone"));
        }
        kept.told = ecs::without_times(found);
        return kept;
    };
    route("POST", kSubscriptions, "subscribe", [&](const Request& req) {
        if (!may_ask(req)) {
            return forbidden("the caller is no consumer of this server");
        }
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::ECSServProvSubscription>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto kept = check_subscription(req, json(*body));
        if (!kept.has_value()) {
            return kept.error();
        }
        const auto id = subscriptions->add(ecs::to_json(*kept));
        if (!id.has_value()) {
            return too_many("subscriptions");
        }
        provisioning->follow_soon();
        provisioning->changed(); // a server that came between the answer and now
        auto resp = Response::json(201, subscription_of(*kept).dump());
        resp.headers.emplace("location", self_base + kSubscriptions + "/" + *id);
        return resp;
    });
    const auto one_phone = std::string(kSubscriptions) + "/{id}";
    const auto update_phone = [&](const Request& req, const Kept& before, const json& wanted) {
        // "The values of the eecId and ueId provided during the subscription creation shall not be
        // changed."
        for (const char* name : {"eecId", "ueId"}) {
            if (wanted.value(name, "") != before.content.value(name, "")) {
                return wrong("it cannot change", "MANDATORY_IE_INCORRECT", std::string("/") + name);
            }
        }
        const auto kept = check_subscription(req, wanted);
        if (!kept.has_value()) {
            return kept.error();
        }
        if (!subscriptions->replace(req.path_params.at("id"), ecs::to_json(*kept))) {
            return not_there(kSubscription);
        }
        provisioning->changed();
        return Response::json(200, subscription_of(*kept).dump());
    };
    route("PUT", one_phone, "update_subscription", [&](const Request& req) {
        Response no;
        const auto kept = of_caller(req, *subscriptions, kSubscription, no);
        if (!kept.has_value()) {
            return no;
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::ECSServProvSubscription>(req, no);
        return body.has_value() ? update_phone(req, *kept, json(*body)) : no;
    });
    route("PATCH", one_phone, "update_subscription", [&](const Request& req) {
        if (const auto no = wrong_patch_type(req)) {
            return *no;
        }
        Response no;
        const auto kept = of_caller(req, *subscriptions, kSubscription, no);
        if (!kept.has_value()) {
            return no;
        }
        const auto patch =
            sbi_core::http2::parse_json_body<sbi_gen::ECSServProvSubscriptionPatch>(req, no);
        if (!patch.has_value()) {
            return no;
        }
        auto wanted = subscription_of(*kept);
        wanted.merge_patch(json(*patch));
        return update_phone(req, *kept, wanted);
    });
    route("DELETE", one_phone, "unsubscribe", [&](const Request& req) {
        Response no;
        if (!of_caller(req, *subscriptions, kSubscription, no).has_value()) {
            return no;
        }
        if (!subscriptions->remove(req.path_params.at("id"))) {
            return not_there(kSubscription);
        }
        provisioning->follow_soon();
        return no_content();
    });

    // Eecs_TargetEESDiscovery, TS 29.558 6.3.
    route("GET", kProfiles, "find_target", [&](const Request& req) {
        if (!may_ask(req)) {
            return forbidden("the caller is no consumer of this server");
        }
        ecs::Wanted wanted;
        std::string gpsi;
        if (const auto refused = read_query(req, wanted, gpsi)) {
            return *refused;
        }
        wanted.not_dnns = overload->overloaded(); // an application is not moved into the next one
        const auto found = provisioning->answer(std::move(wanted), gpsi);
        return found.empty() ? not_there("target server")
                             : Response::json(200, json{{"ednCnfgInfo", found}}.dump());
    });

    // Eecs_ACREvents, TS 29.558 6.7: a server here hears that its data network is overloaded.
    constexpr const char* kAcrEvent = "ACR events subscription";
    const auto check_acr_events = [&](const Request& req,
                                      const json& wanted) -> tl::expected<Kept, Response> {
        if (!overload->enabled()) {
            return tl::make_unexpected(forbidden("the load of data networks is not followed"));
        }
        std::optional<json> profile;
        for (const auto& [id, stored] : servers->all()) {
            const auto one = ecs::kept_of(stored);
            if (one.owner == req.token_sub && !one.over(Clock::now()) &&
                one.content.at("eesId") == wanted.at("requestorId")) {
                profile.emplace(one.content);
            }
        }
        if (!profile.has_value()) { // TS 23.558 8.8.3.11, pre-condition
            return tl::make_unexpected(forbidden("the caller has no such server registered here"));
        }
        if (const auto error = ecs::acr_events_error(wanted, *profile, *edns)) {
            return tl::make_unexpected(wrong(*error, "MANDATORY_IE_INCORRECT"));
        }
        std::optional<Clock::time_point> asked;
        if (!read_time(wanted, asked)) {
            return tl::make_unexpected(
                wrong("it is not a time to come", "OPTIONAL_IE_INCORRECT", "/expTime"));
        }
        Kept kept;
        kept.owner = req.token_sub;
        kept.expires = granted(asked, phones_longest);
        kept.content = wanted;
        kept.content.erase("expTime");
        return kept;
    };
    route("POST", kAcrEvents, "subscribe_overload", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::AcrEventsSubsc>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto kept = check_acr_events(req, json(*body));
        if (!kept.has_value()) {
            return kept.error();
        }
        const auto id = acr_events->add(ecs::to_json(*kept));
        if (!id.has_value()) {
            return too_many("subscriptions");
        }
        overload->keep_up();
        auto resp = Response::json(201, subscription_of(*kept).dump());
        resp.headers.emplace("location", self_base + kAcrEvents + "/" + *id);
        return resp;
    });
    const auto one_acr_events = std::string(kAcrEvents) + "/{id}";
    const auto update_acr_events = [&](const Request& req, const Kept& before, const json& wanted) {
        auto kept = check_acr_events(req, wanted);
        if (!kept.has_value()) {
            return kept.error();
        }
        kept->told = before.told; // a renewal is no reason to move applications again
        if (!acr_events->replace(req.path_params.at("id"), ecs::to_json(*kept))) {
            return not_there(kAcrEvent);
        }
        overload->keep_up();
        return Response::json(200, subscription_of(*kept).dump());
    };
    route("GET", one_acr_events, "read_overload", [&](const Request& req) {
        Response no;
        const auto kept = of_caller(req, *acr_events, kAcrEvent, no);
        return kept.has_value() ? Response::json(200, subscription_of(*kept).dump()) : no;
    });
    route("PUT", one_acr_events, "update_overload", [&](const Request& req) {
        Response no;
        const auto kept = of_caller(req, *acr_events, kAcrEvent, no);
        if (!kept.has_value()) {
            return no;
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::AcrEventsSubsc>(req, no);
        return body.has_value() ? update_acr_events(req, *kept, json(*body)) : no;
    });
    route("PATCH", one_acr_events, "update_overload", [&](const Request& req) {
        if (const auto no = wrong_patch_type(req)) {
            return *no;
        }
        Response no;
        const auto kept = of_caller(req, *acr_events, kAcrEvent, no);
        if (!kept.has_value() ||
            !sbi_core::http2::parse_json_body<sbi_gen::AcrEventsSubscPatch>(req, no).has_value()) {
            return no;
        }
        const auto sent = json::parse(req.body);
        auto wanted = subscription_of(*kept);
        for (const char* name : {"events", "ednInfo", "notifUri", "expTime"}) {
            if (sent.contains(name)) { // null removes expTime, a DateTimeRm
                wanted.merge_patch({{name, sent.at(name)}});
            }
        }
        try {
            wanted = json(wanted.get<sbi_gen::AcrEventsSubsc>());
        } catch (const json::exception& e) {
            return wrong(e.what(), "MANDATORY_IE_INCORRECT");
        }
        return update_acr_events(req, *kept, wanted);
    });
    route("DELETE", one_acr_events, "unsubscribe_overload", [&](const Request& req) {
        Response no;
        if (!of_caller(req, *acr_events, kAcrEvent, no).has_value()) {
            return no;
        }
        if (!acr_events->remove(req.path_params.at("id"))) {
            return not_there(kAcrEvent);
        }
        overload->keep_up();
        return no_content();
    });
    // The load of a data network, from the ADAES.
    server.add_route(
        "POST",
        std::string(kLoadCallback) + "/{key}",
        [&](const Request& req) {
            const auto body = json::parse(req.body, nullptr, /*allow_exceptions=*/false);
            if (!body.is_object()) {
                return problem_response(
                    400, "Bad Request", "the body is no JSON object", "INVALID_MSG_FORMAT");
            }
            try {
                return overload->reported(req.path_params.at("key"), body)
                           ? no_content()
                           : not_there(kSubscription);
            } catch (const json::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
        },
        sbi_core::http2::RouteAuth::None);

    // Eecs_ECSServiceProvisioning, TS 29.558 6.5: another provider's server asks.
    const auto partner = [&](const Request& req, const json& body, Response& no) {
        const auto* found = ecs::partner_of(provisioning->partners(), req.token_sub);
        if (found == nullptr || !ecs::in_federation(*found, body)) {
            no = forbidden("there is no agreement with the caller");
            return static_cast<const ecs::Partner*>(nullptr);
        }
        if (const auto name = ecs::partner_not_supported(body)) {
            no = wrong(*name + " is not supported", "OPTIONAL_IE_INCORRECT");
            return static_cast<const ecs::Partner*>(nullptr);
        }
        return found;
    };
    route("POST", kPartnerRequest, "partner_request", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ServProvReq>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto* asking = partner(req, json(*body), no);
        if (asking == nullptr) {
            return no;
        }
        const auto found = provisioning->answer(*asking, json(*body));
        return found.empty() ? not_there("edge enabler server for this")
                             : Response::json(200, json{{"ednConfigInfo", found}}.dump());
    });
    constexpr const char* kOfPartner = "partner subscription";
    const auto check_partner = [&](const Request& req,
                                   const json& wanted) -> tl::expected<Kept, Response> {
        Response no;
        const auto* asking = partner(req, wanted, no);
        if (asking == nullptr) {
            return tl::make_unexpected(no);
        }
        if (!wanted.at("notifUri").get<std::string>().starts_with("https://")) {
            return tl::make_unexpected(
                wrong("an https URI is needed", "MANDATORY_IE_INCORRECT", "/notifUri"));
        }
        std::optional<Clock::time_point> asked;
        if (!read_time(wanted, asked)) {
            return tl::make_unexpected(
                wrong("it is not a time to come", "OPTIONAL_IE_INCORRECT", "/expTime"));
        }
        Kept kept;
        kept.owner = req.token_sub;
        kept.expires = granted(asked, phones_longest);
        kept.content = wanted;
        kept.content.erase("expTime");
        // The answer to a subscription has no servers in it: the first notification has.
        return kept;
    };
    route("POST", kPartnerSubscriptions, "partner_subscribe", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ServProvSubsc>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto kept = check_partner(req, json(*body));
        if (!kept.has_value()) {
            return kept.error();
        }
        const auto id = of_partners->add(ecs::to_json(*kept));
        if (!id.has_value()) {
            return too_many("subscriptions");
        }
        provisioning->changed();
        auto resp = Response::json(201, subscription_of(*kept).dump());
        resp.headers.emplace("location", self_base + kPartnerSubscriptions + "/" + *id);
        return resp;
    });
    const auto one_partner = std::string(kPartnerSubscriptions) + "/{id}";
    const auto update_partner = [&](const Request& req, const json& wanted) {
        const auto kept = check_partner(req, wanted);
        if (!kept.has_value()) {
            return kept.error();
        }
        if (!of_partners->replace(req.path_params.at("id"), ecs::to_json(*kept))) {
            return not_there(kOfPartner);
        }
        provisioning->changed();
        return Response::json(200, subscription_of(*kept).dump());
    };
    route("GET", one_partner, "partner_read", [&](const Request& req) {
        Response no;
        const auto kept = of_caller(req, *of_partners, kOfPartner, no);
        return kept.has_value() ? Response::json(200, subscription_of(*kept).dump()) : no;
    });
    route("PUT", one_partner, "partner_update", [&](const Request& req) {
        Response no;
        if (!of_caller(req, *of_partners, kOfPartner, no).has_value()) {
            return no;
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ServProvSubsc>(req, no);
        return body.has_value() ? update_partner(req, json(*body)) : no;
    });
    route("PATCH", one_partner, "partner_update", [&](const Request& req) {
        if (const auto no = wrong_patch_type(req)) {
            return *no;
        }
        Response no;
        const auto kept = of_caller(req, *of_partners, kOfPartner, no);
        if (!kept.has_value()) {
            return no;
        }
        const auto patch = sbi_core::http2::parse_json_body<sbi_gen::ServProvSubscPatch>(req, no);
        if (!patch.has_value()) {
            return no;
        }
        auto wanted = subscription_of(*kept);
        wanted.merge_patch(json(*patch));
        return update_partner(req, wanted);
    });
    route("DELETE", one_partner, "partner_unsubscribe", [&](const Request& req) {
        Response no;
        if (!of_caller(req, *of_partners, kOfPartner, no).has_value()) {
            return no;
        }
        return of_partners->remove(req.path_params.at("id")) ? no_content() : not_there(kOfPartner);
    });

    // Eecs_EASInfoManagement, TS 29.558 6.4: all phones of an application group use one server.
    constexpr const char* kBinding = "common EAS binding";
    const auto is_registered = [&](const Request& req) {
        return std::ranges::any_of(servers->all(), [&](const auto& one) {
            return one.second.at("owner") == req.token_sub;
        });
    };
    // Its registration has ended, so nobody would take its bindings away.
    const auto drop_bindings = [&] {
        std::set<std::string> owners;
        for (const auto& [id, stored] : servers->all()) {
            owners.insert(stored.at("owner").get<std::string>());
        }
        for (const auto& [id, stored] : bindings->all()) {
            if (!owners.contains(stored.at("owner").get<std::string>())) {
                bindings->remove(id);
            }
        }
    };
    route("GET", kBindings, "common_server", [&](const Request& req) {
        if (!is_registered(req)) {
            return forbidden("the caller has no registration here");
        }
        const auto one = [&](const char* name) -> std::string {
            const auto it = req.query_params.find(name);
            return it == req.query_params.end() ? "" : it->second;
        };
        for (const char* name : {"requestor-id", "app-group-id", "eas-id"}) {
            if (one(name).empty()) {
                return problem_response(400,
                                        "Bad Request",
                                        std::string(name) + " is needed",
                                        "MANDATORY_QUERY_PARAM_MISSING",
                                        {sbi_core::invalid_query_param(name, "is needed")});
            }
        }
        json wanted{{"appGroupId", one("app-group-id")}, {"easId", one("eas-id")}};
        auto& bundle = wanted["commEasBdlInfo"];
        const auto [first, last] = req.query_params.equal_range("eas-bdl-id-list");
        for (auto it = first; it != last; ++it) {
            bundle["easIdsList"].push_back(it->second);
        }
        if (!one("main-eas-id").empty()) {
            bundle["mainEasId"] = one("main-eas-id");
        }
        if (!one("eas-bdl-id").empty()) {
            bundle["bdlId"] = one("eas-bdl-id");
        }
        for (const auto& [id, stored] : bindings->all()) {
            if (ecs::same_common(stored.at("content"), wanted)) {
                return Response::json(200, json{{"binding", stored.at("content")}}.dump());
            }
        }
        return no_content();
    });
    std::mutex storing; // two servers may be first at the same moment
    route("POST", kBindings, "store_common", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::CommonEASBindReq>(req, no);
        if (!body.has_value()) {
            return no;
        }
        if (!is_registered(req)) {
            // A 403 says here that there is a common server already.
            return not_there("registration of the caller");
        }
        const auto wanted = json(*body).at("binding");
        if (const auto why = ecs::wrong_bundle(wanted)) {
            return wrong(*why, "OPTIONAL_IE_INCORRECT", "/binding/commEasBdlInfo");
        }
        const std::lock_guard lock(storing);
        for (const auto& [id, stored] : bindings->all()) {
            if (ecs::same_common(stored.at("content"), wanted)) {
                auto out = problem_response(
                    403, "Forbidden", "the group has a common server", "EXISTING_COMMON_EAS");
                auto problem = json::parse(out.body);
                problem.update(stored.at("content"));
                out.body = problem.dump();
                return out;
            }
        }
        const auto id = bindings->add({{"owner", req.token_sub}, {"content", wanted}});
        if (!id.has_value()) {
            return too_many("bindings");
        }
        auto resp = Response::json(201, json{{"binding", wanted}}.dump());
        resp.headers.emplace("location", self_base + kBindings + "/" + *id);
        return resp;
    });
    const auto one_binding = std::string(kBindings) + "/{id}";
    const auto my_binding = [&](const Request& req, Response& no) -> std::optional<json> {
        const auto stored = bindings->get(req.path_params.at("id"));
        if (!stored.has_value()) {
            no = not_there(kBinding);
            return std::nullopt;
        }
        if (stored->at("owner") != req.token_sub) {
            no = forbidden("another caller has stored it");
            return std::nullopt;
        }
        return std::make_optional<json>(stored->at("content"));
    };
    const auto update_binding = [&](const Request& req, const json& kept, const json& wanted) {
        for (const char* name : {"appGroupId", "easId"}) {
            if (wanted.at(name) != kept.at(name)) {
                return wrong(std::string(name) + " cannot be changed",
                             "MANDATORY_IE_INCORRECT",
                             std::string("/") + name);
            }
        }
        if (const auto why = ecs::wrong_bundle(wanted)) {
            return wrong(*why, "OPTIONAL_IE_INCORRECT", "/commEasBdlInfo");
        }
        return bindings->replace(req.path_params.at("id"),
                                 {{"owner", req.token_sub}, {"content", wanted}})
                   ? Response::json(200, wanted.dump())
                   : not_there(kBinding);
    };
    route("GET", one_binding, "read_common", [&](const Request& req) {
        Response no;
        const auto kept = my_binding(req, no);
        return kept.has_value() ? Response::json(200, json{{"binding", *kept}}.dump()) : no;
    });
    route("PUT", one_binding, "update_common", [&](const Request& req) {
        Response no;
        const auto kept = my_binding(req, no);
        if (!kept.has_value()) {
            return no;
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::CommonEASBinding>(req, no);
        return body.has_value() ? update_binding(req, *kept, json(*body)) : no;
    });
    route("PATCH", one_binding, "update_common", [&](const Request& req) {
        if (const auto no = wrong_patch_type(req)) {
            return *no;
        }
        Response no;
        const auto kept = my_binding(req, no);
        if (!kept.has_value()) {
            return no;
        }
        const auto patch =
            sbi_core::http2::parse_json_body<sbi_gen::CommonEASBindingPatch>(req, no);
        if (!patch.has_value()) {
            return no;
        }
        auto wanted = *kept;
        wanted.merge_patch(json(*patch));
        return update_binding(req, *kept, wanted);
    });
    route("DELETE", one_binding, "remove_common", [&](const Request& req) {
        Response no;
        if (!my_binding(req, no).has_value()) {
            return no;
        }
        return bindings->remove(req.path_params.at("id")) ? no_content() : not_there(kBinding);
    });

    // Eecs_ECSDiscovery, TS 29.558 6.6: which partners there are.
    route("POST", kDiscover, "find_partner", [&](const Request& req) {
        if (!may_ask(req) && ecs::partner_of(provisioning->partners(), req.token_sub) == nullptr) {
            return forbidden("the caller is neither a consumer nor a partner of this server");
        }
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EcsInfoDiscoveryReq>(req, no);
        if (!body.has_value()) {
            return no;
        }
        json request = *body;
        for (const char* name : {"notifUri", "appGrpId"}) {
            if (request.contains(name)) {
                return wrong(std::string(name) + " is not supported",
                             "OPTIONAL_IE_INCORRECT",
                             std::string("/") + name);
            }
        }
        if (request.contains("connInf")) {
            request["connInfo"] = request.at("connInf");
        }
        auto wanted = ecs::wanted_by_partner(request);
        for (const auto& place : request.value("ueLoc", json::array())) {
            ecs::add_user_location(wanted.place, place.value("userLocation", json::object()));
        }
        json found = json::array();
        for (const auto& one : provisioning->partners()) {
            if ((one.caller.empty() || one.caller != req.token_sub) &&
                ecs::may_serve(one, wanted)) {
                found.push_back({{"ecs", ecs::ecs_profile(one)}});
            }
        }
        return found.empty() ? not_there("partner for this")
                             : Response::json(200, json{{"ecsInfo", found}}.dump());
    });

    server.add_route(
        "POST",
        std::string(kCallback) + "/{gpsi}",
        [&](const Request& req) {
            const auto body = json::parse(req.body, nullptr, /*allow_exceptions=*/false);
            if (!body.is_object()) {
                return problem_response(
                    400, "Bad Request", "the body is no JSON object", "INVALID_MSG_FORMAT");
            }
            try {
                return provisioning->reported(req.path_params.at("gpsi"), body)
                           ? no_content()
                           : not_there(kSubscription);
            } catch (const json::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
        },
        sbi_core::http2::RouteAuth::None);

    json services = json::array();
    for (const auto& [name, version] : {std::pair{"eecs-eesregistration", "1.2.0"},
                                        std::pair{"eecs-serviceprovisioning", "1.2.0"},
                                        std::pair{"eecs-targeteesdiscovery", "1.2.0"},
                                        std::pair{"eecs-esp", "1.1.0"},
                                        std::pair{"eecs-ae", "1.0.0"},
                                        std::pair{"eecs-eim", "1.1.0"},
                                        std::pair{"eecs-ecsdiscovery", "1.1.0"}}) {
        services.push_back(sbi_core::nrf::service_entry(name, "v1", version, profile_ipv4, port));
    }
    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "AF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices", services}};
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const std::jthread sweep([&](const std::stop_token& stop) {
        provisioning->follow_soon();
        for (int round = 1; sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5));
             ++round) {
            provisioning->expire();
            drop_bindings();
            overload->keep_up();
            if (round % 12 == 0) { // what the NEF or a phone did not take is tried again
                provisioning->follow_soon();
                provisioning->changed();
            }
        }
    });
    if (capif_exposer) {
        capif_exposer->start(server);
    }
    // ADR-1087: who may do what, from the next request on. All lists or none.
    const auto live_lists =
        nf_config::on_change({"providers", "consumers"}, [&](const json& settings) {
            auto providers_now =
                settings.at("providers").get<std::map<std::string, std::set<std::string>>>();
            auto consumers_now = settings.at("consumers").get<std::set<std::string>>();
            providers.set(std::move(providers_now));
            consumers.set(std::move(consumers_now));
            spdlog::info("ecs: the lists of who may do what are new");
        });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("ecs: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    overload->stop();
    provisioning->stop();
    return 0;
}
