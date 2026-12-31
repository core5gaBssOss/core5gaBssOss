// nfs/ees: the Edge Enabler Server. Edge application servers (EAS) register here, phones (their
// Edge Enabler Client) ask which of them they can use, and both are charged on N49 (ADR-0927).
//
// Stage 2: TS 23.558 V19.10.0 8.4.2, 8.4.3 and 8.5. Stage 3: TS 29.558 V19.8.0 5.2 and 8.1
// (TS29558_Eees_EASRegistration.yaml), TS 24.558 V19.5.0 5.2 (TS24558_Eees_EECRegistration.yaml)
// and 5.3.2.2 (TS24558_Eees_EASDiscovery.yaml, request-discovery only) and TS 32.257 V19.0.0 5.2.4
// (TS32291_Nchf_ConvergedCharging.yaml); specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit
// bca84b6. It registers with the NRF as an AF: TS29510_Nnrf_NFManagement.yaml has no NFType for an
// EES.
//
// DISCLOSED, not hidden: of the 19 APIs of an EES (TS 23.558 table 6.7.2-2) it has three. No
// subscription to EAS changes, no move of an application from one server to another; the context of
// a phone's client is not fetched from the EES it was at, and the phone is not followed. It
// registers itself at an Edge Configuration Server (nfs/ecs) when `ecs` is on. The phone's place is
// only known when the request has it, and geographical service areas and schedules of a server are
// stored but not looked at; its KPIs only when a client registers. No optional feature is
// negotiated.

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
#include "TS29558_Eecs_EESRegistration_grp.hpp"
#include "capif_aef/exposer.hpp"
#include "charging.hpp"
#include "clients.hpp"
#include "discovery.hpp"
#include "ecs_link.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "registrations.hpp"
#include "ue_tracking/resources.hpp"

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
Response not_there() {
    return problem_response(404, "Not Found", "no such registration", std::nullopt);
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
    // Which API callers may register servers of a provider. Empty: not checked.
    const auto providers =
        nf_config::require<std::map<std::string, std::set<std::string>>>(config, "providers");
    auto charging_settings = ees::parse_charging(nf_config::require<json>(config, "edge_charging"));
    if (!charging_settings.has_value() || longest.count() < 0 || most < 1 || most_found < 1) {
        spdlog::critical("ees: the settings cannot be used: {}",
                         charging_settings.has_value()
                             ? "registration_max_lifetime_seconds, max_registrations or "
                               "max_discovered"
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
    try {
        registrations = std::make_unique<ees::Registrations>(*state.map("registrations"), most);
        clients = std::make_unique<ue_tracking::Resources>(*state.map("clients"), most);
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
        if (providers.empty()) {
            return true;
        }
        const auto provider = providers.find(profile.value("provId", ""));
        return provider != providers.end() && provider->second.contains(req.token_sub);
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
        return registrations->replace(registration)
                   ? Response::json(200, representation(registration).dump())
                   : not_there();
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
        } else if (found->owner != req.token_sub) {
            no = not_theirs("the registration is of another caller");
            found.reset();
        }
        return found;
    };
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
        const auto served = take(client, wanted, no);
        if (!served.has_value()) {
            return no;
        }
        return clients->replace(req.path_params.at("registrationId"), ees::to_json(client))
                   ? Response::json(200, representation(client, *served).dump())
                   : not_there();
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
                           .content = {}};
        const auto served = take(client, json(*body), no);
        if (!served.has_value()) {
            return counted("register client", no);
        }
        const auto id = clients->add(ees::to_json(client));
        if (!id.has_value()) {
            return counted("register client",
                           problem_response(500,
                                            "Internal Server Error",
                                            "too many registrations",
                                            "INSUFFICIENT_RESOURCES"));
        }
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
            return client.owner == owner && !client.over(Clock::now()) &&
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
        // Each server that is found is a discovery its provider pays for. One whose provider's
        // account doesn't cover it is left out.
        json found = json::array();
        bool unanswered = false;
        for (const auto& registration : registrations->all()) {
            if (found.size() >= most_found) {
                break;
            }
            if (!ees::fits(registration.profile, request)) {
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
                  "eees-eecregistration", "v1", "1.2.0", profile_ipv4, port)})},
    };
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const std::jthread sweep([&](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(10))) {
            registrations->expire();
            for (const auto& [id, stored] : clients->all()) {
                if (ees::client_of(stored).over(Clock::now())) {
                    clients->remove(id);
                }
            }
        }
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
    if (capif_exposer) {
        capif_exposer->start(server);
    }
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
    return 0;
}
