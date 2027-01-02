// nfs/seal: the SEAL server (ADR-1088), services that applications of vertical industries (VAL)
// share: the group, configuration and location management servers so far.
//
// Stage 2: TS 23.434 V19.8.0 clauses 9 to 11. Stage 3: TS 29.549 V19.9.0 7.1, 7.2.1, 7.3.1, 7.3.2
// and 7.5.1 (TS29549_SS_GroupManagement.yaml, TS29549_SS_UserProfileRetrieval.yaml,
// TS29549_SS_VALServiceData.yaml, TS29549_SS_Events.yaml,
// TS29549_SS_VALServiceAreaConfiguration.yaml, TS29549_SS_LocationReporting.yaml,
// TS29549_SS_LocationAreaInfoRetrieval.yaml, TS29549_SS_LocationHistoryInfoEvent.yaml);
// specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6. It registers with the NRF as an AF:
// TS29510_Nnrf_NFManagement.yaml has no NFType for a SEAL server.
//
// DISCLOSED, not hidden: no SEAL client on phones (GM-UU, CM-UU). No interface writes profiles;
// they are the setting `val_services`. No groups by place. Places are those that the NEF says, by
// cell. SS_ConfirmLocation (7.1.5) is not there: LocConfirmSubsc has no attribute for where its
// notifications go, and the request comes from a SEAL client.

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

#include "TS29522_AnalyticsExposure.hpp"
#include "TS29548_SDD_PolicyConfiguration_grp.hpp" // the group with TS29549_SS_Events
#include "TS29549_SS_GroupManagement.hpp"
#include "TS29549_SS_UserProfileRetrieval.hpp"
#include "answers.hpp"
#include "capif_aef/exposer.hpp"
#include "events.hpp"
#include "exposure_charging/exposure_charging.hpp"
#include "groups.hpp"
#include "identity_routes.hpp"
#include "keys.hpp"
#include "mns_core/live.hpp"
#include "nef_lan.hpp"
#include "network_resources.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "own_users.hpp"
#include "place_history.hpp"
#include "place_reports.hpp"
#include "place_routes.hpp"
#include "place_service.hpp"
#include "resource_routes.hpp"
#include "service_areas.hpp"
#include "val_services.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;
using seal::is_merge_patch;
using seal::no_content;
using seal::query;
using seal::query_all;
using seal::refuse;
using seal::wrong_patch_type;
using seal::wrong_query;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/seal/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/seal/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kGroups = "/ss-gm/v1/group-documents";
constexpr const char* kEvents = "/ss-events/v1/subscriptions";
constexpr const char* kCallback = "/seal-callback/v1/monitoring";
constexpr const char* kResourceCallback = "/seal-callback/v1/resources";
constexpr const char* kProfiles = "/ss-upr/v1/val-services";
constexpr const char* kServiceData = "/ss-vsd/v1/val-servdata";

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
    const auto most_subscriptions = nf_config::require<std::size_t>(config, "max_subscriptions");
    const auto longest_subscription =
        nf_config::require<int>(config, "subscription_max_lifetime_seconds");
    auto services = seal::parse_val_services(nf_config::require<json>(config, "val_services"));
    if (!services.has_value() || most_groups < 1 || most_subscriptions < 1 ||
        longest_subscription < 1) {
        spdlog::critical("seal: the settings cannot be used: {}",
                         services.has_value() ? "the limits of groups and subscriptions"
                                              : "val_services: " + services.error());
        return 1;
    }
    mns::Live operators(*services);               // as the setting says
    mns::Live val_services(*std::move(services)); // and with the users that applications bring
    const auto cells = ue_tracking::parse_cells(nf_config::require<json>(config, "cells"));
    const auto qualities = seal::parse_qualities(nf_config::require<json>(config, "qualities"));
    if (!qualities.has_value()) {
        spdlog::critical("seal: the setting qualities cannot be used: {}", qualities.error());
        return 1;
    }
    const auto costs = seal::parse_costs(nf_config::require<json>(config, "background_costs"));
    if (!costs.has_value()) {
        spdlog::critical("seal: the setting background_costs cannot be used: {}", costs.error());
        return 1;
    }
    if (!cells.has_value()) {
        spdlog::critical("seal: the setting cells cannot be used: {}", cells.error());
        return 1;
    }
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
    // TS 32.254 5.4: who calls an API pays for it, and for what it is told.
    std::unique_ptr<exposure_charging::ExposureCharging> charging;
    if (const auto wanted = exposure_charging::parse_exposure_charging(
            nf_config::require<json>(config, "exposure_charging"));
        !wanted.has_value()) {
        nf_config::fatal("seal: exposure_charging: " + wanted.error());
    } else if (wanted->enabled) {
        charging = std::make_unique<exposure_charging::ExposureCharging>(
            *wanted, "seal", instance_id, nrf_base, seal_tls(), "/ss-");
    }
    std::unique_ptr<seal::NefLan> lan; // 5G LAN groups, when there is a NEF
    if (const auto nef_base =
            nf_config::require<std::string>(config, "nef_base_url", "SEAL_NEF_BASE_URL");
        !nef_base.empty()) {
        lan = std::make_unique<seal::NefLan>(
            seal::NefClient::Settings{.nef_base = nef_base,
                                      .af_id = nf_config::require<std::string>(config, "nef_af_id"),
                                      .nrf_base = nrf_base,
                                      .instance_id = instance_id},
            seal_tls());
    }
    std::optional<seal::Groups> groups;
    std::optional<seal::OwnUsers> own_users;
    std::optional<seal::Keys> keys; // when there is a key to encrypt them with
    try {
        own_users.emplace(*state.map("own-users"),
                          seal::OwnUsers::Limits{.most = most_subscriptions,
                                                 .most_users = nf_config::require<std::size_t>(
                                                     config, "max_users_of_configuration")});
        val_services.set(own_users->with(*operators.now()));
        const auto kek_file =
            nf_config::optional<std::string>(config, "keys_kek_file", "SEAL_KEYS_KEK_FILE")
                .value_or(CERTS_DIR "/seal/keys.kek");
        if (const auto kek = seal::read_kek(kek_file)) {
            keys.emplace(
                *state.map("keys"),
                seal::Keys::Settings{
                    .server_id = self_base,
                    .most = nf_config::require<std::size_t>(config, "max_keys"),
                    .largest = nf_config::require<std::size_t>(config, "max_key_characters")},
                *kek);
        } else {
            spdlog::warn("seal: {} has no 64 hexadecimal digits: key management (ss-kpp, ss-kir) "
                         "is off",
                         kek_file);
        }
        groups.emplace(*state.map("groups"),
                       most_groups,
                       lan.get(),
                       nf_config::require<std::string>(config, "external_group_domain"));
    } catch (const std::exception& e) {
        spdlog::critical("seal: its state cannot be read: {}", e.what());
        return 1;
    }

    // Sends the notifications of one API, on one thread.
    const auto notifier = [&](const char* api) -> seal::Mailbox::Deliver {
        auto client = std::make_shared<sbi_core::http2::Client>(seal_tls());
        client->set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
        return [client, api, &charging](
                   const std::string& owner, const std::string& uri, const json& news) {
            const auto send = [&] {
                sbi_core::http2::ClientRequest req;
                req.method = "POST";
                req.url = uri;
                req.headers.emplace("content-type", "application/json");
                req.body = news.dump();
                const auto resp = client->send(req);
                const int status = resp.has_value() ? static_cast<int>(resp->status) : 0;
                if (status / 100 != 2) {
                    spdlog::warn("seal: a notification was not taken: {}",
                                 status != 0 ? "HTTP " + std::to_string(status) : resp.error());
                }
                return status;
            };
            if (!charging) {
                return send() / 100 == 2;
            }
            int status = 0;
            exposure_charging::ApiEvent event;
            event.af_id = owner;
            event.api = api;
            event.direction = "NOTIFICATION";
            event.operation = "POST";
            event.resource = "event notification";
            if (!charging->on_notification(event, [&] { return status = send(); })) {
                spdlog::warn("seal: a notification for {} waits: the CHF did not grant it", owner);
            }
            return status / 100 == 2;
        };
    };
    const seal::Mailbox::Settings mailbox{.most = most_subscriptions,
                                          .longest = std::chrono::seconds(longest_subscription)};
    // ADR-1090: places, when there is a NEF that says them.
    seal::PlaceBook book;
    const bool has_places = lan != nullptr;
    std::optional<seal::ServiceAreas> areas;
    std::optional<seal::PlaceReports> reports;
    std::optional<seal::PlaceHistory> history;
    std::optional<seal::Events> events;
    std::optional<seal::PlaceService> follower;
    std::optional<seal::NetworkResources> resources; // when there is a NEF
    try {
        areas.emplace(*state.map("areas"),
                      nf_config::require<std::size_t>(config, "max_service_areas"),
                      *state.map("area-events"),
                      mailbox,
                      notifier("ss-vsac"));
        reports.emplace(
            *state.map("place-reports"), mailbox, book, *areas, *cells, notifier("ss-lr"));
        history.emplace(
            *state.map("place-history"),
            seal::PlaceHistory::Settings{
                .most = most_subscriptions,
                .longest = std::chrono::seconds(longest_subscription),
                .most_places = nf_config::require<std::size_t>(config, "history_max_places"),
                .kept =
                    std::chrono::hours(24) * nf_config::require<int>(config, "history_keep_days")},
            book,
            *cells);
        events.emplace(*state.map("events"),
                       mailbox,
                       *groups,
                       has_places ? std::optional(seal::Events::Places{
                                        .book = book, .areas = *areas, .cells = *cells})
                                  : std::nullopt,
                       notifier("ss-events"));
        if (has_places) {
            follower.emplace(
                seal::PlaceService::Settings{.nef_base = nf_config::require<std::string>(
                                                 config, "nef_base_url", "SEAL_NEF_BASE_URL"),
                                             .nrf_base = nrf_base,
                                             .instance_id = instance_id,
                                             .callback_base = self_base + kCallback},
                seal_tls(),
                *state.map("followed"),
                *cells,
                book,
                [&val_services] { return val_services.now(); },
                *events,
                *reports,
                *history);
            resources.emplace(
                seal::NetworkResources::Settings{
                    .nef = {.nef_base = nf_config::require<std::string>(
                                config, "nef_base_url", "SEAL_NEF_BASE_URL"),
                            .af_id = nf_config::require<std::string>(config, "nef_af_id"),
                            .nrf_base = nrf_base,
                            .instance_id = instance_id},
                    .callback_base = self_base + kResourceCallback,
                    .most = most_subscriptions,
                    .longest = mailbox.longest,
                    .qualities = *qualities,
                    .costs = *costs,
                    .measure_every = std::chrono::seconds(
                        nf_config::require<int>(config, "measure_every_seconds"))},
                seal::NetworkResources::Kept{.quality = *state.map("quality"),
                                             .background = *state.map("background"),
                                             .monitoring = *state.map("monitoring")},
                [&val_services] { return val_services.now(); },
                *groups,
                notifier("ss-nrm"),
                seal_tls());
        }
    } catch (const std::exception& e) {
        spdlog::critical("seal: its state cannot be read: {}", e.what());
        return 1;
    }
    groups->tell(
        [&events, &resources](const auto& services, const json& before, const json& after) {
            events->group(services, before, after);
            if (resources.has_value()) {
                resources->look_soon();
            }
        });

    boost::asio::io_context ioc;
    auto server_tls = seal_tls();
    std::unique_ptr<capif::Exposer> capif_exposer; // ADR-0994
    try {
        capif_exposer = capif::make_exposer(config,
                                            CERTS_DIR,
                                            "seal",
                                            {"/ss-gm/",
                                             "/ss-upr/",
                                             "/ss-vsd/",
                                             "/ss-events/",
                                             "/ss-vsac/",
                                             "/ss-lr/",
                                             "/ss-lair/",
                                             "/ss-lhie/",
                                             "/ss-nra/",
                                             "/ss-nrm/",
                                             "/ss-ipp/",
                                             "/ss-kpp/",
                                             "/ss-kir/"},
                                            server_tls);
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
    const auto route = [&](const char* method,
                           const std::string& path,
                           const std::string& operation,
                           auto handler) {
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
        if (!is_merge_patch(req)) {
            return wrong_patch_type();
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
        return no_content();
    });

    // --- SS_Events, TS 29.549 5.6.1 and 7.5.1 ---
    const auto look = [&follower] { // other phones may be asked for
        if (follower.has_value()) {
            follower->look_soon();
        }
    };
    route("POST", kEvents, "subscribe", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::SEALEventSubscription>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = events->subscribe(*val_services.now(), req.token_sub, json(*body));
        if (!made.has_value()) {
            return refuse(made.error());
        }
        look();
        auto resp = Response::json(201, made->content.dump());
        resp.headers.emplace("location", self_base + kEvents + "/" + made->id);
        return resp;
    });
    const auto one_subscription = std::string(kEvents) + "/{id}";
    const auto subscription = [&look](const tl::expected<json, seal::Refusal>& content) {
        look();
        return content.has_value() ? Response::json(200, content->dump()) : refuse(content.error());
    };
    route("PUT", one_subscription, "update_subscription", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::SEALEventSubscription>(req, no);
        return body.has_value()
                   ? subscription(events->replace(
                         *val_services.now(), req.token_sub, req.path_params.at("id"), json(*body)))
                   : no;
    });
    route("PATCH", one_subscription, "update_subscription", [&](const Request& req) {
        if (!is_merge_patch(req)) {
            return wrong_patch_type();
        }
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::SEALEventSubscriptionPatch>(req, no);
        return body.has_value()
                   ? subscription(events->change(
                         *val_services.now(), req.token_sub, req.path_params.at("id"), json(*body)))
                   : no;
    });
    route("DELETE", one_subscription, "unsubscribe", [&](const Request& req) {
        const auto ended = events->end(req.token_sub, req.path_params.at("id"));
        if (!ended.has_value()) {
            return refuse(ended.error());
        }
        look();
        return no_content();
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

    // --- The location management APIs, TS 29.549 5.2 and 7.1 ---
    seal::add_place_routes(route,
                           {.self_base = self_base,
                            .services = [&val_services] { return val_services.now(); },
                            .caller =
                                [&](const std::string& id) {
                                    return seal::ServiceAreas::Caller{
                                        .id = id,
                                        .is_application =
                                            !seal::services_of(*val_services.now(), id).empty(),
                                        .is_seal = seal_servers.now()->contains(id)};
                                },
                            .areas = *areas,
                            .reports = *reports,
                            .history = *history,
                            .follower = follower.has_value() ? &*follower : nullptr});
    if (resources.has_value()) {
        seal::add_resource_routes(route, self_base, *resources);
        // UserPlaneNotificationData of the NEF. SS_NetworkResourceAdaptation has no event for it:
        // its NrmEvent is the delivery mode only. No token on these two: TS 33.501 13.4.1.0.
        server.add_route(
            "POST",
            std::string(kResourceCallback) + seal::NetworkResources::kQosNews,
            [](const Request& req) {
                spdlog::info("seal: the NEF tells of a connection with quality: {}", req.body);
                return no_content();
            },
            sbi_core::http2::RouteAuth::None);
        server.add_route(
            "POST",
            std::string(kResourceCallback) + seal::NetworkResources::kMeasureNews + "/{gpsi}",
            [&resources](const Request& req) {
                Response no;
                const auto body =
                    sbi_core::http2::parse_json_body<sbi_gen::AnalyticsEventNotification>(req, no);
                if (!body.has_value()) {
                    return no;
                }
                resources->measured(req.path_params.at("gpsi"), json(*body));
                return no_content();
            },
            sbi_core::http2::RouteAuth::None);
    }
    // MonitoringNotification of the NEF, TS 29.122. No token (TS 33.501 13.4.1.0).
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
                return follower.has_value() && follower->notified(req.path_params.at("gpsi"), body)
                           ? no_content()
                           : problem_response(
                                 404, "Not Found", "nobody follows this phone", std::nullopt);
            } catch (const json::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
        },
        sbi_core::http2::RouteAuth::None);

    auto services_offered = json::array();
    for (const auto& [name, version] : {std::pair{"ss-gm", "1.3.0"},
                                        {"ss-events", "1.3.0"},
                                        {"ss-upr", "1.3.0"},
                                        {"ss-vsd", "1.0.0"},
                                        {"ss-vsac", "1.1.1"},
                                        {"ss-lr", "1.3.0"},
                                        {"ss-lair", "1.2.0"},
                                        {"ss-lhie", "1.0.0"},
                                        {"ss-nra", "1.3.0"},
                                        {"ss-nrm", "1.2.0"},
                                        {"ss-ipp", "1.0.0"},
                                        {"ss-kpp", "1.0.0"},
                                        {"ss-kir", "1.3.0"}}) {
        if ((!has_places &&
             (std::string(name).starts_with("ss-l") || std::string(name).starts_with("ss-n"))) ||
            (!keys.has_value() && std::string(name).starts_with("ss-k"))) {
            continue;
        }
        services_offered.push_back(
            sbi_core::nrf::service_entry(name, "v1", version, profile_ipv4, port));
    }
    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "AF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices", std::move(services_offered)}};
    if (charging) {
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
    std::mutex renewing;
    const auto renew = [&] {
        const std::lock_guard lock(renewing);
        const auto before = val_services.now();
        val_services.set(own_users->with(*operators.now()));
        events->profiles(*before, *val_services.now());
        look();
        if (resources.has_value()) {
            resources->look_soon();
        }
    };
    seal::add_identity_routes(route,
                              self_base,
                              {.services = [&val_services] { return val_services.now(); },
                               .operators = [&operators] { return operators.now(); },
                               .users = *own_users,
                               .changed = renew,
                               .keys = keys.has_value() ? &*keys : nullptr});
    const auto live_services =
        nf_config::on_change({"val_services", "seal_servers"}, [&](const json& settings) {
            auto wanted = seal::parse_val_services(settings.at("val_services"));
            if (!wanted.has_value()) {
                throw std::runtime_error("val_services: " + wanted.error());
            }
            auto servers = settings.at("seal_servers").get<std::set<std::string>>();
            operators.set(*std::move(wanted));
            seal_servers.set(std::move(servers));
            renew();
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
