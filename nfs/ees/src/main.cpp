// nfs/ees: the Edge Enabler Server. Edge application servers (EAS) register here, phones (their
// Edge Enabler Client) ask which of them they can use, and both are charged on N49 (ADR-0927).
//
// Stage 2: TS 23.558 V19.10.0 8.4.2, 8.4.3 and 8.5. Stage 3: TS 29.558 V19.8.0 5.2 and 8.1
// (TS29558_Eees_EASRegistration.yaml), TS 24.558 V19.5.0 5.2 (TS24558_Eees_EECRegistration.yaml)
// to 5.3 (TS24558_Eees_EASDiscovery.yaml) and 5.7 (TS24558_Eees_EASInformationProvisioning.yaml),
// and TS 32.257 V19.0.0 5.2.4
// (TS32291_Nchf_ConvergedCharging.yaml); TS 29.558 5.10 (TS29558_Eees_EECContextRelocation.yaml);
// specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit
// bca84b6. It registers with the NRF as an AF: TS29510_Nnrf_NFManagement.yaml has no NFType for an
// EES.
//
// DISCLOSED, not hidden: of the 19 APIs of an EES (TS 23.558 table 6.7.2-2) it has thirteen. It
// moves an application when a phone or a server asks, not when it sees a phone leave (ADR-1059). It
// registers itself at an Edge Configuration Server (nfs/ecs) when `ecs` is on. A phone is followed
// at the NEF when it has subscribed to changes; for one discovery its place is only known when the
// request has it. Geographical service areas and schedules of a server are stored but not looked
// at; its KPIs only when a client registers. No optional feature is negotiated.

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
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS24558_Eecs_ServiceProvisioning_grp.hpp"
#include "TS24558_Eees_ACREvents.hpp"
#include "TS24558_Eees_AppContextRelocation.hpp"
#include "TS24558_Eees_EASInformationProvisioning.hpp"
#include "TS29549_SS_ADCCF_DataCollection.hpp"
#include "TS29558_Eecs_ACREvents.hpp"
#include "TS29558_Eecs_EESRegistration_grp.hpp"
#include "TS29558_Eees_ACRManagementEvent.hpp"
#include "TS29558_Eees_ACRParameterInformation.hpp"
#include "TS29558_Eees_ACRStatusUpdate.hpp"
#include "TS29558_Eees_AppClientInformation.hpp"
#include "TS29558_Eees_CommonEASAnnouncement.hpp"
#include "TS29558_Eees_EECContextRelocation.hpp"
#include "TS29558_Eees_SessionWithQoS.hpp"
#include "TS29558_Eees_TrafficInfluenceEAS.hpp"
#include "TS29558_Eees_UEIdentifier.hpp"
#include "TS29558_Eees_UELocation.hpp"
#include "capif_aef/exposer.hpp"
#include "charging.hpp"
#include "client_news.hpp"
#include "clients.hpp"
#include "cloud_servers.hpp"
#include "contexts.hpp"
#include "declarations.hpp"
#include "discovery.hpp"
#include "ecs_link.hpp"
#include "group_servers.hpp"
#include "identities.hpp"
#include "influences.hpp"
#include "load_reports.hpp"
#include "mns_core/live.hpp"
#include "moves.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "overload.hpp"
#include "places.hpp"
#include "qos_sessions.hpp"
#include "registrations.hpp"
#include "ue_tracking/resources.hpp"
#include "watches.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;
using Clock = ees::Registrations::Clock;
using Registration = ees::Registrations::Registration;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/ees/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/ees/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kRegistrations = "/eees-easregistration/v1/registrations";
constexpr const char* kClients = "/eees-eecregistration/v1/registrations";
constexpr const char* kDiscovery = "/eees-easdiscovery/v1/eas-profiles/request-discovery";
constexpr const char* kDeclare = "/eees-easinfoprov/v1/declare";
constexpr const char* kContexts = "/eees-eeccontextreloc/v1/eec-contexts";
constexpr const char* kLocate = "/eees-uelocation/v1/fetch";
constexpr const char* kPlaces = "/eees-uelocation/v1/subscriptions";
constexpr const char* kIdentity = "/eees-ueidentifier/v1/get";
constexpr const char* kIdentityOld = "/eees-ueidentifier/v1/fetch";
constexpr const char* kQos = "/eees-session-with-qos/v1/sessions";
constexpr const char* kQosCallback = "/ees-callback/v1/qos";
constexpr const char* kAnnounce = "/eees-cea/v1/declare";
constexpr const char* kClientNews = "/eees-appclientinformation/v1/subscriptions";
constexpr const char* kInfluences = "/eees-tie/v1/instances";
constexpr const char* kMoves = "/eees-appctxtreloc/v1";
constexpr const char* kPhoneEvents = "/eees-acrevents/v1/subscriptions";
constexpr const char* kServerEvents = "/eees-acrmgntevent/v1/subscriptions";
constexpr const char* kMoveStatus = "/eees-acrstatus-update/v1/request-acrupdate";
constexpr const char* kMoveDetails = "/eees-acr-param/v1/send-acrparamsinfo";
constexpr const char* kWatches = "/eees-easdiscovery/v1/subscriptions";
constexpr const char* kLoad = "/ss-adccf-dc/v1/subscriptions";
constexpr const char* kOverloadCallback = "/ees-callback/v1/overload";
constexpr const char* kCallback = "/ees-callback/v1/monitoring";

sbi_core::http2::TlsConfig ees_tls() {
    return {.cert_path = CERTS_DIR "/ees/cert.pem",
            .key_path = CERTS_DIR "/ees/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(ees_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "ees",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("ees: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("ees: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response wrong(const std::string& detail, const char* cause) {
    return problem_response(400,
                            "Bad Request",
                            detail,
                            cause,
                            {sbi_core::invalid_body_ie(json::json_pointer(""), detail)});
}
Response not_there(const char* what = "registration") {
    return problem_response(404, "Not Found", std::string("no such ") + what, std::nullopt);
}
Response not_theirs(const std::string& detail) {
    return problem_response(403, "Forbidden", detail, std::nullopt);
}
Response not_covered() {
    return problem_response(403,
                            "Forbidden",
                            "the account of the application service provider does not cover it",
                            "QUOTA_EXCEEDED"); // TS 29.122
}
Response not_charged() {
    return problem_response(
        500, "Internal Server Error", "the request could not be charged", "SYSTEM_FAILURE");
}

json representation(const Registration& registration) {
    json out{{"easProf", registration.profile}};
    if (registration.expires.has_value()) {
        out["expTime"] = sbi_core::format_rfc3339(*registration.expires);
    }
    return out;
}

ees::ServiceEvent event_for(ees::Service service, const std::string& owner, const json& profile) {
    ees::ServiceEvent out;
    out.service = service;
    out.eas_id = profile.at("easId").get<std::string>();
    out.provider = profile.value("provId", "");
    out.account = out.provider.empty() ? owner : out.provider;
    return out;
}

std::optional<Response> wrong_patch_type(const Request& req) {
    const auto type = req.headers.find("content-type");
    if (type != req.headers.end() && type->second.starts_with("application/merge-patch+json")) {
        return std::nullopt;
    }
    auto resp = problem_response(
        415, "Unsupported Media Type", "PATCH needs application/merge-patch+json", std::nullopt);
    resp.headers.emplace("accept-patch", "application/merge-patch+json");
    return resp;
}

// EECRegistration as the phone gets it back: with what the EES decided of it.
json representation(const ees::Client& client, const ees::Served& served) {
    auto out = client.content;
    // Of the EES that it came from. And nobody follows the phone here yet, so not promised.
    for (const char* name : {"srcEesId", "endPt", "ueMobilityReq"}) {
        out.erase(name);
    }
    out["eecCntxId"] = client.context_id;
    if (client.expires.has_value()) {
        out["expTime"] = sbi_core::format_rfc3339(*client.expires);
    }
    if (!served.unfulfilled.empty()) {
        out["unfulfillAcProfs"] = served.unfulfilled;
    }
    if (client.content.value("easSelReqInd", false) && !served.chosen.empty()) {
        out["discoveredEas"] = served.chosen;
    }
    return out;
}

} // namespace

int main() {
    sbi_core::init_logging("ees");
    sbi_core::init_tracing("ees");
    const auto config = nf_config::load("ees", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "EES_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address", "EES_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "EES_NRF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "EES_SELF_BASE_URL");
    const auto longest =
        std::chrono::seconds(nf_config::require<int>(config, "registration_max_lifetime_seconds"));
    const auto most_found = nf_config::require<std::size_t>(config, "max_discovered");
    const auto most = nf_config::require<std::size_t>(config, "max_registrations");
    const auto nef_base =
        nf_config::require<std::string>(config, "nef_base_url", "EES_NEF_BASE_URL");
    const auto most_watches = nf_config::require<std::size_t>(config, "max_subscriptions");
    const auto watch_longest =
        std::chrono::seconds(nf_config::require<int>(config, "subscription_max_lifetime_seconds"));
    // Which API callers may register servers of a provider. Empty: not checked.
    mns::Live providers(
        nf_config::require<std::map<std::string, std::set<std::string>>>(config, "providers"));
    mns::Live location_providers(
        nf_config::require<std::set<std::string>>(config, "location_providers"));
    mns::Live client_info_providers(
        nf_config::require<std::set<std::string>>(config, "client_info_providers"));
    mns::Live influence_providers(
        nf_config::require<std::set<std::string>>(config, "influence_providers"));
    const auto most_influenced =
        nf_config::require<std::size_t>(config, "max_influenced_phones"); // in one request
    auto charging_settings = ees::parse_charging(nf_config::require<json>(config, "edge_charging"));
    if (!charging_settings.has_value() || longest.count() < 0 || watch_longest.count() < 1 ||
        most_watches < 1 || most < 1 || most_found < 1 || most_influenced < 1) {
        spdlog::critical("ees: the settings cannot be used: {}",
                         charging_settings.has_value()
                             ? "registration_max_lifetime_seconds, max_registrations, "
                               "max_discovered, max_subscriptions, max_influenced_phones or "
                               "subscription_max_lifetime_seconds"
                             : "edge_charging: " + charging_settings.error());
        return 1;
    }
    if (const char* url = std::getenv("EES_CHF_BASE_URL"); url != nullptr) {
        charging_settings->chf_base_url = url;
    }
    auto ecs_settings = ees::parse_ecs(nf_config::require<json>(config, "ecs"));
    if (!ecs_settings.has_value()) {
        spdlog::critical("ees: the setting ecs cannot be used: {}", ecs_settings.error());
        return 1;
    }
    if (const char* url = std::getenv("EES_ECS_BASE_URL"); url != nullptr) {
        ecs_settings->base_url = url;
    }
    const auto overload = ees::parse_overload(nf_config::require<json>(config, "overload"));
    if (!overload.has_value() || (overload->enabled && !ecs_settings->enabled)) { // ADR-1078
        spdlog::critical("ees: the setting overload cannot be used: {}",
                         overload.has_value() ? "it needs the ECS" : overload.error());
        return 1;
    }
    // Who may hear how many phones and applications are here. Empty: everybody with a token.
    mns::Live load_consumers(nf_config::require<std::set<std::string>>(config, "load_consumers"));
    auto peers = ees::parse_peers(nf_config::require<json>(config, "peer_ees"));
    if (!peers.has_value()) {
        spdlog::critical("ees: the setting peer_ees cannot be used: {}", peers.error());
        return 1;
    }
    auto in_the_cloud = ees::parse_cloud_servers(nf_config::require<json>(config, "cloud_servers"));
    if (!in_the_cloud.has_value()) {
        spdlog::critical("ees: the setting cloud_servers cannot be used: {}", in_the_cloud.error());
        return 1;
    }
    if (!in_the_cloud->empty() && ecs_settings->profile.value("eesId", "").empty()) {
        spdlog::critical("ees: cloud_servers need the name of this server, ecs.profile.eesId");
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "ees",
        nf_config::require<std::string>(config, "advertised_ipv4", "EES_ADVERTISED_IPV4"),
        nrf_base);

    auto valkey = nf_config::state_valkey(config, "EES", "ees");
    if (!valkey.has_value()) {
        spdlog::critical("ees: redis_url is needed, the registrations are kept there");
        return 1;
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "EES_STATE_NAME").value_or("ees"));

    sbi_core::init_metrics(metrics_bind_address);
    auto requests_total = sbi_core::get_meter("ees")->CreateUInt64Counter(
        "ees_requests_total", "Registrations and discoveries, by operation and result");
    const auto counted = [&](const char* operation, Response resp) {
        requests_total->Add(1, {{"operation", operation}, {"result", std::to_string(resp.status)}});
        return resp;
    };

    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    std::unique_ptr<ees::Registrations> registrations;
    std::unique_ptr<ue_tracking::Resources> clients;
    std::unique_ptr<ue_tracking::Resources> subscriptions;
    std::unique_ptr<ees::Watches> watches;
    std::unique_ptr<ees::Contexts> contexts;
    std::unique_ptr<ees::CloudServers> cloud_servers;
    std::unique_ptr<ue_tracking::Resources> phone_events;
    std::unique_ptr<ue_tracking::Resources> server_events;
    std::unique_ptr<ees::Moves> moves;
    std::unique_ptr<ue_tracking::Resources> place_watches;
    std::unique_ptr<ees::Places> places;
    std::unique_ptr<ue_tracking::Resources> kept_qos;
    std::unique_ptr<ees::QosSessions> qos;
    std::unique_ptr<ue_tracking::Resources> client_watches;
    std::unique_ptr<ue_tracking::Resources> kept_influences;
    std::unique_ptr<ees::NefApi> influence_at_nef;
    std::unique_ptr<ees::Influences> influences;
    std::unique_ptr<ue_tracking::Resources> bindings;
    std::unique_ptr<ees::CommonServers> common_servers; // none without an ECS
    std::unique_ptr<ue_tracking::Resources> load_listeners;
    std::unique_ptr<ue_tracking::Resources> group_places;
    std::unique_ptr<ees::GroupServers> group_servers; // without an ECS, when there are peers
    try {
        registrations = std::make_unique<ees::Registrations>(*state.map("registrations"), most);
        clients = std::make_unique<ue_tracking::Resources>(*state.map("clients"), most);
        subscriptions =
            std::make_unique<ue_tracking::Resources>(*state.map("subscriptions"), most_watches);
        contexts = std::make_unique<ees::Contexts>(std::move(*peers),
                                                   ecs_settings->profile.value("eesId", ""),
                                                   nrf_base,
                                                   instance_id,
                                                   ees_tls());
        cloud_servers = std::make_unique<ees::CloudServers>(
            std::move(*in_the_cloud),
            json{{"seleEesId", ecs_settings->profile.value("eesId", "")},
                 {"seleEndpoint", {{"uri", self_base}}}},
            nrf_base,
            instance_id,
            ees_tls());
        bindings = std::make_unique<ue_tracking::Resources>(*state.map("bindings"), most);
        if (ecs_settings->enabled) {
            common_servers = std::make_unique<ees::CommonServers>(
                ees::CommonServers::Settings{
                    .ecs_base = ecs_settings->base_url,
                    .nrf_base = nrf_base,
                    .instance_id = instance_id,
                    .self_base = self_base,
                    .ees_id = ecs_settings->profile.at("eesId").get<std::string>()},
                *bindings,
                ees_tls());
        } else if (!contexts->peers().empty()) {
            group_places = std::make_unique<ue_tracking::Resources>(*state.map("groups"), most);
            group_servers = std::make_unique<ees::GroupServers>(
                ees::GroupServers::Settings{.nrf_base = nrf_base,
                                            .instance_id = instance_id,
                                            .self_base = self_base,
                                            .ees_id = ecs_settings->profile.value("eesId", ""),
                                            .lifetime = longest},
                contexts->peers(),
                *group_places,
                ees_tls());
        }
        phone_events =
            std::make_unique<ue_tracking::Resources>(*state.map("phone-events"), most_watches);
        server_events = std::make_unique<ue_tracking::Resources>(*state.map("server-events"), most);
        load_listeners = std::make_unique<ue_tracking::Resources>(*state.map("load"), most);
        place_watches =
            std::make_unique<ue_tracking::Resources>(*state.map("places"), most_watches);
        places = std::make_unique<ees::Places>(*place_watches);
        kept_qos = std::make_unique<ue_tracking::Resources>(*state.map("qos"), most_watches);
        qos = std::make_unique<ees::QosSessions>(
            ees::QosSessions::Settings{.nef_base = nef_base,
                                       .nrf_base = nrf_base,
                                       .instance_id = instance_id,
                                       .callback_base = self_base + kQosCallback},
            *kept_qos,
            ees_tls());
        client_watches =
            std::make_unique<ue_tracking::Resources>(*state.map("client-watches"), most_watches);
        kept_influences =
            std::make_unique<ue_tracking::Resources>(*state.map("influences"), most_watches);
        influence_at_nef = std::make_unique<ees::NefApi>(
            nef_base, nrf_base, instance_id, "3gpp-traffic-influence", ees_tls());
        influences = std::make_unique<ees::Influences>(*kept_influences, *influence_at_nef);
        moves = std::make_unique<ees::Moves>(*phone_events, *server_events, ees_tls());
        watches = std::make_unique<ees::Watches>(
            ees::Watches::Settings{.nef_base = nef_base,
                                   .nrf_base = nrf_base,
                                   .instance_id = instance_id,
                                   .callback_base = self_base + kCallback,
                                   .most_found = most_found},
            *registrations,
            *subscriptions,
            *state.map("phones"),
            ees_tls());
    } catch (const std::exception& e) {
        spdlog::critical("ees: the registrations cannot be read: {}", e.what());
        return 1;
    }
    ees::Charging charging(*charging_settings, instance_id, nrf_base, ees_tls());

    boost::asio::io_context ioc;
    // ADR-0994: the API invokers of CAPIF beside the callers with a token of the NRF.
    auto server_tls = ees_tls();
    std::unique_ptr<capif::Exposer> capif_exposer;
    try {
        capif_exposer = capif::make_exposer(config, CERTS_DIR, "ees", {"/eees-"}, server_tls);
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

    // What the EES grants of the time that is asked for. "If the expiration time is not present,
    // [...] the registration of EAS never expires" (table 8.1.5.2.2-1), unless the EES has a limit.
    const auto granted =
        [&](std::optional<Clock::time_point> asked) -> std::optional<Clock::time_point> {
        if (longest.count() == 0) {
            return asked;
        }
        const auto latest = Clock::now() + longest;
        return asked.has_value() ? std::min(*asked, latest) : latest;
    };
    const auto allowed = [&](const Request& req, const json& profile) {
        const auto known = providers.now();
        if (known->empty()) {
            return true;
        }
        const auto provider = known->find(profile.value("provId", ""));
        return provider != known->end() && provider->second.contains(req.token_sub);
    };
    // A new content of a registration: checks it and stores it.
    const auto update = [&](const Request& req, Registration registration, const json& wanted) {
        if (const auto error = ees::profile_error(wanted.at("easProf"))) {
            return wrong("easProf: " + *error, "MANDATORY_IE_INCORRECT");
        }
        if (wanted.at("easProf").at("easId") != registration.profile.at("easId")) {
            return wrong("easProf: easId cannot change", "MANDATORY_IE_INCORRECT");
        }
        if (!allowed(req, wanted.at("easProf"))) {
            return not_theirs("the caller may not act for this provider");
        }
        std::optional<Clock::time_point> asked;
        if (wanted.contains("expTime")) {
            asked = sbi_core::parse_rfc3339(wanted.at("expTime").get<std::string>());
            if (!asked.has_value() || *asked <= Clock::now()) {
                return wrong("expTime is not a time to come", "OPTIONAL_IE_INCORRECT");
            }
        }
        registration.profile = wanted.at("easProf");
        registration.expires = granted(asked);
        if (!registrations->replace(registration)) {
            return not_there();
        }
        watches->changed();
        return Response::json(200, representation(registration).dump());
    };
    // The registration in the path, if it is the caller's; else the answer to give.
    const auto of_caller = [&](const Request& req, Response& no) -> std::optional<Registration> {
        auto found = registrations->get(req.path_params.at("registrationId"));
        if (!found.has_value()) {
            no = not_there();
        } else if (found->owner != req.token_sub) {
            no = not_theirs("the registration is of another caller");
            found.reset();
        }
        return found;
    };

    // Eees_EASRegistration, TS 29.558 5.2.2.
    server.add_route("POST", kRegistrations, [&](const Request& req) {
        Response err;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EASRegistration>(req, err);
        if (!body.has_value()) {
            return counted("register", err);
        }
        const json wanted = *body;
        const auto& profile = wanted.at("easProf");
        if (const auto error = ees::profile_error(profile)) {
            return counted("register", wrong("easProf: " + *error, "MANDATORY_IE_INCORRECT"));
        }
        const auto asked =
            body->expTime.has_value() ? sbi_core::parse_rfc3339(*body->expTime) : std::nullopt;
        if (body->expTime.has_value() && (!asked.has_value() || *asked <= Clock::now())) {
            return counted("register",
                           wrong("expTime is not a time to come", "OPTIONAL_IE_INCORRECT"));
        }
        if (!allowed(req, profile)) {
            return counted("register", not_theirs("the caller may not act for this provider"));
        }
        const auto event = event_for(ees::kRegistration, req.token_sub, profile);
        if (event.account.empty()) {
            return counted("register",
                           wrong("easProf: provId is needed", "MANDATORY_IE_INCORRECT"));
        }
        if (const auto answer = charging.before(event); answer != ees::Charging::Answer::Granted) {
            return counted("register",
                           answer == ees::Charging::Answer::Refused ? not_covered()
                                                                    : not_charged());
        }
        const auto registration = registrations->add(req.token_sub, profile, granted(asked));
        if (!registration.has_value()) {
            charging.after(event, 500);
            return counted("register",
                           problem_response(500,
                                            "Internal Server Error",
                                            "too many registrations",
                                            "INSUFFICIENT_RESOURCES"));
        }
        charging.after(event, 201);
        watches->changed();
        auto out = representation(*registration);
        if (body->suppFeat.has_value()) {
            out["suppFeat"] = "0";
        }
        auto resp = Response::json(201, out.dump());
        resp.headers.emplace("location", self_base + kRegistrations + "/" + registration->id);
        return counted("register", std::move(resp));
    });
    const auto one = std::string(kRegistrations) + "/{registrationId}";
    server.add_route("GET", one, [&](const Request& req) {
        Response no;
        const auto found = of_caller(req, no);
        return counted("read",
                       found.has_value() ? Response::json(200, representation(*found).dump()) : no);
    });
    server.add_route("PUT", one, [&](const Request& req) {
        Response no;
        const auto found = of_caller(req, no);
        if (!found.has_value()) {
            return counted("update", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EASRegistration>(req, no);
        return counted("update", body.has_value() ? update(req, *found, json(*body)) : no);
    });
    server.add_route("PATCH", one, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("update", std::move(*resp));
        }
        Response no;
        const auto found = of_caller(req, no);
        if (!found.has_value()) {
            return counted("update", no);
        }
        // EASRegistrationPatch: a whole EASProfile, and a DateTimeRm where null removes the time.
        if (!sbi_core::http2::parse_json_body<sbi_gen::EASRegistrationPatch>(req, no).has_value()) {
            return counted("update", no);
        }
        const auto sent = json::parse(req.body);
        json patch = json::object();
        for (const char* name : {"easProf", "expTime"}) {
            if (sent.contains(name)) {
                patch[name] = sent.at(name);
            }
        }
        auto wanted = representation(*found);
        wanted.merge_patch(patch);
        // A profile that was patched has to be one still.
        try {
            wanted = json(wanted.get<sbi_gen::EASRegistration>());
        } catch (const json::exception& e) {
            return counted("update", wrong(e.what(), "MANDATORY_IE_INCORRECT"));
        }
        return counted("update", update(req, *found, wanted));
    });
    server.add_route("DELETE", one, [&](const Request& req) {
        Response resp;
        const auto found = of_caller(req, resp);
        if (found.has_value()) {
            if (registrations->remove(found->id)) {
                watches->changed();
                resp.status = 204;
            } else {
                resp = not_there();
            }
        }
        return counted("deregister", std::move(resp));
    });

    // Eees_EECRegistration, TS 24.558 5.2.2. Nothing is charged: TS 32.257 names no event for it.
    const auto client_of_caller = [&](const Request& req, Response& no) {
        const auto stored = clients->get(req.path_params.at("registrationId"));
        auto found = stored.has_value() ? std::optional(ees::client_of(*stored)) : std::nullopt;
        if (!found.has_value() || found->over(Clock::now())) {
            no = not_there();
            found.reset();
        } else if (found->owner.empty()) {
            // Another EES brought it, which does not know whose token the phone has. Its ID, which
            // only the phone was told, says that it is the one.
            found->owner = req.token_sub;
        } else if (found->owner != req.token_sub) {
            no = not_theirs("the registration is of another caller");
            found.reset();
        }
        return found;
    };
    // The caller's server with this ID, when its provider may know which phones have an application
    // for it.
    const auto knows_clients = [&](const std::string& owner, const std::string& eas_id) {
        std::optional<Registration> out;
        for (auto& one : registrations->all()) {
            if (one.owner == owner && one.profile.at("easId") == eas_id &&
                client_info_providers.now()->contains(one.profile.value("provId", ""))) {
                out = std::move(one);
            }
        }
        return out;
    };
    ees::ClientNews client_news(
        *client_watches,
        [&](const ees::PlaceWatch& watch) -> std::optional<json> {
            const auto asking = knows_clients(watch.owner, watch.content.at("easId"));
            return asking.has_value() ? std::optional<json>(std::in_place, asking->profile)
                                      : std::nullopt;
        },
        [&](const ees::PlaceWatch& watch, const std::string& gpsi) {
            if (const auto asking = knows_clients(watch.owner, watch.content.at("easId"))) {
                auto event = event_for(ees::kClientInformation, asking->owner, asking->profile);
                event.ue = gpsi;
                charging.report(event, 204);
            }
        },
        ees_tls());
    // Checks a new content, puts it into `client` and says which applications are served.
    const auto take =
        [&](ees::Client& client, const json& wanted, Response& no) -> std::optional<ees::Served> {
        if (const auto error = ees::client_error(wanted)) {
            no = wrong(*error, "MANDATORY_IE_INCORRECT");
            return std::nullopt;
        }
        std::optional<Clock::time_point> asked;
        if (wanted.contains("expTime")) {
            asked = sbi_core::parse_rfc3339(wanted.at("expTime").get<std::string>());
            if (!asked.has_value() || *asked <= Clock::now()) {
                no = wrong("expTime is not a time to come", "OPTIONAL_IE_INCORRECT");
                return std::nullopt;
            }
        }
        auto served = ees::serve(wanted, registrations->all());
        if (!served.any) {
            no = problem_response(404,
                                  "Not Found",
                                  "no server here serves one of the application clients",
                                  "RESOURCE_NOT_FOUND"); // 5.2.2.2.2
            return std::nullopt;
        }
        client.content = wanted;
        // What the EES decides is not the phone's to say.
        for (const char* name : {"discoveredEas", "unfulfillAcProfs", "unfulfilledAcProfs"}) {
            client.content.erase(name);
        }
        client.expires = granted(asked);
        return served;
    };
    const auto update_client = [&](const Request& req, ees::Client client, const json& wanted) {
        for (const char* name : {"eecId", "ueId"}) {
            if (wanted.value(name, "") != client.content.value(name, "")) {
                return wrong(std::string(name) + " cannot change", "MANDATORY_IE_INCORRECT");
            }
        }
        Response no;
        const auto before = client.content;
        const auto served = take(client, wanted, no);
        if (!served.has_value()) {
            return no;
        }
        if (!clients->replace(req.path_params.at("registrationId"), ees::to_json(client))) {
            return not_there();
        }
        client_news.came(client.content, before);
        return Response::json(200, representation(client, *served).dump());
    };
    server.add_route("POST", kClients, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EECRegistration>(req, no);
        if (!body.has_value()) {
            return counted("register client", no);
        }
        ees::Client client{.owner = req.token_sub,
                           .context_id = sbi_core::generate_uuid_v4(),
                           .expires = std::nullopt,
                           .content = {},
                           .used = json::object()};
        const auto served = take(client, json(*body), no);
        if (!served.has_value()) {
            return counted("register client", no);
        }
        // It was at another EES, which gives what it knows. Without that it starts anew: TS 23.558
        // 8.9.1.1.
        if (const auto& content = client.content; content.contains("eecCntxId")) {
            const auto context = contexts->pull(content.at("srcEesId").get<std::string>(),
                                                content.at("eecCntxId").get<std::string>());
            if (context.has_value() && context->at("eecId") == content.at("eecId")) {
                ees::Client before = client;
                ees::take_context(before, *context);
                client.used = std::move(before.used);
                // What the phone says itself is newer.
                before.content.update(client.content);
                client.content = std::move(before.content);
            }
        }
        const auto id = clients->add(ees::to_json(client));
        if (!id.has_value()) {
            return counted("register client",
                           problem_response(500,
                                            "Internal Server Error",
                                            "too many registrations",
                                            "INSUFFICIENT_RESOURCES"));
        }
        client_news.came(client.content, nullptr);
        auto resp = Response::json(201, representation(client, *served).dump());
        resp.headers.emplace("location", self_base + kClients + "/" + *id);
        return counted("register client", std::move(resp));
    });
    const auto one_client = std::string(kClients) + "/{registrationId}";
    server.add_route("PUT", one_client, [&](const Request& req) {
        Response no;
        const auto found = client_of_caller(req, no);
        if (!found.has_value()) {
            return counted("update client", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EECRegistration>(req, no);
        return counted("update client",
                       body.has_value() ? update_client(req, *found, json(*body)) : no);
    });
    server.add_route("PATCH", one_client, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("update client", std::move(*resp));
        }
        Response no;
        const auto found = client_of_caller(req, no);
        if (!found.has_value()) {
            return counted("update client", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EECRegistrationPatch>(req, no);
        if (!body.has_value()) {
            return counted("update client", no);
        }
        auto wanted = found->content;
        wanted.merge_patch(json(*body)); // only what EECRegistrationPatch has
        if (!body->expTime.has_value() && found->expires.has_value()) {
            // Nothing asked: the time it has. It is renewed with a new one.
            wanted["expTime"] = sbi_core::format_rfc3339(*found->expires);
        }
        return counted("update client", update_client(req, *found, wanted));
    });
    server.add_route("DELETE", one_client, [&](const Request& req) {
        Response resp;
        if (client_of_caller(req, resp).has_value()) {
            if (clients->remove(req.path_params.at("registrationId"))) {
                resp.status = 204;
            } else {
                resp = not_there();
            }
        }
        return counted("deregister client", std::move(resp));
    });
    // Whether this client has a registration of this caller.
    const auto is_registered = [&](const std::string& owner, const std::string& eec_id) {
        return std::ranges::any_of(clients->all(), [&](const auto& entry) {
            const auto client = ees::client_of(entry.second);
            return (client.owner == owner || client.owner.empty()) && !client.over(Clock::now()) &&
                   client.content.at("eecId") == eec_id;
        });
    };
    // What the ECS tells the phones of this EES (EESProfile), so it is also what holds here.
    const bool registration_required = ecs_settings->profile.value("eecRegConf", false);

    // Eees_EASDiscovery_EasDiscRequest, TS 24.558 5.3.2.2.2.
    server.add_route("POST", kDiscovery, [&](const Request& req) {
        Response err;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EasDiscoveryReq>(req, err);
        if (!body.has_value()) {
            return counted("discover", err);
        }
        const json request = *body;
        if (request.at("requestorId").size() != 1) {
            return counted("discover",
                           wrong("requestorId needs exactly one of eesId, easId and eecId",
                                 "MANDATORY_IE_INCORRECT"));
        }
        if (const auto client = request.at("requestorId").value("eecId", "");
            registration_required && !client.empty() && !is_registered(req.token_sub, client)) {
            return counted(
                "discover",
                problem_response(
                    403, "Forbidden", "the client has to register first", "REGISTRATION_REQUIRED"));
        }
        if (const auto filter = ees::filter_error(request)) {
            return counted("discover",
                           wrong(*filter + " is not supported", "OPTIONAL_IE_INCORRECT"));
        }
        // TS 23.558 8.5.2.2: the common server of the group, when it has one.
        std::optional<json> common;
        if (const auto group = request.value("easDiscoveryFilter", json::object())
                                   .value("appGroupProfile", json());
            !group.is_null()) {
            if (!group_servers) {
                return counted("discover",
                               wrong("easDiscoveryFilter/appGroupProfile is not supported here",
                                     "OPTIONAL_IE_INCORRECT"));
            }
            common = group_servers->find(group.at("appGrpId").get<std::string>(),
                                         group.at("easId").get<std::string>());
            if (common.has_value() && !common->contains("registration")) { // at another EES
                json one{{"eas", {{"easId", common->at("easId")}, {"endPt", common->at("endPt")}}}};
                if (common->contains("eesEndPt")) {
                    one["eesEndPt"] = common->at("eesEndPt");
                }
                return counted("discover",
                               Response::json(200, json{{"discoveredEas", {one}}}.dump()));
            }
        }
        // Each server that is found is a discovery its provider pays for. One whose provider's
        // account doesn't cover it is left out.
        json found = json::array();
        bool unanswered = false;
        for (const auto& registration : registrations->all()) {
            if (found.size() >= most_found) {
                break;
            }
            if (!ees::fits(registration.profile, request) ||
                (common.has_value() && common->at("registration") != registration.id)) {
                continue;
            }
            auto event = event_for(ees::kDiscovery, registration.owner, registration.profile);
            event.ue = body->ueId.value_or("");
            const auto answer = charging.before(event);
            unanswered = unanswered || answer == ees::Charging::Answer::NoAnswer;
            if (answer != ees::Charging::Answer::Granted) {
                continue;
            }
            charging.after(event, 200);
            json one_found{{"eas", registration.profile}};
            if (registration.expires.has_value()) {
                one_found["lifeTime"] = sbi_core::format_rfc3339(*registration.expires);
            }
            found.push_back(std::move(one_found));
        }
        if (!found.empty()) {
            return counted(
                "discover",
                Response::json(200, json{{"discoveredEas", json(std::move(found))}}.dump()));
        }
        if (unanswered) {
            return counted("discover", not_charged());
        }
        Response none; // "does not result in finding a matching EAS"
        none.status = 204;
        return counted("discover", std::move(none));
    });

    // The registration of this client, by who has it.
    const auto client_of_eec = [&](const std::string& owner, const std::string& eec_id) {
        std::pair<std::string, std::optional<ees::Client>> out;
        for (const auto& [id, stored] : clients->all()) {
            auto one = ees::client_of(stored);
            if ((one.owner == owner || one.owner.empty()) && !one.over(Clock::now()) &&
                one.content.at("eecId") == eec_id) {
                out = {id, std::move(one)};
            }
        }
        return out;
    };

    // Eees_EASInformationProvisioning_Declare, TS 24.558 5.7.2.2.2. Nothing is charged: TS 32.257
    // names no event for it.
    server.add_route("POST", kDeclare, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EASInfoProvReq>(req, no);
        if (!body.has_value()) {
            return counted("declare", no);
        }
        const json request = *body;
        if (const auto error = ees::declaration_error(request)) {
            return counted("declare", wrong(*error, "OPTIONAL_IE_INCORRECT"));
        }
        auto [client_id, client] =
            client_of_eec(req.token_sub, request.at("eecId").get<std::string>());
        if (registration_required && !client.has_value()) {
            return counted(
                "declare",
                problem_response(
                    403, "Forbidden", "the client has to register first", "REGISTRATION_REQUIRED"));
        }
        const auto servers = registrations->all();
        const auto* const server_used = ees::selected(request, servers);
        if (server_used == nullptr) { // this EES starts none
            return counted(
                "declare",
                problem_response(
                    404, "Not Found", "the selected server is not here", "RESOURCE_NOT_FOUND"));
        }
        const auto type = request.value("reqType", "");
        json out = json::object();
        json used{{"easId", server_used->profile.at("easId")},
                  {"endPt", server_used->profile.at("endPt")}};
        if (!request.contains("selEasEndPoints")) {
            auto& found = out["instEasInfo"];
            found["eas"] = server_used->profile;
            if (server_used->expires.has_value()) {
                found["lifeTime"] = sbi_core::format_rfc3339(*server_used->expires);
            }
        }
        if (type == "ACR_SCENARIO_SELECTION_ANNOUNCEMENT") {
            used["ways"] = request.at("selAcrScenarios");
        } else if (type == "ACR_SCENARIO_SELECTION_REQUEST") {
            const auto ways =
                ees::common_ways(request, ecs_settings->profile, server_used->profile);
            if (!ways.empty()) {
                used["ways"] = ways;
                out["selAcrScenarioList"] = ways;
            }
        } else if (request.contains("appGrpId")) {
            used["group"] = request.at("appGrpId");
            const auto binding =
                common_servers ? common_servers->settle(request.at("appGrpId").get<std::string>(),
                                                        *server_used)
                : group_servers
                    ? group_servers->settle(request.at("appGrpId").get<std::string>(), *server_used)
                    : tl::unexpected<std::string>("this EES has no ECS that keeps it and no peers");
            if (!binding.has_value()) {
                // The phone would play alone and not know it.
                return counted("declare",
                               problem_response(503,
                                                "Service Unavailable",
                                                "no common server: " + binding.error(),
                                                std::nullopt));
            }
            if (const auto& place = binding->at("easEndpoints").at(0); place != used.at("endPt")) {
                out["comEasEndpoint"] = place;
                used["endPt"] = place;
                const auto at = binding->value("eesEndpoint", json());
                if (!at.is_null() && at != json{{"uri", self_base}}) {
                    out["comEesEndpoint"] = at;
                }
            }
        }
        if (client.has_value()) {
            client->owner = req.token_sub;
            if (request.contains("eecSvcContSupp")) { // 5.7.2.2.2 c) 3)
                client->content["eecSvcContSupp"] = request.at("eecSvcContSupp");
            }
            if (used.contains("ways") && client->content.contains("ueId")) {
                // TS 29.558 table 8.6.5.2.6-1, event ACR_SELECTION.
                const auto& ue = client->content.at("ueId");
                moves->tell_server(server_used->owner,
                                   server_used->profile.at("easId"),
                                   {{"event", "ACR_SELECTION"},
                                    {"timeStamp", sbi_core::format_rfc3339(Clock::now())},
                                    {"acId", request.at("acId")},
                                    {"ueId", {{"gpsi", ue}}},
                                    {"selACRScen",
                                     {{{"acrList", used.at("ways")},
                                       {"acId", request.at("acId")},
                                       {"ueId", ue}}}}});
            }
            client->used[request.at("acId").get<std::string>()] = std::move(used);
            clients->replace(client_id, ees::to_json(*client));
        }
        if (out.empty()) {
            Response done;
            done.status = 204;
            return counted("declare", std::move(done));
        }
        return counted("declare", Response::json(200, out.dump()));
    });

    // Eees_EECContextRelocation, TS 29.558 5.10. The ID of a context, which only its phone and its
    // EES know, "is used to identify and authorize" it (TS 23.558 8.9.2.2).
    const auto client_of_context = [&](const std::string& context_id) {
        std::optional<std::pair<std::string, ees::Client>> out;
        for (const auto& [id, stored] : clients->all()) {
            if (auto one = ees::client_of(stored);
                one.context_id == context_id && !one.over(Clock::now())) {
                out.emplace(id, std::move(one));
            }
        }
        return out;
    };
    // Registers the client of a context, or changes its registration. No ID: there are too many.
    const auto take_over = [&](const json& context) {
        const auto context_id = context.at("cntxId").get<std::string>();
        auto found = client_of_context(context_id);
        ees::Client client{.owner = "",
                           .context_id = context_id,
                           .expires = std::nullopt,
                           .content = {},
                           .used = json::object()};
        if (found.has_value()) {
            client = found->second;
        }
        const auto before = client.content; // null: it is new here
        ees::take_context(client, context);
        client.expires = granted(std::nullopt);
        auto id =
            found.has_value() ? std::optional(found->first) : clients->add(ees::to_json(client));
        if (found.has_value() && !clients->replace(*id, ees::to_json(client))) {
            id = clients->add(ees::to_json(client)); // it ended this moment
        }
        if (id.has_value()) {
            client_news.came(client.content, before);
        }
        return std::pair{id, client};
    };
    // The IDs of the subscriptions of a client, for its context.
    const auto subscriptions_of = [&](const ees::Client& client) {
        auto out = json::array();
        for (const auto& [id, stored] : subscriptions->all()) {
            if (stored.at("owner") == client.owner &&
                stored.at("content").at("eecId") == client.content.at("eecId")) {
                out.push_back(id);
            }
        }
        return out;
    };
    const auto no_peer = [&] { return not_theirs("the caller is not this EES"); };
    server.add_route("GET", kContexts, [&](const Request& req) {
        const auto one = [&](const char* name) -> std::string {
            const auto it = req.query_params.find(name);
            return it == req.query_params.end() ? "" : it->second;
        };
        for (const char* name : {"ees-id", "eec-cntx-id"}) {
            if (one(name).empty()) {
                return counted(
                    "give context",
                    problem_response(400,
                                     "Bad Request",
                                     std::string(name) + " is needed",
                                     "MANDATORY_QUERY_PARAM_MISSING",
                                     {sbi_core::invalid_query_param(name, "is needed")}));
            }
        }
        json wanted;
        if (const auto text = one("sess-cntxs"); !text.empty()) {
            try {
                wanted = json(json::parse(text).get<sbi_gen::SessionContexts>());
            } catch (const json::exception& e) {
                return counted(
                    "give context",
                    problem_response(400,
                                     "Bad Request",
                                     e.what(),
                                     "OPTIONAL_QUERY_PARAM_INCORRECT",
                                     {sbi_core::invalid_query_param("sess-cntxs", e.what())}));
            }
        }
        if (ees::peer_of(contexts->peers(), one("ees-id"), req.token_sub) == nullptr) {
            return counted("give context", no_peer());
        }
        auto found = client_of_context(one("eec-cntx-id"));
        if (!found.has_value()) {
            return counted("give context", not_there("context"));
        }
        auto& [id, client] = *found;
        const auto context = ees::context_of(client, subscriptions_of(client), wanted);
        // It is the other EES's now: TS 23.558 8.9.1.1 and 8.9.1.4. The registration ends in a
        // minute and not at once, so that an answer that was lost can be asked for again.
        const bool some = !wanted.is_null();
        if (!some || ees::forget_sessions(client, wanted)) {
            const auto soon = Clock::now() + std::chrono::minutes(1);
            client.expires = std::min(client.expires.value_or(soon), soon);
        }
        clients->replace(id, ees::to_json(client));
        return counted("give context", Response::json(200, context.dump()));
    });
    server.add_route("POST", kContexts, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EECContextPush>(req, no);
        if (!body.has_value()) {
            return counted("take context", no);
        }
        const json push = *body;
        if (ees::peer_of(contexts->peers(), push.at("eesId").get<std::string>(), req.token_sub) ==
            nullptr) {
            return counted("take context", no_peer());
        }
        if (push.contains("eecCntxs")) { // feature EdgeApp_3
            return counted("take context",
                           wrong("eecCntxs: one context at a time", "OPTIONAL_IE_INCORRECT"));
        }
        const auto& context = push.at("eecCntx");
        const auto context_id = context.at("cntxId").get<std::string>();
        const auto eec_id = context.at("eecId").get<std::string>();
        if (context_id.empty() || eec_id.empty()) {
            return counted("take context",
                           wrong("eecCntx: cntxId or eecId is empty", "MANDATORY_IE_INCORRECT"));
        }
        const auto servers = registrations->all();
        json ways = json::array();
        if (push.contains("tgtEas")) {
            const auto server_used = std::ranges::find_if(servers, [&](const auto& one) {
                return one.profile.at("endPt") == push.at("tgtEas");
            });
            if (server_used == servers.end()) {
                return counted(
                    "take context",
                    problem_response(
                        404, "Not Found", "the target server is not here", "RESOURCE_NOT_FOUND"));
            }
            if (push.value("acrScenariosSelReq", false)) {
                ways = ees::common_ways(
                    {{"eecSvcContSupp",
                      context.value("/eecSrvContSupp/acrScenarios"_json_pointer, json::array())}},
                    ecs_settings->profile,
                    server_used->profile);
            }
        }
        const auto found = client_of_context(context_id);
        if (found.has_value() && found->second.content.at("eecId") != eec_id) {
            return counted("take context", not_theirs("the context is of another client"));
        }
        const auto [id, client] = take_over(context);
        if (!id.has_value()) {
            return counted("take context",
                           problem_response(500,
                                            "Internal Server Error",
                                            "too many registrations",
                                            "INSUFFICIENT_RESOURCES"));
        }
        json out{{"implReg", {{"regId", *id}}}};
        if (client.expires.has_value()) {
            out["implReg"]["expTime"] = sbi_core::format_rfc3339(*client.expires);
        }
        if (!ways.empty()) {
            out["selAcrScenariosList"] = ways;
        }
        return counted("take context", Response::json(200, out.dump()));
    });

    // The registered servers of an owner with this EAS ID.
    const auto server_of = [&](const std::string& owner, const std::string& eas_id) {
        auto out = registrations->all();
        std::erase_if(out, [&](const auto& one) {
            return one.owner != owner || one.profile.at("easId") != eas_id;
        });
        return out;
    };
    const auto server_at = [&](const json& request, const char* place) {
        std::optional<Registration> out;
        for (auto& one : registrations->all()) {
            if (request.contains(place) && one.profile.at("endPt") == request.at(place) &&
                (!request.contains("easId") || one.profile.at("easId") == request.at("easId"))) {
                out = std::move(one);
            }
        }
        return out;
    };
    const auto started_or_stopped = [](const json& request, const char* place, const char* status) {
        json out{{"event", "ACT_START_STOP"},
                 {"timeStamp", sbi_core::format_rfc3339(Clock::now())},
                 {"easEndPoint", request.at(place)},
                 {"actStatus", status},
                 {"ueId", {{"gpsi", request.at("ueId")}}}};
        if (request.contains("acId")) {
            out["acId"] = request.at("acId");
        }
        if (request.contains("acrParams") && out.at("actStatus") == "ACT_START") {
            out["acrParams"] = request.at("acrParams"); // TS 23.558 8.6.3.2.3, step 2
        }
        return out;
    };
    // Until when a phone is expected at its next place. Why that cannot be used; nothing: it can.
    const auto details_error = [](const json& request) -> std::optional<std::string> {
        const auto until = request.value("/acrParams/predictExpTime"_json_pointer, "");
        return until.empty() || sbi_core::parse_rfc3339(until).has_value()
                   ? std::nullopt
                   : std::optional<std::string>("predictExpTime is not a time");
    };

    // An application that goes to the cloud: its server there hears which EES the phone had.
    const auto tell_cloud = [&](const json& end_point, const json& phones, std::string ac_id) {
        const auto* const there = cloud_servers->find(end_point);
        if (there != nullptr) {
            moves->later([&, there, phones, ac_id = std::move(ac_id)] {
                for (const auto& phone : phones) {
                    cloud_servers->tell(*there, phone.get<std::string>(), ac_id);
                }
            });
        }
    };

    // The context of a client goes to the next EES with its application.
    const auto give_context = [&](const std::string& to,
                                  const std::string& id,
                                  const ees::Client& moving,
                                  const std::string& ue_id,
                                  const json& target) {
        const auto answer =
            contexts->push(to, ees::context_of(moving, subscriptions_of(moving), nullptr), target);
        moves->context_moved(ue_id, answer);
        if (answer.has_value()) { // it is stale here: TS 23.558 8.9.1.4
            auto stale = moving;
            const auto soon = Clock::now() + std::chrono::minutes(1);
            stale.expires = std::min(stale.expires.value_or(soon), soon);
            clients->replace(id, ees::to_json(stale));
        }
    };

    // Moves an application to the next site. `request`: ueId, and acId when it is known.
    const auto move_to_next = [&](const std::string& id,
                                  const ees::Client& moving,
                                  const Registration& source,
                                  const json& request) {
        const auto ue_id = request.at("ueId").get<std::string>();
        const auto eas_id = source.profile.at("easId").get<std::string>();
        const auto next = contexts->next_server(ecs_settings->base_url, eas_id, ue_id);
        ees::PhoneNews news{
            .ue_id = ue_id,
            .eas_id = eas_id,
            .ac_id = request.value("acId", ""),
            .event = "ACR_COMPLETE",
            .content = {{"acrStatus", {{"acrRes", false}, {"failReason", "OTHER"}}}}};
        if (!next.has_value()) {
            moves->tell_phone(std::move(news)); // it stays where it is
            return;
        }
        news.event = "TARGET_INFORMATION";
        news.content = {{"trgtInfo", {{"trgetEASInfo", {{"eas", next->server}}}}}};
        moves->tell_phone(std::move(news));
        auto start = request;
        start["tEasEndpoint"] = next->server.at("endPt");
        moves->tell_server(
            source.owner, eas_id, started_or_stopped(start, "tEasEndpoint", "ACT_START"));
        give_context(next->ees_id, id, moving, ue_id, next->server.at("endPt"));
    };

    // Eees_AppContextRelocation_Determine, TS 24.558 5.5.2.2.2: this EES finds the next server and
    // moves the application (TS 23.558 8.8.2.5).
    server.add_route("POST", std::string(kMoves) + "/determine", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::AcrDetermReq>(req, no);
        if (!body.has_value()) {
            return counted("find next site", no);
        }
        const json request = *body;
        if (!request.contains("ueId")) { // as in AcrInitReq
            return counted("find next site", wrong("ueId is needed", "MANDATORY_IE_MISSING"));
        }
        for (const char* name : {"expectedLocArea", "tunnel_Info"}) { // EdgeApp_2, EdgeApp_3
            if (request.contains(name)) {
                return counted(
                    "find next site",
                    wrong(std::string(name) + " is not supported", "OPTIONAL_IE_INCORRECT"));
            }
        }
        const auto [client_id, client] =
            client_of_eec(req.token_sub, request.at("requestorId").get<std::string>());
        if (!client.has_value()) { // without its context there is nothing to decide with
            return counted(
                "find next site",
                problem_response(
                    403, "Forbidden", "the client has to register first", "REGISTRATION_REQUIRED"));
        }
        if (client->content.contains("ueId") && client->content.at("ueId") != request.at("ueId")) {
            return counted("find next site", not_theirs("the client is on another phone"));
        }
        const auto source = server_at(request, "sEasEndpoint");
        if (!source.has_value()) {
            return counted("find next site",
                           problem_response(404,
                                            "Not Found",
                                            "the server of the application is not here",
                                            "RESOURCE_NOT_FOUND"));
        }
        if (!ecs_settings->enabled) {
            return counted(
                "find next site",
                problem_response(403, "Forbidden", "this EES knows no other sites", std::nullopt));
        }
        auto event = event_for(ees::kRelocation, source->owner, source->profile);
        event.ue = request.at("ueId").get<std::string>();
        if (const auto answer = charging.before(event); answer != ees::Charging::Answer::Granted) {
            return counted("find next site",
                           answer == ees::Charging::Answer::Refused ? not_covered()
                                                                    : not_charged());
        }
        moves->later([&, id = client_id, moving = *client, source = *source, request] {
            move_to_next(id, moving, source, request);
        });
        charging.after(event, 204);
        Response done;
        done.status = 204;
        return counted("find next site", std::move(done));
    });
    // Eees_AppContextRelocation_Initiate, TS 24.558 5.5.2.3.2: the phone moves its application.
    server.add_route("POST", std::string(kMoves) + "/initiate", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::AcrInitReq>(req, no);
        if (!body.has_value()) {
            return counted("start move", no);
        }
        const json request = *body;
        if (!request.contains("ueId")) { // the file says "shall be present" and does not require it
            return counted("start move", wrong("ueId is needed", "MANDATORY_IE_MISSING"));
        }
        for (const char* name : {"easBundleInfo",
                                 "tEasEndPointBundleList",
                                 "ueIds",
                                 "acrModificationParams"}) { // EdgeApp_2, EdgeApp_3
            if (request.contains(name)) {
                return counted(
                    "start move",
                    wrong(std::string(name) + " is not supported", "OPTIONAL_IE_INCORRECT"));
            }
        }
        if (const auto error = details_error(request)) {
            return counted("start move", wrong(*error, "OPTIONAL_IE_INCORRECT"));
        }
        const bool start = request.value("easNotifInd", false);
        const bool cancel = request.value("prevEasNotifInd", false);
        if (((start || cancel) && !request.contains("sEasEndpoint")) ||
            (cancel && !request.contains("prevTEasEndpoint"))) {
            return counted("start move",
                           wrong("sEasEndpoint or prevTEasEndpoint is needed to tell the server",
                                 "MANDATORY_IE_MISSING"));
        }
        auto [client_id, client] =
            client_of_eec(req.token_sub, request.at("requestorId").get<std::string>());
        if (registration_required && !client.has_value()) {
            return counted(
                "start move",
                problem_response(
                    403, "Forbidden", "the client has to register first", "REGISTRATION_REQUIRED"));
        }
        if (client.has_value() && client->content.contains("ueId") &&
            client->content.at("ueId") != request.at("ueId")) {
            return counted("start move", not_theirs("the client is on another phone"));
        }
        const auto source = server_at(request, "sEasEndpoint");
        const auto target = server_at(request, "tEasEndpoint");
        if ((start || cancel) ? !source.has_value() : !source.has_value() && !target.has_value()) {
            return counted("start move",
                           problem_response(404,
                                            "Not Found",
                                            "the server that is to be told is not here",
                                            "RESOURCE_NOT_FOUND"));
        }
        const auto& payer = source.has_value() ? *source : *target;
        auto event = event_for(ees::kRelocation, payer.owner, payer.profile);
        event.ue = request.at("ueId").get<std::string>();
        if (const auto answer = charging.before(event); answer != ees::Charging::Answer::Granted) {
            return counted("start move",
                           answer == ees::Charging::Answer::Refused ? not_covered()
                                                                    : not_charged());
        }
        if (cancel) {
            moves->tell_server(source->owner,
                               source->profile.at("easId"),
                               started_or_stopped(request, "prevTEasEndpoint", "ACT_STOP"));
        }
        if (start) {
            moves->tell_server(source->owner,
                               source->profile.at("easId"),
                               started_or_stopped(request, "tEasEndpoint", "ACT_START"));
        }
        // Its context goes along; the phone does not wait for that.
        const auto context = request.value("eecCtxtReloc", json::object());
        const auto to = context.value("tEesId", "");
        const auto from = context.value("sEesId", "");
        const auto here = ecs_settings->profile.value("eesId", "");
        if (!to.empty() && to != here && client.has_value()) {
            moves->later([&, to, id = client_id, moving = *client, request] {
                give_context(to,
                             id,
                             moving,
                             request.at("ueId").get<std::string>(),
                             request.at("tEasEndpoint"));
            });
        } else if (!from.empty() && from != here && !client.has_value()) {
            moves->later([&, from, id = context.at("eecCtxtId").get<std::string>(), request] {
                const auto found = contexts->pull(from, id);
                if (found.has_value() && found->at("eecId") == request.at("requestorId")) {
                    take_over(*found);
                }
            });
        }
        tell_cloud(request.at("tEasEndpoint"),
                   json::array({request.at("ueId")}),
                   request.value("acId", ""));
        // The details go to the next server too, TS 23.558 8.8.2.4 step 4b: after the context, by
        // which the next EES knows the phone.
        if (!request.value("acrParams", json::object()).empty()) {
            if (target.has_value()) {
                if (request.contains("sEasEndpoint")) {
                    moves->tell_server(target->owner,
                                       target->profile.at("easId"),
                                       started_or_stopped(request, "sEasEndpoint", "ACT_START"));
                }
            } else if (to.empty() || to == here || !request.contains("acId")) {
                spdlog::info("ees: the next server does not hear the details of a move: {}",
                             request.contains("acId") ? "tEesId is not said" : "acId is not said");
            } else {
                moves->later([&,
                              to,
                              details = json{{"eecId", request.at("requestorId")},
                                             {"acId", request.at("acId")},
                                             {"sAsEndPoint", request.at("sEasEndpoint")},
                                             {"tAsEndPoint", request.at("tEasEndpoint")},
                                             {"acrParams", request.at("acrParams")}}] {
                    contexts->send_details(to, details);
                });
            }
        }
        charging.after(event, 204);
        Response done;
        done.status = 204;
        return counted("start move", std::move(done));
    });
    // Eees_ACRParameterInformation_Request, TS 29.558 5.13.2.2: an application is coming here, and
    // its server hears the details of that (TS 23.558 8.8.3.9). TS 32.257 names no charging for it.
    server.add_route("POST", kMoveDetails, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ACRParamsInfo>(req, no);
        if (!body.has_value()) {
            return counted("take details of move", no);
        }
        const json info = *body;
        if (ees::peer_of(contexts->peers(),
                         info.at("requestorId").get<std::string>(),
                         req.token_sub) == nullptr) {
            return counted("take details of move", no_peer());
        }
        if (const auto error = details_error(info)) {
            return counted("take details of move", wrong(*error, "MANDATORY_IE_INCORRECT"));
        }
        const auto target = server_at(info, "tAsEndPoint");
        if (!target.has_value()) {
            return counted(
                "take details of move",
                problem_response(
                    404, "Not Found", "the target server is not here", "RESOURCE_NOT_FOUND"));
        }
        json report{{"event", "ACT_START_STOP"},
                    {"timeStamp", sbi_core::format_rfc3339(Clock::now())},
                    {"easEndPoint", info.at("sAsEndPoint")},
                    {"actStatus", "ACT_START"},
                    {"acrParams", info.at("acrParams")},
                    {"acId", info.at("acId")}};
        // The request names the client. Its phone is known when its context came before.
        for (const auto& [id, stored] : clients->all()) {
            const auto client = ees::client_of(stored);
            if (!client.over(Clock::now()) && client.content.at("eecId") == info.at("eecId") &&
                client.content.contains("ueId")) {
                report["ueId"] = {{"gpsi", client.content.at("ueId")}};
            }
        }
        moves->tell_server(target->owner, target->profile.at("easId"), report);
        Response done;
        done.status = 204;
        return counted("take details of move", std::move(done));
    });
    // Eees_AppContextRelocation_SelectedTargetEAS_Declare, TS 29.558 5.9.2.2: a server has chosen
    // the next one for a phone.
    server.add_route("POST", std::string(kMoves) + "/declare", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::AcrDecReq>(req, no);
        if (!body.has_value()) {
            return counted("declare target", no);
        }
        const json request = *body;
        if (!request.contains("requestorId")) {
            return counted("declare target",
                           wrong("requestorId is needed", "MANDATORY_IE_MISSING"));
        }
        const auto eas_id = request.at("requestorId").get<std::string>();
        if (server_of(req.token_sub, eas_id).empty()) {
            return counted("declare target", not_theirs("the caller has no such server here"));
        }
        json found{
            {"eas", {{"easId", request.at("tEasId")}, {"endPt", request.at("tEasEndpoint")}}}};
        for (const auto& one : registrations->all()) {
            if (one.profile.at("easId") == request.at("tEasId") &&
                one.profile.at("endPt") == request.at("tEasEndpoint")) {
                found["eas"] = one.profile;
            }
        }
        auto phones = request.value("appGrpUeIds", json::array());
        if (std::ranges::find(phones, request.at("ueId")) == phones.end()) {
            phones.push_back(request.at("ueId"));
        }
        for (const auto& phone : phones) {
            moves->tell_phone({.ue_id = phone.get<std::string>(),
                               .eas_id = eas_id,
                               .ac_id = request.value("acId", ""),
                               .event = "TARGET_INFORMATION",
                               .content = {{"trgtInfo", {{"trgetEASInfo", found}}}}});
        }
        tell_cloud(request.at("tEasEndpoint"), phones, request.value("acId", ""));
        Response done;
        done.status = 204;
        return counted("declare target", std::move(done));
    });
    // Eees_ACRStatusUpdate_Request, TS 29.558 5.12: a server tells how the move ended.
    server.add_route("POST", kMoveStatus, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ACRUpdateData>(req, no);
        if (!body.has_value()) {
            return counted("end move", no);
        }
        const json request = *body;
        const auto eas_id = request.at("easId").get<std::string>();
        const auto own = server_of(req.token_sub, eas_id);
        if (own.empty()) {
            return counted("end move", not_theirs("the caller has no such server here"));
        }
        if (!request.contains("actResultInfo") && !request.contains("e3SubscIds") &&
            !request.contains("e3NotificationUri")) {
            return counted("end move", wrong("there is nothing to update", "MANDATORY_IE_MISSING"));
        }
        const auto uri = request.value("e3NotificationUri", "");
        if (!uri.empty() && !uri.starts_with("https://")) {
            return counted(
                "end move",
                wrong("e3NotificationUri: an https URI is needed", "OPTIONAL_IE_INCORRECT"));
        }
        const auto result = request.value("actResultInfo", json());
        auto event = event_for(ees::kRelocationStatus, req.token_sub, own.front().profile);
        event.ue = result.is_object() ? result.at("ueId").get<std::string>() : "";
        if (const auto answer = charging.before(event); answer != ees::Charging::Answer::Granted) {
            return counted("end move",
                           answer == ees::Charging::Answer::Refused ? not_covered()
                                                                    : not_charged());
        }
        if (result.is_object()) {
            const auto& other = result.at("easEndPoint");
            const auto mine = std::ranges::find_if(
                own, [&](const auto& one) { return one.profile.at("endPt") != other; });
            const auto& self = (mine == own.end() ? own.front() : *mine).profile.at("endPt");
            // easEndPoint is "the other EAS to or from which" it went. From: the application is
            // known to be there.
            bool came = false;
            for (const auto& [id, stored] : clients->all()) {
                const auto client = ees::client_of(stored);
                if (client.content.value("ueId", "") == event.ue) {
                    came = came || std::ranges::any_of(client.used, [&](const json& used) {
                               return used.at("easId") == eas_id && used.at("endPt") == other;
                           });
                }
            }
            const auto& from = came ? other : self;
            const auto& to = came ? self : other;
            const bool done = result.at("actResult") == "SUCCESSFUL";
            json status{{"acrRes", done}, {"tEasEndpoint", to}};
            if (!done) {
                status["failReason"] = result.value("actFailureCause", "OTHER");
            }
            if (done) {
                const bool stays = std::ranges::any_of(registrations->all(), [&](const auto& one) {
                    return one.profile.at("easId") == eas_id && one.profile.at("endPt") == to;
                });
                for (const auto& [id, stored] : clients->all()) {
                    auto client = ees::client_of(stored);
                    if (client.content.value("ueId", "") != event.ue) {
                        continue;
                    }
                    auto now = json::object();
                    for (const auto& [application, used] : client.used.items()) {
                        auto next = used;
                        const bool moved = used.at("easId") == eas_id && used.at("endPt") == from &&
                                           request.value("acId", application) == application;
                        if (moved) {
                            next["endPt"] = to;
                        }
                        if (!moved || stays) {
                            now[application] = std::move(next);
                        }
                    }
                    if (now != client.used) {
                        client.used = std::move(now);
                        clients->replace(id, ees::to_json(client));
                    }
                }
            }
            moves->tell_phone({.ue_id = event.ue,
                               .eas_id = eas_id,
                               .ac_id = request.value("acId", ""),
                               .event = "ACR_COMPLETE",
                               .content = {{"acrStatus", status}}});
        }
        charging.after(event, 200);
        if (!request.contains("e3SubscIds") && uri.empty()) {
            Response done;
            done.status = 204;
            return counted("end move", std::move(done));
        }
        // The subscriptions that the server has here now send to it.
        const auto theirs = [&](const json& stored) {
            return stored.at("owner") == req.token_sub &&
                   stored.at("content").at("easId") == eas_id;
        };
        bool all_there = true;
        for (const auto& id : request.value("e3SubscIds", json::array())) {
            const auto stored = server_events->get(id.get<std::string>());
            all_there = all_there && stored.has_value() && theirs(*stored);
        }
        if (all_there && !uri.empty()) {
            const auto named = request.value("e3SubscIds", json::array());
            for (auto [id, stored] : server_events->all()) {
                if (theirs(stored) &&
                    (named.empty() || std::ranges::find(named, json(id)) != named.end())) {
                    stored["content"]["notificationDestination"] = uri;
                    server_events->replace(id, std::move(stored));
                }
            }
        }
        return counted(
            "end move",
            Response::json(200,
                           json{{"e3SubscsStatus", all_there ? "SUCCESSFUL" : "FAILED"}}.dump()));
    });

    // Of a phone or a server that asks for its own subscription.
    const auto listener_of_caller = [&](ue_tracking::Resources& kept,
                                        const Request& req,
                                        Response& no) -> std::optional<ees::Listener> {
        const auto stored = kept.get(req.path_params.at("subscriptionId"));
        auto found = stored.has_value() ? std::optional(ees::listener_of(*stored)) : std::nullopt;
        if (!found.has_value() || (found->expires.has_value() && *found->expires <= Clock::now())) {
            no = not_there("subscription");
            found.reset();
        } else if (found->owner != req.token_sub) {
            no = not_theirs("the subscription is of another caller");
            found.reset();
        }
        return found;
    };
    const auto too_many = [] {
        return problem_response(
            500, "Internal Server Error", "too many subscriptions", "INSUFFICIENT_RESOURCES");
    };

    // Eees_ACREvents, TS 24.558 5.4: a phone hears of the moves of its applications.
    const auto check_phone_events =
        [&](const Request& req, const json& wanted) -> tl::expected<ees::Listener, Response> {
        if (const auto error = ees::phone_events_error(wanted)) {
            return tl::make_unexpected(wrong(*error, "MANDATORY_IE_INCORRECT"));
        }
        const auto client = client_of_eec(req.token_sub, wanted.at("eecId")).second;
        if (registration_required && !client.has_value()) {
            return tl::make_unexpected(problem_response(
                403, "Forbidden", "the client has to register first", "REGISTRATION_REQUIRED"));
        }
        const auto latest = Clock::now() + watch_longest;
        ees::Listener out{
            .owner = req.token_sub,
            .ue_id = wanted.value(
                "ueId", client.has_value() ? client->content.value("ueId", "") : std::string()),
            .expires = latest,
            .content = wanted};
        if (out.ue_id.empty()) {
            return tl::make_unexpected(
                wrong("ueId is needed, here or in the registration", "MANDATORY_IE_MISSING"));
        }
        if (wanted.contains("expTime")) {
            const auto asked = sbi_core::parse_rfc3339(wanted.at("expTime").get<std::string>());
            if (!asked.has_value() || *asked <= Clock::now()) {
                return tl::make_unexpected(
                    wrong("expTime is not a time to come", "OPTIONAL_IE_INCORRECT"));
            }
            out.expires = std::min(*asked, latest);
        }
        for (const char* name :
             {"expTime", "suppFeat", "requestTestNotification", "websockNotifConfig"}) {
            out.content.erase(name);
        }
        return out;
    };
    const auto shown_phone_events = [](const ees::Listener& listener) {
        auto out = listener.content;
        out["expTime"] = sbi_core::format_rfc3339(*listener.expires);
        return out;
    };
    server.add_route("POST", kPhoneEvents, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ACREventsSubscription>(req, no);
        if (!body.has_value()) {
            return counted("subscribe to moves", no);
        }
        const json wanted = *body;
        const auto listener = check_phone_events(req, wanted);
        if (!listener.has_value()) {
            return counted("subscribe to moves", listener.error());
        }
        const auto id = phone_events->add(ees::to_json(*listener));
        if (!id.has_value()) {
            return counted("subscribe to moves", too_many());
        }
        auto out = shown_phone_events(*listener);
        if (wanted.contains("suppFeat")) {
            out["suppFeat"] = "0";
        }
        auto resp = Response::json(201, out.dump());
        resp.headers.emplace("location", self_base + kPhoneEvents + "/" + *id);
        return counted("subscribe to moves", std::move(resp));
    });
    const auto one_phone_events = std::string(kPhoneEvents) + "/{subscriptionId}";
    const auto update_phone_events = [&](const Request& req,
                                         const ees::Listener& before,
                                         const json& wanted) {
        for (const char* name : {"eecId", "ueId"}) { // 5.4.2.4.3
            if (wanted.value(name, "") != before.content.value(name, "")) {
                return wrong(std::string(name) + " cannot change", "MANDATORY_IE_INCORRECT");
            }
        }
        const auto listener = check_phone_events(req, wanted);
        if (!listener.has_value()) {
            return listener.error();
        }
        return phone_events->replace(req.path_params.at("subscriptionId"), ees::to_json(*listener))
                   ? Response::json(200, shown_phone_events(*listener).dump())
                   : not_there("subscription");
    };
    server.add_route("PUT", one_phone_events, [&](const Request& req) {
        Response no;
        const auto found = listener_of_caller(*phone_events, req, no);
        if (!found.has_value()) {
            return counted("subscribe to moves", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ACREventsSubscription>(req, no);
        return counted("subscribe to moves",
                       body.has_value() ? update_phone_events(req, *found, json(*body)) : no);
    });
    server.add_route("PATCH", one_phone_events, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("subscribe to moves", std::move(*resp));
        }
        Response no;
        const auto found = listener_of_caller(*phone_events, req, no);
        if (!found.has_value()) {
            return counted("subscribe to moves", no);
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::ACREventsSubscriptionPatch>(req, no);
        if (!body.has_value()) {
            return counted("subscribe to moves", no);
        }
        auto wanted = shown_phone_events(*found);
        wanted.merge_patch(json(*body)); // only what ACREventsSubscriptionPatch has
        return counted("subscribe to moves", update_phone_events(req, *found, wanted));
    });
    const auto unsubscribe = [&](ue_tracking::Resources& kept, const Request& req) {
        Response resp;
        if (listener_of_caller(kept, req, resp).has_value()) {
            if (kept.remove(req.path_params.at("subscriptionId"))) {
                resp.status = 204;
            } else {
                resp = not_there("subscription");
            }
        }
        return resp;
    };
    server.add_route("DELETE", one_phone_events, [&](const Request& req) {
        return counted("unsubscribe from moves", unsubscribe(*phone_events, req));
    });

    // Eees_ACRManagementEvent, TS 29.558 5.8: a server hears that a phone's application moves.
    const auto shown_server_events = [](const json& content) {
        auto out = content;
        if (auto failed = ees::events_not_told(content); !failed.empty()) {
            out["failEventReports"] = std::move(failed);
        }
        return out;
    };
    // Checks it, charges for it and lets `keep` store it.
    const auto take_server_events = [&](const Request& req,
                                        json wanted,
                                        const std::function<Response(const json&)>& keep) {
        if (const auto error = ees::server_events_error(wanted)) {
            return wrong(*error, "MANDATORY_IE_INCORRECT");
        }
        const auto own = server_of(req.token_sub, wanted.at("easId"));
        if (own.empty()) {
            return not_theirs("the caller has no such server here");
        }
        if (ees::events_not_told(wanted).size() == wanted.at("eventSubscs").size()) {
            return problem_response(
                403, "Forbidden", "this EES tells none of these events", std::nullopt);
        }
        // What the EES says, and features that are not negotiated.
        for (const char* name : {"self",
                                 "suppFeat",
                                 "eventReports",
                                 "failEventReports",
                                 "availabilityInfo",
                                 "requestTestNotification",
                                 "websockNotifConfig"}) {
            wanted.erase(name);
        }
        const auto event = event_for(ees::kRelocationEvents, req.token_sub, own.front().profile);
        if (const auto answer = charging.before(event); answer != ees::Charging::Answer::Granted) {
            return answer == ees::Charging::Answer::Refused ? not_covered() : not_charged();
        }
        auto resp = keep(ees::to_json(
            {.owner = req.token_sub, .ue_id = "", .expires = std::nullopt, .content = wanted}));
        charging.after(event, resp.status);
        return resp;
    };
    server.add_route("POST", kServerEvents, [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::AcrMgntEventsSubscription>(req, no);
        if (!body.has_value()) {
            return counted("subscribe server to moves", no);
        }
        const json wanted = *body;
        return counted("subscribe server to moves",
                       take_server_events(req, wanted, [&](const json& stored) {
                           const auto id = server_events->add(stored);
                           if (!id.has_value()) {
                               return too_many();
                           }
                           auto out = shown_server_events(stored.at("content"));
                           if (wanted.contains("suppFeat")) {
                               out["suppFeat"] = "0";
                           }
                           auto resp = Response::json(201, out.dump());
                           resp.headers.emplace("location", self_base + kServerEvents + "/" + *id);
                           return resp;
                       }));
    });
    server.add_route("GET", kServerEvents, [&](const Request& req) {
        auto out = json::array();
        for (const auto& [id, stored] : server_events->all()) {
            if (stored.at("owner") == req.token_sub) {
                auto one = shown_server_events(stored.at("content"));
                one["self"] = self_base + kServerEvents + "/" + id;
                out.push_back(std::move(one));
            }
        }
        return counted("read subscriptions to moves", Response::json(200, out.dump()));
    });
    const auto one_server_events = std::string(kServerEvents) + "/{subscriptionId}";
    server.add_route("GET", one_server_events, [&](const Request& req) {
        Response no;
        const auto found = listener_of_caller(*server_events, req, no);
        return counted("read subscriptions to moves",
                       found.has_value()
                           ? Response::json(200, shown_server_events(found->content).dump())
                           : no);
    });
    const auto update_server_events =
        [&](const Request& req, const ees::Listener& before, const json& wanted) {
            if (wanted.at("easId") != before.content.at("easId")) { // 5.8.2.3.2
                return wrong("easId cannot change", "MANDATORY_IE_INCORRECT");
            }
            return take_server_events(req, wanted, [&](const json& stored) {
                return server_events->replace(req.path_params.at("subscriptionId"), stored)
                           ? Response::json(200, shown_server_events(stored.at("content")).dump())
                           : not_there("subscription");
            });
        };
    server.add_route("PUT", one_server_events, [&](const Request& req) {
        Response no;
        const auto found = listener_of_caller(*server_events, req, no);
        if (!found.has_value()) {
            return counted("subscribe server to moves", no);
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::AcrMgntEventsSubscription>(req, no);
        return counted("subscribe server to moves",
                       body.has_value() ? update_server_events(req, *found, json(*body)) : no);
    });
    server.add_route("PATCH", one_server_events, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("subscribe server to moves", std::move(*resp));
        }
        Response no;
        const auto found = listener_of_caller(*server_events, req, no);
        if (!found.has_value()) {
            return counted("subscribe server to moves", no);
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::AcrMgntEventsSubscriptionPatch>(req, no);
        if (!body.has_value()) {
            return counted("subscribe server to moves", no);
        }
        auto wanted = found->content;
        wanted.merge_patch(json(*body)); // only what AcrMgntEventsSubscriptionPatch has
        return counted("subscribe server to moves", update_server_events(req, *found, wanted));
    });
    server.add_route("DELETE", one_server_events, [&](const Request& req) {
        return counted("unsubscribe server from moves", unsubscribe(*server_events, req));
    });

    // Eees_SessionWithQoS, TS 29.558 5.6: a server orders the quality of a phone's connection.
    const auto no_quality = [](const ees::Refusal& refusal) {
        const auto cause = refusal.cause.empty() ? std::nullopt : std::optional(refusal.cause);
        switch (refusal.status) {
            case 403:
                return problem_response(
                    403, "Forbidden", "the core does not give this quality", cause);
            case 404:
                return not_there("session");
            case 500:
                return problem_response(500, "Internal Server Error", "too many sessions", cause);
            default:
                return problem_response(
                    503, "Service Unavailable", "the core does not answer", std::nullopt);
        }
    };
    // What the EES says itself, and features that are not negotiated.
    const auto plain_qos = [](json session) {
        for (const char* name :
             {"self", "suppFeat", "requestTestNotification", "websockNotifConfig"}) {
            session.erase(name);
        }
        return session;
    };
    // Checks it, charges for it and lets `order` get it from the core.
    const auto take_qos = [&](const Request& req,
                              const json& wanted,
                              const std::function<Response(const json&)>& order) {
        const auto own = server_of(req.token_sub, wanted.at("easId"));
        if (own.empty()) {
            return not_theirs("the caller has no such server here");
        }
        if (const auto error = ees::qos_error(wanted)) {
            return wrong(*error, "OPTIONAL_IE_INCORRECT");
        }
        const auto event = event_for(ees::kSessionWithQos, req.token_sub, own.front().profile);
        if (const auto answer = charging.before(event); answer != ees::Charging::Answer::Granted) {
            return answer == ees::Charging::Answer::Refused ? not_covered() : not_charged();
        }
        auto resp = order(plain_qos(wanted));
        charging.after(event, resp.status);
        return resp;
    };
    const auto qos_of_caller = [&](const Request& req, Response& no) -> std::optional<json> {
        const auto stored = kept_qos->get(req.path_params.at("sessionId"));
        if (!stored.has_value()) {
            no = not_there("session");
        } else if (stored->at("owner") != req.token_sub) {
            no = not_theirs("the session is of another caller");
        } else {
            return std::optional<json>(std::in_place, stored->at("content"));
        }
        return std::nullopt;
    };
    server.add_route("POST", kQos, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::SessionWithQoS>(req, no);
        if (!body.has_value()) {
            return counted("order quality", no);
        }
        const json wanted = *body;
        return counted("order quality", take_qos(req, wanted, [&](const json& session) {
                           const auto id = qos->add(req.token_sub, session);
                           if (!id.has_value()) {
                               return no_quality(id.error());
                           }
                           auto out = session;
                           if (wanted.contains("suppFeat")) {
                               out["suppFeat"] = "0";
                           }
                           auto resp = Response::json(201, out.dump());
                           resp.headers.emplace("location", self_base + kQos + "/" + *id);
                           return resp;
                       }));
    });
    server.add_route("GET", kQos, [&](const Request& req) {
        const auto [first, last] = req.query_params.equal_range("eas-id");
        auto out = json::array();
        for (const auto& [id, stored] : kept_qos->all()) {
            auto one = stored.at("content");
            if (stored.at("owner") != req.token_sub ||
                (first != last && first->second != one.at("easId").get<std::string>())) {
                continue;
            }
            one["self"] = self_base + kQos + "/" + id;
            out.push_back(std::move(one));
        }
        return counted("read quality", Response::json(200, out.dump()));
    });
    const auto one_qos = std::string(kQos) + "/{sessionId}";
    server.add_route("GET", one_qos, [&](const Request& req) {
        Response no;
        const auto found = qos_of_caller(req, no);
        return counted("read quality", found.has_value() ? Response::json(200, found->dump()) : no);
    });
    const auto update_qos = [&](const Request& req, const json& before, const json& wanted) {
        if (const auto name = ees::qos_fixed(before, wanted)) {
            return wrong(*name + " cannot change", "MANDATORY_IE_INCORRECT");
        }
        return take_qos(req, wanted, [&](const json& session) {
            const auto refused = qos->change(req.path_params.at("sessionId"), session);
            return refused.has_value() ? no_quality(*refused) : Response::json(200, session.dump());
        });
    };
    server.add_route("PUT", one_qos, [&](const Request& req) {
        Response no;
        const auto found = qos_of_caller(req, no);
        if (!found.has_value()) {
            return counted("order quality", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::SessionWithQoS>(req, no);
        return counted("order quality",
                       body.has_value() ? update_qos(req, *found, json(*body)) : no);
    });
    server.add_route("PATCH", one_qos, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("order quality", std::move(*resp));
        }
        Response no;
        const auto found = qos_of_caller(req, no);
        if (!found.has_value()) {
            return counted("order quality", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::SessionWithQoSPatch>(req, no);
        if (!body.has_value()) {
            return counted("order quality", no);
        }
        auto wanted = *found;
        wanted.merge_patch(json(*body)); // only what SessionWithQoSPatch has
        return counted("order quality", update_qos(req, *found, wanted));
    });
    server.add_route("DELETE", one_qos, [&](const Request& req) {
        Response resp;
        if (qos_of_caller(req, resp).has_value()) {
            if (qos->end(req.path_params.at("sessionId"))) {
                resp.status = 204;
            } else {
                resp = not_there("session");
            }
        }
        return counted("end quality", std::move(resp));
    });
    server.add_route(
        "POST",
        std::string(kQosCallback) + "/{sessionId}",
        [&](const Request& req) {
            Response no;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::UserPlaneNotificationData>(req, no);
            if (!body.has_value()) {
                return counted("news of quality", no);
            }
            if (!qos->notified(req.path_params.at("sessionId"), json(*body))) {
                return counted("news of quality", not_there("session"));
            }
            Response done;
            done.status = 204;
            return counted("news of quality", std::move(done));
        },
        sbi_core::http2::RouteAuth::None);
    // Eees_TrafficInfluenceEAS, TS 29.558 5.15: a server asks the core to lead phones' traffic to
    // it here. Not charged here: TS 32.257 names no charging for it. The NEF charges its own calls.
    const auto not_led = [](const ees::Refusal& refusal) {
        const auto cause = refusal.cause.empty() ? std::nullopt : std::optional(refusal.cause);
        switch (refusal.status) {
            case 403:
                return problem_response(
                    403, "Forbidden", "the core does not lead this traffic", cause);
            case 404:
                return not_there("instance");
            case 500:
                return problem_response(500, "Internal Server Error", "too many instances", cause);
            default:
                return problem_response(
                    503, "Service Unavailable", "the core does not answer", std::nullopt);
        }
    };
    // The caller's server with this ID, when the operator lets its provider lead traffic.
    const auto may_influence = [&](const std::string& owner, const std::string& eas_id) {
        std::optional<Registration> out;
        for (auto& one : server_of(owner, eas_id)) {
            if (influence_providers.now()->contains(one.profile.value("provId", ""))) {
                out = std::move(one);
            }
        }
        return out;
    };
    const auto may_not_influence = [&] {
        return not_theirs("the caller has no such server here whose provider may lead traffic");
    };
    const auto influence_of_caller = [&](const Request& req, Response& no) -> std::optional<json> {
        const auto stored = kept_influences->get(req.path_params.at("instanceId"));
        if (!stored.has_value()) {
            no = not_there("instance");
        } else if (stored->at("owner") != req.token_sub) {
            no = not_theirs("the instance is of another caller");
        } else {
            return std::optional<json>(std::in_place, stored->at("content"));
        }
        return std::nullopt;
    };
    server.add_route("POST", kInfluences, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::AppTrafficInfluence>(req, no);
        if (!body.has_value()) {
            return counted("lead traffic", no);
        }
        const json wanted = *body;
        // The file does not ask for it, table 8.12.5.2.2-1 does.
        if (wanted.value("requestorId", "").empty()) {
            return counted("lead traffic", wrong("requestorId is needed", "MANDATORY_IE_MISSING"));
        }
        const auto own = may_influence(req.token_sub, wanted.at("requestorId"));
        if (!own.has_value()) {
            return counted("lead traffic", may_not_influence());
        }
        const auto content = ees::influence_after(std::nullopt, wanted);
        if (!content.has_value()) {
            return counted("lead traffic", wrong(content.error(), "MANDATORY_IE_INCORRECT"));
        }
        if (content->contains("tgtUes") && content->at("tgtUes").size() > most_influenced) {
            return counted(
                "lead traffic",
                wrong("more than " + std::to_string(most_influenced) + " phones and groups",
                      "MANDATORY_IE_INCORRECT"));
        }
        const auto traffic = ees::influence_traffic(own->profile);
        if (!traffic.has_value()) {
            return counted("lead traffic",
                           problem_response(403, "Forbidden", traffic.error(), std::nullopt));
        }
        const auto id = influences->add(req.token_sub, *content, *traffic);
        if (!id.has_value()) {
            return counted("lead traffic", not_led(id.error()));
        }
        auto out = *content;
        if (wanted.contains("suppFeat")) {
            out["suppFeat"] = "0";
        }
        auto resp = Response::json(201, out.dump());
        resp.headers.emplace("location", self_base + kInfluences + "/" + *id);
        return counted("lead traffic", std::move(resp));
    });
    const auto one_influence = std::string(kInfluences) + "/{instanceId}";
    server.add_route("GET", one_influence, [&](const Request& req) {
        Response no;
        const auto found = influence_of_caller(req, no);
        return counted("read influence",
                       found.has_value() ? Response::json(200, found->dump()) : no);
    });
    const auto update_influence = [&](const Request& req, const json& before, const json& wanted) {
        const auto& eas_id = before.at("requestorId");
        if (wanted.value("requestorId", json(eas_id)) != eas_id) {
            return wrong("requestorId cannot change", "MANDATORY_IE_INCORRECT");
        }
        if (!may_influence(req.token_sub, eas_id).has_value()) {
            return may_not_influence();
        }
        const auto changed =
            influences->change(req.path_params.at("instanceId"), wanted, most_influenced);
        if (!changed.wrong.empty()) {
            return wrong(changed.wrong, "MANDATORY_IE_INCORRECT");
        }
        return changed.refused.has_value() ? not_led(*changed.refused)
                                           : Response::json(200, changed.content.dump());
    };
    server.add_route("PUT", one_influence, [&](const Request& req) {
        Response no;
        const auto found = influence_of_caller(req, no);
        if (!found.has_value()) {
            return counted("lead traffic", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::AppTrafficInfluence>(req, no);
        return counted("lead traffic",
                       body.has_value() ? update_influence(req, *found, json(*body)) : no);
    });
    server.add_route("PATCH", one_influence, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("lead traffic", std::move(*resp));
        }
        Response no;
        const auto found = influence_of_caller(req, no);
        if (!found.has_value()) {
            return counted("lead traffic", no);
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::AppTrafficInfluencePatch>(req, no);
        return counted("lead traffic",
                       body.has_value() ? update_influence(req, *found, json(*body)) : no);
    });
    server.add_route("DELETE", one_influence, [&](const Request& req) {
        Response resp;
        if (influence_of_caller(req, resp).has_value()) {
            if (const auto refused = influences->end(req.path_params.at("instanceId"))) {
                resp = not_led(*refused);
            } else {
                resp.status = 204;
            }
        }
        return counted("end influence", std::move(resp));
    });

    // Eees_UEIdentifier, TS 29.558 5.4: who the phone at an address is, for a registered server.
    // Not charged: TS 32.257 names no charging for it.
    ees::Identities identities(nef_base, nrf_base, instance_id, ees_tls());
    const auto nobody = [](int status) {
        switch (status) {
            case 403:
                return problem_response(
                    403, "Forbidden", "the core does not allow it", std::nullopt);
            case 404:
                return problem_response(
                    404, "Not Found", "the core knows no phone at this address", std::nullopt);
            default:
                return problem_response(
                    503, "Service Unavailable", "the core does not answer", std::nullopt);
        }
    };
    server.add_route("POST", kIdentity, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::UserInfo>(req, no);
        if (!body.has_value()) {
            return counted("identify", no);
        }
        const json request = *body;
        if (!request.contains("ipAddr")) {
            return counted("identify", wrong("only ipAddr is supported", "OPTIONAL_IE_INCORRECT"));
        }
        auto servers = request.value("easIds", std::vector<std::string>{});
        if (servers.empty()) {
            servers.push_back(request.value("requestorId", ""));
        }
        json out{{"ueIds", json::array()}};
        for (const auto& eas_id : servers) {
            if (server_of(req.token_sub, eas_id).empty()) {
                return counted("identify", not_theirs("the caller has no such server here"));
            }
            const auto id = identities.of(request.at("ipAddr"), eas_id);
            if (!id.has_value()) {
                return counted("identify", nobody(id.error()));
            }
            out["ueIds"].push_back({{"afSpecUeId", *id}, {"easId", eas_id}});
        }
        if (request.contains("suppFeat")) {
            out["suppFeat"] = "0";
        }
        return counted("identify", Response::json(200, out.dump()));
    });
    server.add_route("POST", kIdentityOld, [&](const Request& req) { // deprecated by the TS
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::UserInformation_Eees_UEIdentifier>(req, no);
        if (!body.has_value()) {
            return counted("identify", no);
        }
        if (server_of(req.token_sub, body->easId).empty()) {
            return counted("identify", not_theirs("the caller has no such server here"));
        }
        const auto id = identities.of(json(body->ipAddr), body->easId);
        return counted("identify",
                       id.has_value() ? Response::json(200, json(*id).dump()) : nobody(id.error()));
    });
    // Eees_UELocation, TS 29.558 5.3: where a phone is, for the servers of the providers that the
    // operator has named. Whether the customer agrees is not asked at the UDM.
    const auto place_event = [&](const Registration& asking, const std::string& gpsi) {
        auto event = event_for(ees::kLocation, asking.owner, asking.profile);
        event.ue = gpsi;
        return event;
    };
    const auto may_locate = [&](const std::string& owner, const std::string& eas_id) {
        std::optional<Registration> out;
        for (auto& one : registrations->all()) {
            if (one.owner == owner && (eas_id.empty() || one.profile.at("easId") == eas_id) &&
                location_providers.now()->contains(one.profile.value("provId", ""))) {
                out = std::move(one);
            }
        }
        return out;
    };
    const auto may_not_locate = [&] {
        return not_theirs("the caller has no server here whose provider may locate phones");
    };
    watches->also(*places, [&](const ees::PlaceWatch& watch) {
        if (const auto asking = may_locate(watch.owner, watch.content.at("easId"))) {
            charging.report(place_event(*asking, watch.content.at("ueId")), 204);
        }
    });
    server.add_route("POST", kLocate, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::LocationRequest>(req, no);
        if (!body.has_value()) {
            return counted("locate", no);
        }
        const json request = *body;
        const auto asking = may_locate(req.token_sub, "");
        if (!asking.has_value()) {
            return counted("locate", may_not_locate());
        }
        if (const auto error = ees::place_error(request)) {
            return counted("locate", wrong(*error, "OPTIONAL_IE_INCORRECT"));
        }
        const auto gpsi = request.at("ueId").get<std::string>();
        const auto event = place_event(*asking, gpsi);
        if (const auto answer = charging.before(event); answer != ees::Charging::Answer::Granted) {
            return counted(
                "locate", answer == ees::Charging::Answer::Refused ? not_covered() : not_charged());
        }
        const auto place = watches->locate(gpsi);
        charging.after(event, place.empty() ? 404 : 200);
        if (place.empty()) {
            return counted("locate",
                           problem_response(
                               404, "Not Found", "nobody says where this phone is", std::nullopt));
        }
        json out{{"ueLocation", {{"userLocation", place}}}};
        if (request.contains("suppFeat")) {
            out["suppFeat"] = "0";
        }
        return counted("locate", Response::json(200, out.dump()));
    });
    const auto shown_place = [](const ees::PlaceWatch& watch) {
        auto out = watch.content;
        if (watch.expires.has_value()) {
            out["expTime"] = sbi_core::format_rfc3339(*watch.expires);
        }
        return out;
    };
    // What is kept of a subscription: how long, and without what the EES says itself.
    const auto watch_for = [&](const Request& req,
                               const json& wanted,
                               std::int64_t reports,
                               Response& no) -> std::optional<ees::PlaceWatch> {
        auto until = Clock::now() + watch_longest;
        const auto events = wanted.value("eventReq", json::object());
        for (const auto& asked :
             {wanted.value("expTime", ""), events.value("monDur", std::string())}) {
            if (asked.empty()) {
                continue;
            }
            const auto end = sbi_core::parse_rfc3339(asked);
            if (!end.has_value() || *end <= Clock::now()) {
                no = wrong(asked + " is not a time to come", "OPTIONAL_IE_INCORRECT");
                return std::nullopt;
            }
            until = std::min(until, *end);
        }
        ees::PlaceWatch watch{
            .owner = req.token_sub, .expires = until, .content = wanted, .reports = reports};
        for (const char* name : {"expTime",
                                 "suppFeat",
                                 "requestTestNotification",
                                 "websockNotifConfig",
                                 "revocationNotifUri"}) {
            watch.content.erase(name);
        }
        return watch;
    };
    // Checks it, charges for it and lets `keep` store it.
    const auto take_place = [&](const Request& req,
                                const json& wanted,
                                std::int64_t reports,
                                const std::function<Response(const ees::PlaceWatch&)>& keep) {
        const auto asking = may_locate(req.token_sub, wanted.at("easId"));
        if (!asking.has_value()) {
            return may_not_locate();
        }
        if (const auto error = ees::place_events_error(wanted)) {
            return wrong(*error, "OPTIONAL_IE_INCORRECT");
        }
        Response no;
        auto taken = watch_for(req, wanted, reports, no);
        if (!taken.has_value()) {
            return no;
        }
        auto& watch = *taken;
        const auto gpsi = wanted.at("ueId").get<std::string>();
        const auto event = place_event(*asking, gpsi);
        if (const auto answer = charging.before(event); answer != ees::Charging::Answer::Granted) {
            return answer == ees::Charging::Answer::Refused ? not_covered() : not_charged();
        }
        if (!wanted.value("/eventReq/immRep"_json_pointer, false)) {
            watch.told = watches->locate(gpsi); // only what comes later is told
        }
        auto resp = keep(watch);
        charging.after(event, resp.status);
        if (resp.status / 100 == 2) {
            watches->follow_soon();
            watches->changed();
        }
        return resp;
    };
    server.add_route("POST", kPlaces, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::LocationSubscription>(req, no);
        if (!body.has_value()) {
            return counted("subscribe to location", no);
        }
        const json wanted = *body;
        return counted("subscribe to location",
                       take_place(req, wanted, 0, [&](const ees::PlaceWatch& watch) {
                           const auto id = place_watches->add(ees::to_json(watch));
                           if (!id.has_value()) {
                               return too_many();
                           }
                           auto out = shown_place(watch);
                           if (wanted.contains("suppFeat")) {
                               out["suppFeat"] = "0";
                           }
                           auto resp = Response::json(201, out.dump());
                           resp.headers.emplace("location", self_base + kPlaces + "/" + *id);
                           return resp;
                       }));
    });
    const auto one_place = std::string(kPlaces) + "/{subscriptionId}";
    const auto place_of_caller = [&](const Request& req,
                                     Response& no) -> std::optional<ees::PlaceWatch> {
        const auto stored = place_watches->get(req.path_params.at("subscriptionId"));
        auto found =
            stored.has_value() ? std::optional(ees::place_watch_of(*stored)) : std::nullopt;
        if (!found.has_value() || found->over(Clock::now())) {
            no = not_there("subscription");
            found.reset();
        } else if (found->owner != req.token_sub) {
            no = not_theirs("the subscription is of another caller");
            found.reset();
        }
        return found;
    };
    const auto update_place = [&](const Request& req,
                                  const ees::PlaceWatch& before,
                                  const json& wanted) {
        for (const char* name : {"easId", "ueId"}) { // 5.3.2.5.2
            if (wanted.value(name, "") != before.content.value(name, "")) {
                return wrong(std::string(name) + " cannot change", "MANDATORY_IE_INCORRECT");
            }
        }
        return take_place(req, wanted, before.reports, [&](const ees::PlaceWatch& watch) {
            return place_watches->replace(req.path_params.at("subscriptionId"), ees::to_json(watch))
                       ? Response::json(200, shown_place(watch).dump())
                       : not_there("subscription");
        });
    };
    server.add_route("GET", one_place, [&](const Request& req) {
        Response no;
        const auto found = place_of_caller(req, no);
        return counted("read location subscription",
                       found.has_value() ? Response::json(200, shown_place(*found).dump()) : no);
    });
    server.add_route("PUT", one_place, [&](const Request& req) {
        Response no;
        const auto found = place_of_caller(req, no);
        if (!found.has_value()) {
            return counted("subscribe to location", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::LocationSubscription>(req, no);
        return counted("subscribe to location",
                       body.has_value() ? update_place(req, *found, json(*body)) : no);
    });
    server.add_route("PATCH", one_place, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("subscribe to location", std::move(*resp));
        }
        Response no;
        const auto found = place_of_caller(req, no);
        if (!found.has_value()) {
            return counted("subscribe to location", no);
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::LocationSubscriptionPatch>(req, no);
        if (!body.has_value()) {
            return counted("subscribe to location", no);
        }
        auto wanted = shown_place(*found);
        wanted.merge_patch(json(*body)); // only what LocationSubscriptionPatch has
        return counted("subscribe to location", update_place(req, *found, wanted));
    });
    server.add_route("DELETE", one_place, [&](const Request& req) {
        Response resp;
        if (place_of_caller(req, resp).has_value()) {
            if (place_watches->remove(req.path_params.at("subscriptionId"))) {
                resp.status = 204;
                watches->follow_soon();
            } else {
                resp = not_there("subscription");
            }
        }
        return counted("unsubscribe from location", std::move(resp));
    });

    // Eees_CommonEASAnnouncement_Declare, TS 29.558 5.14.2.2.2. TS 32.257 names no charging for it.
    server.add_route("POST", kAnnounce, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::CommonEASInfo>(req, no);
        if (!body.has_value()) {
            return counted("announce", no);
        }
        const json info = *body;
        if (ees::peer_of(contexts->peers(),
                         info.at("requestorId").get<std::string>(),
                         req.token_sub) == nullptr) {
            return counted("announce", no_peer());
        }
        if (info.at("appGrpId") == "" || info.at("easId") == "" || info.at("easEndPt").empty()) {
            return counted("announce",
                           wrong("appGrpId, easId or easEndPt is empty", "MANDATORY_IE_INCORRECT"));
        }
        if (!group_servers) {
            return counted("announce", not_theirs("the ECS keeps the common servers here"));
        }
        switch (group_servers->take(info)) {
            case ees::GroupServers::Taken::Ours:
                return counted("announce", not_theirs("the group has a common server already"));
            case ees::GroupServers::Taken::Full:
                return counted("announce", too_many());
            case ees::GroupServers::Taken::Yes:
                break;
        }
        Response done;
        done.status = 204;
        return counted("announce", std::move(done));
    });

    // Eees_AppClientInformation, TS 29.558 5.5: a server hears which phones have an application for
    // it.
    const auto may_not_know_clients = [&](const Request& req, const std::string& eas_id) {
        return server_of(req.token_sub, eas_id).empty()
                   ? problem_response(403,
                                      "Forbidden",
                                      "the caller has no such server here",
                                      "REGISTRATION_REQUIRED") // 5.5.2.2.2
                   : not_theirs("the server's provider may not know phones' applications");
    };
    // `now`: the request itself asks for a report at once.
    const auto take_client_watch =
        [&](const Request& req,
            const json& wanted,
            std::int64_t reports,
            bool now,
            const std::function<std::optional<std::string>(const ees::PlaceWatch&)>& keep,
            const std::function<Response(const std::string&, const ees::PlaceWatch&)>& answer) {
            const auto eas_id = wanted.at("easId").get<std::string>();
            const auto asking = knows_clients(req.token_sub, eas_id);
            if (!asking.has_value()) {
                return may_not_know_clients(req, eas_id);
            }
            if (const auto error = ees::client_news_error(wanted)) {
                return wrong(*error, "OPTIONAL_IE_INCORRECT");
            }
            Response no;
            const auto watch = watch_for(req, wanted, reports, no);
            if (!watch.has_value()) {
                return no;
            }
            const auto event = event_for(ees::kClientInformation, asking->owner, asking->profile);
            if (const auto granted_ = charging.before(event);
                granted_ != ees::Charging::Answer::Granted) {
                return granted_ == ees::Charging::Answer::Refused ? not_covered() : not_charged();
            }
            const auto id = keep(*watch);
            auto resp = id.has_value() ? answer(*id, *watch) : too_many();
            charging.after(event, resp.status);
            if (id.has_value() && now) {
                std::vector<json> here;
                for (const auto& [client_id, stored] : clients->all()) {
                    if (auto client = ees::client_of(stored); !client.over(Clock::now())) {
                        here.push_back(std::move(client.content));
                    }
                }
                client_news.tell_all(*id, here);
            }
            return resp;
        };
    const auto at_once = [](const json& request) {
        return request.value("/eventReq/immRep"_json_pointer, false);
    };
    server.add_route("POST", kClientNews, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ACInfoSubscription>(req, no);
        if (!body.has_value()) {
            return counted("subscribe to clients", no);
        }
        const json wanted = *body;
        return counted("subscribe to clients",
                       take_client_watch(
                           req,
                           wanted,
                           0,
                           at_once(wanted),
                           [&](const ees::PlaceWatch& watch) {
                               return client_watches->add(ees::to_json(watch));
                           },
                           [&](const std::string& id, const ees::PlaceWatch& watch) {
                               auto out = shown_place(watch);
                               if (wanted.contains("suppFeat")) {
                                   out["suppFeat"] = "0";
                               }
                               auto resp = Response::json(201, out.dump());
                               resp.headers.emplace("location", self_base + kClientNews + "/" + id);
                               return resp;
                           }));
    });
    const auto one_client_watch = std::string(kClientNews) + "/{subscriptionId}";
    const auto client_watch_of_caller = [&](const Request& req,
                                            Response& no) -> std::optional<ees::PlaceWatch> {
        const auto stored = client_watches->get(req.path_params.at("subscriptionId"));
        auto found =
            stored.has_value() ? std::optional(ees::place_watch_of(*stored)) : std::nullopt;
        if (!found.has_value() || found->over(Clock::now())) {
            no = not_there("subscription");
            found.reset();
        } else if (found->owner != req.token_sub) {
            no = not_theirs("the subscription is of another caller");
            found.reset();
        }
        return found;
    };
    const auto update_client_watch =
        [&](const Request& req, const ees::PlaceWatch& before, const json& wanted, bool now) {
            if (wanted.at("easId") != before.content.at("easId")) { // 5.5.2.4.2
                return wrong("easId cannot change", "MANDATORY_IE_INCORRECT");
            }
            const auto id = req.path_params.at("subscriptionId");
            bool there = true;
            auto resp = take_client_watch(
                req,
                wanted,
                before.reports,
                now,
                [&](const ees::PlaceWatch& watch) {
                    there = client_watches->replace(id, ees::to_json(watch));
                    return there ? std::optional(id) : std::nullopt;
                },
                [&](const std::string&, const ees::PlaceWatch& watch) {
                    return Response::json(200, shown_place(watch).dump());
                });
            return there ? resp : not_there("subscription");
        };
    server.add_route("GET", one_client_watch, [&](const Request& req) {
        Response no;
        const auto found = client_watch_of_caller(req, no);
        return counted("read client subscription",
                       found.has_value() ? Response::json(200, shown_place(*found).dump()) : no);
    });
    server.add_route("PUT", one_client_watch, [&](const Request& req) {
        Response no;
        const auto found = client_watch_of_caller(req, no);
        if (!found.has_value()) {
            return counted("subscribe to clients", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ACInfoSubscription>(req, no);
        if (!body.has_value()) {
            return counted("subscribe to clients", no);
        }
        json wanted = *body;
        if (!wanted.contains("notificationDestination")) { // table 8.4.5.2.2-1: "maybe present"
            wanted["notificationDestination"] = found->content.at("notificationDestination");
        }
        return counted("subscribe to clients",
                       update_client_watch(req, *found, wanted, at_once(wanted)));
    });
    server.add_route("PATCH", one_client_watch, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("subscribe to clients", std::move(*resp));
        }
        Response no;
        const auto found = client_watch_of_caller(req, no);
        if (!found.has_value()) {
            return counted("subscribe to clients", no);
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::ACInfoSubscriptionPatch>(req, no);
        if (!body.has_value()) {
            return counted("subscribe to clients", no);
        }
        const json patch = *body; // only what ACInfoSubscriptionPatch has
        auto wanted = shown_place(*found);
        wanted.merge_patch(patch);
        return counted("subscribe to clients",
                       update_client_watch(req, *found, wanted, at_once(patch)));
    });
    server.add_route("DELETE", one_client_watch, [&](const Request& req) {
        Response resp;
        if (client_watch_of_caller(req, resp).has_value()) {
            if (client_watches->remove(req.path_params.at("subscriptionId"))) {
                resp.status = 204;
            } else {
                resp = not_there("subscription");
            }
        }
        return counted("unsubscribe from clients", std::move(resp));
    });

    // Eees_EASDiscovery_Subscribe, _UpdateSubscription and _Unsubscribe, TS 24.558 5.3.2.3, 5.3.2.5
    // and 5.3.2.6. Nothing is charged: TS 32.257 5.2.4.2.3 is about the request alone.
    const auto shown = [](const ees::Watch& watch) {
        auto out = watch.content;
        out["expTime"] = sbi_core::format_rfc3339(*watch.expires);
        return out;
    };
    const auto check_watch = [&](const Request& req,
                                 const json& wanted) -> tl::expected<ees::Watch, Response> {
        if (registration_required &&
            !is_registered(req.token_sub, wanted.at("eecId").get<std::string>())) {
            return tl::make_unexpected(problem_response(
                403, "Forbidden", "the client has to register first", "REGISTRATION_REQUIRED"));
        }
        if (const auto error = ees::watch_error(wanted)) {
            return tl::make_unexpected(wrong(*error, "OPTIONAL_IE_INCORRECT"));
        }
        const auto latest = Clock::now() + watch_longest;
        ees::Watch watch{.owner = req.token_sub, .expires = latest, .content = wanted};
        if (wanted.contains("expTime")) {
            const auto asked = sbi_core::parse_rfc3339(wanted.at("expTime").get<std::string>());
            if (!asked.has_value() || *asked <= Clock::now()) {
                return tl::make_unexpected(
                    wrong("expTime is not a time to come", "OPTIONAL_IE_INCORRECT"));
            }
            watch.expires = std::min(*asked, latest);
        }
        // Of features that are not negotiated, and the time that is kept beside it.
        for (const char* name :
             {"expTime", "suppFeat", "requestTestNotification", "websockNotifConfig"}) {
            watch.content.erase(name);
        }
        watches->begin(watch);
        return watch;
    };
    const auto watch_of_caller = [&](const Request& req,
                                     Response& no) -> std::optional<ees::Watch> {
        const auto stored = subscriptions->get(req.path_params.at("subscriptionId"));
        auto found = stored.has_value() ? std::optional(ees::watch_of(*stored)) : std::nullopt;
        if (!found.has_value() || found->over(Clock::now())) {
            no = not_there("subscription");
            found.reset();
        } else if (found->owner != req.token_sub) {
            no = not_theirs("the subscription is of another caller");
            found.reset();
        }
        return found;
    };
    server.add_route("POST", kWatches, [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::EasDiscoverySubscription>(req, no);
        if (!body.has_value()) {
            return counted("subscribe", no);
        }
        const auto watch = check_watch(req, json(*body));
        if (!watch.has_value()) {
            return counted("subscribe", watch.error());
        }
        const auto id = subscriptions->add(ees::to_json(*watch));
        if (!id.has_value()) {
            return counted("subscribe",
                           problem_response(500,
                                            "Internal Server Error",
                                            "too many subscriptions",
                                            "INSUFFICIENT_RESOURCES"));
        }
        watches->follow_soon();
        watches->changed(); // a server that came meanwhile
        auto resp = Response::json(201, shown(*watch).dump());
        resp.headers.emplace("location", self_base + kWatches + "/" + *id);
        return counted("subscribe", std::move(resp));
    });
    const auto one_watch = std::string(kWatches) + "/{subscriptionId}";
    const auto update_watch = [&](const Request& req,
                                  const ees::Watch& before,
                                  const json& wanted) {
        for (const char* name : {"eecId", "ueId"}) { // 5.3.2.5.2 b)
            if (wanted.value(name, "") != before.content.value(name, "")) {
                return wrong(std::string(name) + " cannot change", "MANDATORY_IE_INCORRECT");
            }
        }
        const auto watch = check_watch(req, wanted);
        if (!watch.has_value()) {
            return watch.error();
        }
        if (!subscriptions->replace(req.path_params.at("subscriptionId"), ees::to_json(*watch))) {
            return not_there("subscription");
        }
        watches->changed();
        return Response::json(200, shown(*watch).dump());
    };
    server.add_route("PUT", one_watch, [&](const Request& req) {
        Response no;
        const auto found = watch_of_caller(req, no);
        if (!found.has_value()) {
            return counted("update subscription", no);
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::EasDiscoverySubscription>(req, no);
        return counted("update subscription",
                       body.has_value() ? update_watch(req, *found, json(*body)) : no);
    });
    server.add_route("PATCH", one_watch, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("update subscription", std::move(*resp));
        }
        Response no;
        const auto found = watch_of_caller(req, no);
        if (!found.has_value()) {
            return counted("update subscription", no);
        }
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::EasDiscoverySubscriptionPatch>(req, no);
        if (!body.has_value()) {
            return counted("update subscription", no);
        }
        auto wanted = shown(*found);
        wanted.merge_patch(json(*body)); // only what EasDiscoverySubscriptionPatch has
        return counted("update subscription", update_watch(req, *found, wanted));
    });
    server.add_route("DELETE", one_watch, [&](const Request& req) {
        Response resp;
        if (watch_of_caller(req, resp).has_value()) {
            if (subscriptions->remove(req.path_params.at("subscriptionId"))) {
                watches->follow_soon();
                resp.status = 204;
            } else {
                resp = not_there("subscription");
            }
        }
        return counted("unsubscribe", std::move(resp));
    });
    // SS_ADCCF_DataCollection, TS 29.549 7.10.13: an ADAES hears how much this EES has to do.
    const auto load_representation = [](const json& kept) { return kept.at("content"); };
    const auto check_load = [&](const Request& req,
                                const json& wanted) -> tl::expected<json, Response> {
        if (const auto may = load_consumers.now(); !may->empty() && !may->contains(req.token_sub)) {
            return tl::make_unexpected(not_theirs("the caller may not hear the load"));
        }
        if (const auto error = ees::load_subscription_error(wanted)) {
            return tl::make_unexpected(wrong(*error, "MANDATORY_IE_INCORRECT"));
        }
        auto content = wanted;
        content.erase("imReport");
        const auto granted_time = std::min(
            std::chrono::seconds(content.value("duration", watch_longest.count())), watch_longest);
        if (granted_time.count() < 1) {
            return tl::make_unexpected(wrong("duration is too short", "OPTIONAL_IE_INCORRECT"));
        }
        content["duration"] = granted_time.count();
        if (content.contains("suppFeat")) {
            content["suppFeat"] = "0";
        }
        return json{{"owner", req.token_sub},
                    {"content", content},
                    {"expires",
                     std::chrono::duration_cast<std::chrono::milliseconds>(
                         (Clock::now() + granted_time).time_since_epoch())
                         .count()}};
    };
    const auto my_load = [&](const Request& req, Response& no) -> std::optional<json> {
        auto kept = load_listeners->get(req.path_params.at("subscriptionId"));
        if (!kept.has_value()) {
            no = not_there("subscription");
        } else if (kept->at("owner") != req.token_sub) {
            no = not_theirs("the subscription is of another caller");
            kept.reset();
        }
        return kept;
    };
    server.add_route("POST", kLoad, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::DataCollectionSub>(req, no);
        if (!body.has_value()) {
            return counted("subscribe load", no);
        }
        const auto kept = check_load(req, json(*body));
        if (!kept.has_value()) {
            return counted("subscribe load", kept.error());
        }
        const auto id = load_listeners->add(*kept);
        if (!id.has_value()) {
            return counted("subscribe load",
                           problem_response(500,
                                            "Internal Server Error",
                                            "too many subscriptions",
                                            "INSUFFICIENT_RESOURCES"));
        }
        auto resp = Response::json(201, load_representation(*kept).dump());
        resp.headers.emplace("location", self_base + kLoad + "/" + *id);
        return counted("subscribe load", std::move(resp));
    });
    const auto one_load = std::string(kLoad) + "/{subscriptionId}";
    const auto update_load = [&](const Request& req, const json& wanted) {
        const auto kept = check_load(req, wanted);
        if (!kept.has_value()) {
            return kept.error();
        }
        return load_listeners->replace(req.path_params.at("subscriptionId"), *kept)
                   ? Response::json(200, load_representation(*kept).dump())
                   : not_there("subscription");
    };
    server.add_route("GET", one_load, [&](const Request& req) {
        Response no;
        const auto kept = my_load(req, no);
        return counted("read load subscription",
                       kept.has_value() ? Response::json(200, load_representation(*kept).dump())
                                        : no);
    });
    server.add_route("PUT", one_load, [&](const Request& req) {
        Response no;
        if (!my_load(req, no).has_value()) {
            return counted("update load subscription", no);
        }
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::DataCollectionSub>(req, no);
        return counted("update load subscription",
                       body.has_value() ? update_load(req, json(*body)) : no);
    });
    server.add_route("PATCH", one_load, [&](const Request& req) {
        if (auto resp = wrong_patch_type(req)) {
            return counted("update load subscription", std::move(*resp));
        }
        Response no;
        const auto kept = my_load(req, no);
        if (!kept.has_value()) {
            return counted("update load subscription", no);
        }
        const auto patch =
            sbi_core::http2::parse_json_body<sbi_gen::DataCollectionSubPatch>(req, no);
        if (!patch.has_value()) {
            return counted("update load subscription", no);
        }
        auto wanted = kept->at("content");
        wanted.merge_patch(json(*patch));
        return counted("update load subscription", update_load(req, wanted));
    });
    server.add_route("DELETE", one_load, [&](const Request& req) {
        Response no;
        if (!my_load(req, no).has_value() ||
            !load_listeners->remove(req.path_params.at("subscriptionId"))) {
            return counted("unsubscribe load", no);
        }
        Response done;
        done.status = 204;
        return counted("unsubscribe load", std::move(done));
    });

    // Eecs_ACREvents_Notify, TS 23.558 8.8.3.11, steps 5 and 6. It is the operator's own wish and
    // no service to a provider: it is not charged.
    const auto overload_key = sbi_core::generate_uuid_v4();
    server.add_route(
        "POST",
        std::string(kOverloadCallback) + "/{key}",
        [&](const Request& req) {
            if (!overload->enabled || req.path_params.at("key") != overload_key) {
                return counted("overload", not_there("subscription"));
            }
            Response no;
            const auto body = sbi_core::http2::parse_json_body<sbi_gen::AcrEventsNotif>(req, no);
            if (!body.has_value()) {
                return counted("overload", no);
            }
            const auto movers = ees::choose_movers(clients->all(),
                                                   registrations->all(),
                                                   ecs_settings->profile,
                                                   json(*body).value("relocRatio", 0),
                                                   Clock::now());
            spdlog::info("ees: the data network is overloaded, {} applications move",
                         movers.size());
            for (const auto& mover : movers) {
                moves->later([&, mover] {
                    const auto stored = clients->get(mover.client_id);
                    const auto source = registrations->get(mover.server_id);
                    if (!stored.has_value() || !source.has_value()) {
                        return; // it has left by itself
                    }
                    const auto client = ees::client_of(*stored);
                    move_to_next(mover.client_id,
                                 client,
                                 *source,
                                 {{"ueId", client.content.at("ueId")}, {"acId", mover.ac_id}});
                });
            }
            Response taken;
            taken.status = 204;
            return counted("overload", std::move(taken));
        },
        sbi_core::http2::RouteAuth::None);

    // The reports of the NEF about the phones that are followed.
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
                if (!watches->reported(req.path_params.at("gpsi"), body)) {
                    return not_there("subscription");
                }
            } catch (const json::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
            Response taken;
            taken.status = 204;
            return taken;
        },
        sbi_core::http2::RouteAuth::None);

    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "AF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", 30},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry(
                  "eees-easregistration", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-easdiscovery", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "eees-eecregistration", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-easinfoprov", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "eees-eeccontextreloc", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-appctxtreloc", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-acrevents", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-acrmgntevent", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "eees-acrstatus-update", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-acr-param", "v1", "1.0.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-uelocation", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-ueidentifier", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "eees-session-with-qos", "v1", "1.2.1", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "eees-appclientinformation", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-cea", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("ss-adccf-dc", "v1", "1.0.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("eees-tie", "v1", "1.0.0", profile_ipv4, port)})},
    };
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const std::jthread sweep([&](const std::stop_token& stop) {
        watches->follow_soon();
        int round = 0;
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(10))) {
            if (registrations->expire()) {
                watches->changed();
            }
            watches->expire();
            moves->expire();
            // A server that is not here any more has nobody to tell.
            for (const auto& [id, stored] : server_events->all()) {
                if (server_of(stored.at("owner"), stored.at("content").at("easId")).empty()) {
                    server_events->remove(id);
                }
            }
            for (const auto& [id, stored] : kept_qos->all()) {
                if (server_of(stored.at("owner"), stored.at("content").at("easId")).empty()) {
                    qos->end(id);
                }
            }
            client_news.expire();
            for (const auto& [id, stored] : client_watches->all()) {
                if (server_of(stored.at("owner"), stored.at("content").at("easId")).empty()) {
                    client_watches->remove(id);
                }
            }
            // The core follows a server to its new address, and forgets one that is gone.
            for (const auto& [id, stored] : kept_influences->all()) {
                const auto own =
                    may_influence(stored.at("owner"), stored.at("content").at("requestorId"));
                const auto traffic =
                    own.has_value() ? ees::influence_traffic(own->profile)
                                    : tl::expected<json, std::string>(tl::unexpect, "no server");
                const auto refused =
                    traffic.has_value() ? influences->refresh(id, *traffic) : influences->end(id);
                if (refused.has_value() && refused->status == 503) {
                    break; // the core does not answer: again in the next round
                }
            }
            if (common_servers) {
                common_servers->clean(*registrations);
            }
            if (group_servers) {
                group_servers->refresh(*registrations);
            }
            if (++round % 6 == 0) { // what the NEF or a phone did not take is tried again
                watches->follow_soon();
                watches->changed();
            }
            for (const auto& [id, stored] : clients->all()) {
                if (ees::client_of(stored).over(Clock::now())) {
                    clients->remove(id);
                }
            }
        }
    });
    const ees::LoadReports load_reports(*load_listeners, ees_tls(), [&] {
        return ees::load_of(registrations->all(), clients->all(), Clock::now());
    });
    std::optional<ees::EcsLink> ecs_link;
    if (ecs_settings->enabled) {
        ecs_link.emplace(*ecs_settings, self_base, nrf_base, instance_id, ees_tls(), [&] {
            std::set<std::string> ids;
            for (const auto& registration : registrations->all()) {
                const auto& server = registration.profile;
                if (server.value("statusVal", server.value("status", "")) != "DISABLED") {
                    ids.insert(server.at("easId").get<std::string>());
                }
            }
            return json(ids);
        });
    }
    std::optional<ees::OverloadWatch> overload_watch;
    if (overload->enabled) {
        overload_watch.emplace(
            ees::OverloadWatch::Settings{
                .ecs_base = ecs_settings->base_url,
                .nrf_base = nrf_base,
                .instance_id = instance_id,
                .ees_id = ecs_settings->profile.at("eesId").get<std::string>(),
                .dnn = overload->dnn,
                .callback = self_base + kOverloadCallback + "/" + overload_key,
                .lifetime = ecs_settings->lifetime},
            ees_tls());
    }
    if (capif_exposer) {
        capif_exposer->start(server);
    }
    // ADR-1087: who may do what, from the next request on. All lists or none.
    const auto live_lists = nf_config::on_change(
        {"providers",
         "location_providers",
         "client_info_providers",
         "influence_providers",
         "load_consumers"},
        [&](const json& settings) {
            auto providers_now =
                settings.at("providers").get<std::map<std::string, std::set<std::string>>>();
            auto location_providers_now =
                settings.at("location_providers").get<std::set<std::string>>();
            auto client_info_providers_now =
                settings.at("client_info_providers").get<std::set<std::string>>();
            auto influence_providers_now =
                settings.at("influence_providers").get<std::set<std::string>>();
            auto load_consumers_now = settings.at("load_consumers").get<std::set<std::string>>();
            providers.set(std::move(providers_now));
            location_providers.set(std::move(location_providers_now));
            client_info_providers.set(std::move(client_info_providers_now));
            influence_providers.set(std::move(influence_providers_now));
            load_consumers.set(std::move(load_consumers_now));
            spdlog::info("ees: the lists of who may do what are new");
        });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("ees: listening on https://{}:{}, charging {}",
                 bind_address,
                 port,
                 !charging_settings->enabled    ? "off"
                 : charging_settings->ask_first ? "before the service (IEC)"
                                                : "after the service (PEC)");
    sbi_core::run_multi_threaded(ioc);
    client_news.stop();
    if (group_servers) {
        group_servers->stop();
    }
    qos->stop();
    moves->stop();
    watches->stop();
    return 0;
}
