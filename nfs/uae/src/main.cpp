// nfs/uae: the UAE Server, the application enabler for drones (UAS). A drone operator's system
// (USS) hears from it where its drones are, whether they are connected, and which others are near
// (ADR-0972), and configures the drones through it (ADR-0996).
//
// Stage 2: TS 23.255 V19.5.0 7.4 to 7.11. Stage 3: all eight APIs of TS 29.257 V19.5.0
// (TS29257_UAE_*.yaml: C2OperationModeManagement v1.2.0, RealtimeUAVStatus v1.2.0,
// ChangeUSSManagement v1.1.0, DAASupport v1.1.0, UAVDynamicInfo v1.1.0, FlightPathMonitoring
// v1.0.0, FlightRouteSupport v1.0.0, NTZManagement v1.0.0); specs/5G_APIs-REL-19, forge.3gpp.org
// REL-19, commit bca84b6. It registers with the NRF as an AF: TS29510_Nnrf_NFManagement.yaml has no
// NFType for a UAE server.
//
// DISCLOSED, not hidden: the SEAL servers of TS 23.434 that TS 23.255
// takes the places of the drones from do not exist in this project; the monitoring events of the
// NEF (TS 29.122) are used in their place. They name the cell of a drone, so its coordinates are
// those the operator gives for the cell. The link to the drones themselves (U1-AE, TS 24.257
// V19.4.0; XML, no OpenAPI YAML) leaves much open; what is chosen here is in ADR-0973 and ADR-0996.
// No other UAE servers.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/charging_facts.hpp"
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
#include <cmath>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <type_traits>
#include <utility>
#include <vector>

#include "TS29257_UAE_FlightRouteSupport.hpp"
#include "TS29257_UAE_RealtimeUAVStatus.hpp"
#include "TS29257_UAE_UAVDynamicInfo.hpp"
#include "app_keys/key_source.hpp"
#include "app_keys/phone_listener.hpp"
#include "app_keys/phone_sender.hpp"
#include "capif_aef/exposer.hpp"
#include "drones.hpp"
#include "exposure_charging/exposure_charging.hpp"
#include "management.hpp"
#include "management_routes.hpp"
#include "nearby.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "routes.hpp"
#include "uae_info.hpp"
#include "ue_tracking/positions.hpp"
#include "ue_tracking/resources.hpp"
#include "ue_tracking/tracker.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/uae/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/uae/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kStatus = "/uae-uav-status/v1/subscriptions";
constexpr const char* kDynamicInfo = "/uae-udi/v1/subscriptions";
constexpr const char* kFlightRoute = "/uae-frs/v1/fr-request";
constexpr const char* kAkma = "3GPP-AKMA"; // TS 24.109 5.3, as in nfs/ddnmf
constexpr const char* kCallback = "/uae-callback/v1/monitoring";

sbi_core::http2::TlsConfig uae_tls() {
    return {.cert_path = CERTS_DIR "/uae/cert.pem",
            .key_path = CERTS_DIR "/uae/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(uae_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "uae",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("uae: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("uae: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response wrong(const std::string& where, const std::string& detail) {
    return problem_response(400,
                            "Bad Request",
                            detail,
                            "MANDATORY_IE_INCORRECT",
                            {sbi_core::invalid_body_ie(json::json_pointer(where), detail)});
}
Response not_there() {
    return problem_response(404, "Not Found", "no such subscription", std::nullopt);
}
Response no_content() {
    Response out;
    out.status = 204;
    return out;
}

// What the APIs share, and the notifications.
class Service {
public:
    // Throws when `uavs` cannot be read.
    Service(ue_tracking::Resources& status,
            ue_tracking::Resources& dynamic_info,
            ue_tracking::Cells cells,
            const std::string& nef_base,
            const std::string& nrf_base,
            const std::string& instance_id,
            const std::string& callback_base,
            nf_config::StateMap& uavs,
            nf_config::StateMap& flights,
            double arrival_range,
            std::size_t most_flights,
            std::chrono::milliseconds answer)
        : status_(status), dynamic_info_(dynamic_info), cells_(std::move(cells)),
          kept_flights_(flights), arrival_range_(arrival_range), most_flights_(most_flights),
          tracker_(nef_client_,
                   nef_base,
                   nrf_base,
                   instance_id,
                   callback_base,
                   uavs,
                   [this](const std::string& gpsi) { changed(gpsi); }) {
        asking_.set_timeouts(answer, answer);
        for (const auto& [gpsi, flight] : flights.load()) {
            flights_[gpsi] = json::parse(flight);
        }
    }

    // ADR-1004, before the server runs: whom to tell what a price can depend on.
    void tell_facts(sbi_core::ChargingFacts* facts) { facts_ = facts; }
    void manage(uae::Management& management) {
        management_ = &management;
    } // before the server runs
    std::map<std::string, ue_tracking::UeState> places() const { return tracker_.all(); }

    bool reported(const std::string& gpsi, const json& notification) {
        return tracker_.notified(gpsi, notification);
    }

    // The UAVs that someone wants to hear of.
    std::set<std::string> wanted() const {
        std::set<std::string> out;
        for (const auto& [id, kept] : status_.all()) {
            for (const auto& gpsi : kept.at("gpsis")) {
                out.insert(gpsi.get<std::string>());
            }
        }
        for (const auto& [id, kept] : dynamic_info_.all()) {
            out.insert(kept.at("gpsi").get<std::string>());
        }
        if (management_ != nullptr) {
            out.merge(management_->wanted());
        }
        const auto now = unix_seconds();
        const std::lock_guard lock(mutex_);
        for (const auto& [gpsi, flight] : flights_) {
            if (flight.at("until").get<double>() > now) {
                out.insert(gpsi);
            }
        }
        return out;
    }
    // ADR-1009: a route was asked for. With `end` the drone is followed until it is there, a day
    // after the planned time at most; without, no route is allowed.
    void flight(const std::string& gpsi, const std::optional<uae::Place>& end) {
        if (facts_ == nullptr) {
            return;
        }
        {
            const std::lock_guard lock(mutex_);
            std::erase_if(flights_, [&](const auto& one) {
                const bool over = one.first == gpsi ||
                                  one.second.at("until").template get<double>() < unix_seconds();
                if (over) {
                    kept_flights_.remove(one.first);
                }
                return over;
            });
            if (end.has_value() && flights_.size() >= most_flights_) {
                spdlog::warn("uae: too many flights, the arrival of one is not looked for");
            } else if (end.has_value()) {
                constexpr double kDay = 86400;
                const json kept{{"lat", end->at.latitude},
                                {"lon", end->at.longitude},
                                {"until", end->time + kDay}};
                flights_[gpsi] = kept;
                kept_flights_.put(gpsi, kept.dump());
            }
        }
        facts_->tell(gpsi, "flight-refused", !end.has_value());
        facts_->tell(gpsi, "arrived", false);
        follow_soon();
    }
    void follow_soon() {
        if (!nef_.try_post([this] { tracker_.follow(wanted()); })) {
            spdlog::warn("uae: too much to ask the NEF for, it is done later");
        }
    }

    static double unix_seconds() {
        return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch())
            .count();
    }
    void look_for_arrival(const std::string& gpsi) {
        const auto state = tracker_.state_of(gpsi);
        const auto at =
            state.has_value() ? ue_tracking::coordinates_of(state->location, cells_) : std::nullopt;
        if (!at.has_value()) {
            return;
        }
        {
            const std::lock_guard lock(mutex_);
            const auto flight = flights_.find(gpsi);
            if (flight == flights_.end() ||
                ue_tracking::metres_between(
                    *at, {flight->second.at("lat"), flight->second.at("lon")}) > arrival_range_) {
                return;
            }
            flights_.erase(flight);
            kept_flights_.remove(gpsi);
        }
        if (facts_ != nullptr) {
            facts_->tell(gpsi, "arrived", true);
        }
        follow_soon();
    }
    void changed(const std::string& gpsi) {
        look_for_arrival(gpsi);
        for (const auto& [id, kept] : status_.all()) {
            tell_status(id, kept, gpsi);
        }
        // Whoever moved may be near any host.
        for (const auto& [id, kept] : dynamic_info_.all()) {
            tell_nearby(id, kept);
        }
        if (management_ != nullptr) {
            management_->moved(gpsi);
        }
    }
    // TS 29.257 5.3.2.4.2.
    void tell_status(const std::string& id, const json& kept, const std::string& gpsi) {
        const auto uavs = kept.at("gpsis").get<std::vector<std::string>>();
        const auto at = std::ranges::find(uavs, gpsi);
        const auto state = tracker_.state_of(gpsi);
        if (at == uavs.end() || !state.has_value() ||
            (state->location.empty() && state->status.empty())) {
            return;
        }
        const auto& subscription = kept.at("subscription");
        json one{{"uavId",
                  subscription.at("uavIds").at(
                      static_cast<std::size_t>(std::distance(uavs.begin(), at)))},
                 {"uavLocInfo", state->location}};
        if (!state->status.empty()) {
            one["uavNetConnStatus"] = {{"statusInfo", state->status},
                                       {"timestamp", state->status_time}};
        }
        send(subscription.at("notificationUri").get<std::string>() + "/uav-status",
             {{"subscriptionId", id}, {"rTUavStatus", json::array({one})}});
    }
    // 5.6.2.3.2. The same drones at the same places are told once.
    void tell_nearby(const std::string& id, const json& kept) {
        const auto host = kept.at("gpsi").get<std::string>();
        const auto uavs = tracker_.all();
        const auto near = uae::nearby(host, kept.at("range").get<double>(), uavs, cells_);
        const json told{{"near", near}, {"to", kept.at("subscription")}};
        {
            const std::lock_guard lock(mutex_);
            auto& last = told_[id];
            if (last == told) {
                return;
            }
            last = told;
        }
        if (facts_ != nullptr) { // the drones together, itself among them
            facts_->tell(host, "drones", near.size() + 1);
        }
        if (!near.empty()) { // uavsInfo has at least one: that all have left cannot be told
            send(kept.at("subscription").at("notifUri").get<std::string>(),
                 {{"subscId", id}, {"hostUavLoc", uavs.at(host).location}, {"uavsInfo", near}});
        }
    }
    void forget(const std::string& id, const json& kept) {
        if (facts_ != nullptr) {
            facts_->tell(kept.value("gpsi", std::string{}), "drones", nullptr);
        }
        const std::lock_guard lock(mutex_);
        told_.erase(id);
    }

    // A notification whose answer matters. Blocks.
    std::optional<std::pair<int, std::string>> ask(const std::string& uri, const json& body) {
        const auto resp = asking_.send(notification(uri, body));
        if (!resp.has_value()) {
            spdlog::warn("uae: a notification was not answered: {}", resp.error());
            return std::nullopt;
        }
        return std::pair{static_cast<int>(resp->status), resp->body};
    }
    void send(const std::string& uri, json body) {
        if (!notices_.try_post([this, uri, body = std::move(body)] {
                const auto resp = client_.send(notification(uri, body));
                if (!resp.has_value() || resp->status / 100 != 2) {
                    spdlog::warn("uae: a notification was not taken: {}",
                                 resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                                  : resp.error());
                }
            })) {
            spdlog::warn("uae: too many notifications wait, one is lost");
        }
    }

private:
    static sbi_core::http2::ClientRequest notification(const std::string& uri, const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = uri;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        return req;
    }

    ue_tracking::Resources& status_;
    ue_tracking::Resources& dynamic_info_;
    nf_config::StateMap& kept_flights_;
    const double arrival_range_; // metres
    const std::size_t most_flights_;
    std::map<std::string, json> flights_; // by GPSI: where a drone is expected, until when
    const ue_tracking::Cells cells_;
    sbi_core::http2::Client nef_client_{uae_tls()};
    ue_tracking::Tracker tracker_;
    mutable std::mutex mutex_;
    std::map<std::string, json> told_; // by subscription
    sbi_core::ChargingFacts* facts_ = nullptr;
    uae::Management* management_ = nullptr;
    sbi_core::http2::Client client_{uae_tls()};
    sbi_core::http2::Client asking_{uae_tls()};
    sbi_core::BoundedWorker notices_{10000};
    // Last: their threads end before what they use does.
    sbi_core::BoundedWorker nef_{100};
};

} // namespace

int main() {
    sbi_core::init_logging("uae");
    sbi_core::init_tracing("uae");
    const auto config = nf_config::load("uae", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "UAE_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address", "UAE_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "UAE_NRF_BASE_URL");
    const auto nef_base =
        nf_config::require<std::string>(config, "nef_base_url", "UAE_NEF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "UAE_SELF_BASE_URL");
    const auto most = nf_config::require<std::size_t>(config, "max_subscriptions");
    const auto most_uavs = nf_config::require<std::size_t>(config, "max_uavs_per_subscription");
    // Which API callers it serves, by NF instance ID. Empty: every one with a token.
    const auto consumers = nf_config::require<std::set<std::string>>(config, "consumers");
    // CAA-level UAV ID to GPSI, for callers that name a UAV by the former alone.
    const auto uav_ids = nf_config::require<std::map<std::string, std::string>>(config, "uav_ids");
    const auto cells = ue_tracking::parse_cells(nf_config::require<json>(config, "cells"));
    if (!cells.has_value() || most < 1 || most_uavs < 1) {
        spdlog::critical("uae: the settings cannot be used: {}",
                         cells.has_value() ? "max_subscriptions or max_uavs_per_subscription"
                                           : "cells: " + cells.error());
        return 1;
    }
    const auto sky = uae::parse_sky(nf_config::require<json>(config, "flight_routes"));
    if (!sky.has_value()) {
        spdlog::critical("uae: flight_routes cannot be used: {}", sky.error());
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "uae",
        nf_config::require<std::string>(config, "advertised_ipv4", "UAE_ADVERTISED_IPV4"),
        nrf_base);
    const auto u1 = nf_config::require<json>(config, "drone_link");
    auto valkey = nf_config::state_valkey(config, "UAE", "uae");
    if (!valkey.has_value()) {
        spdlog::critical("uae: redis_url is needed, the subscriptions are kept there");
        return 1;
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "UAE_STATE_NAME").value_or("uae"));

    sbi_core::init_metrics(metrics_bind_address);
    auto requests_total = sbi_core::get_meter("uae")->CreateUInt64Counter(
        "uae_requests_total", "Requests by API, method and result");
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());

    std::optional<ue_tracking::Resources> status;
    std::optional<ue_tracking::Resources> dynamic_info;
    // ADR-1004: declared before what tells it something.
    const auto charging_facts =
        sbi_core::make_charging_facts(config, "uae", instance_id, nrf_base, uae_tls());
    std::optional<Service> service;
    std::optional<uae::Drones> drones;
    std::optional<ue_tracking::Resources> c2;
    std::optional<ue_tracking::Resources> uss;
    std::optional<ue_tracking::Resources> daa;
    std::optional<ue_tracking::Resources> paths;
    std::optional<ue_tracking::Resources> zones;
    std::optional<ue_tracking::Resources> hosts;
    const auto device = nf_config::require<json>(config, "drone_messages");
    const auto device_timeout =
        std::chrono::milliseconds(nf_config::require<int>(device, "timeout_ms"));
    try {
        status.emplace(*state.map("status"), most);
        dynamic_info.emplace(*state.map("dynamic-info"), most);
        service.emplace(*status,
                        *dynamic_info,
                        *cells,
                        nef_base,
                        nrf_base,
                        instance_id,
                        self_base + kCallback,
                        *state.map("uavs"),
                        *state.map("flights"),
                        nf_config::require<double>(config, "arrival_range_metres"),
                        most,
                        device_timeout);
        service->tell_facts(charging_facts.get());
        c2.emplace(*state.map("c2"), most);
        uss.emplace(*state.map("uss"), most);
        daa.emplace(*state.map("daa"), most);
        paths.emplace(*state.map("flight-paths"), most);
        zones.emplace(*state.map("zones"), most);
        hosts.emplace(*state.map("hosts"), most);
        drones.emplace(
            *state.map("drones"),
            nf_config::require<std::size_t>(u1, "max_drones"),
            std::chrono::seconds(nf_config::require<int>(u1, "registration_max_lifetime_seconds")));
    } catch (const std::exception& e) {
        spdlog::critical("uae: the kept state cannot be read: {}", e.what());
        return 1;
    }

    boost::asio::io_context ioc;
    // ADR-0994: the API invokers of CAPIF beside the callers with a token of the NRF.
    auto server_tls = uae_tls();
    std::unique_ptr<capif::Exposer> capif_exposer;
    try {
        capif_exposer = capif::make_exposer(config, CERTS_DIR, "uae", {"/uae-"}, server_tls);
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

    const auto gpsi_of = [&](const json& uav_id) -> std::string {
        if (uav_id.contains("gpsi")) {
            return uav_id.at("gpsi").get<std::string>();
        }
        const auto known = uav_ids.find(uav_id.value("caaId", ""));
        return known == uav_ids.end() ? std::string{} : known->second;
    };
    std::optional<app_keys::KeySource> keys; // of the drones, below
    app_keys::PhoneSender to_drones(
        {.name_space = kAkma,
         .media_type = uae::kUaeInfoType,
         .port = nf_config::require<unsigned short>(device, "port"),
         .timeout = device_timeout},
        nf_config::require<std::size_t>(device, "at_a_time"),
        10000,
        [&](const std::string& gpsi) -> std::optional<app_keys::PhoneContext> {
            const auto drone = drones->get(gpsi, uae::Drones::Clock::now());
            if (!drone.has_value() || !keys.has_value() || drone->address.empty()) {
                return std::nullopt;
            }
            auto key = keys->get(drone->a_kid, app_keys::kTls13PskProtocol);
            if (!key.has_value()) {
                spdlog::info("uae: no key for a drone: {}", key.error().why);
                return std::nullopt;
            }
            key->id = drone->a_kid;
            key->address = drone->address;
            return *key;
        });
    uae::Management management(
        {.server_id = self_base,
         .groups = nf_config::require<std::map<std::string, std::vector<std::string>>>(
             config, "uas_groups"),
         .direct_range = nf_config::require<double>(device, "direct_c2_range_metres"),
         .follow_drones = nf_config::require<bool>(device, "follow_registered_drones"),
         .answer = 2 * device_timeout},
        {.send =
             [&](const std::string& gpsi, std::string document, app_keys::PhoneSender::Done done) {
                 to_drones.send(gpsi, std::move(document), std::move(done));
             },
         .notify = [&](const std::string& uri, json body) { service->send(uri, std::move(body)); },
         .ask = [&](const std::string& uri, const json& body) { return service->ask(uri, body); },
         .places = [&] { return service->places(); },
         .gpsi_of = gpsi_of,
         .fact = charging_facts == nullptr
                     ? decltype(uae::Management::Peers::fact){}
                     : [&](const std::string& subject,
                           const std::string& fact,
                           json value) { charging_facts->tell(subject, fact, std::move(value)); }},
        {.c2 = *c2, .uss = *uss, .daa = *daa, .paths = *paths, .zones = *zones, .hosts = *hosts},
        *drones,
        *cells);
    service->manage(management);

    // Each API's own part: a subscription of its YAML as what is kept, or the refusal.
    using Checked = tl::expected<json, Response>;
    const auto check_status = [&](const json& wanted) -> Checked {
        json gpsis = json::array();
        for (const auto& uav : wanted.at("uavIds")) {
            const auto gpsi = gpsi_of(uav);
            if (gpsi.empty()) {
                return tl::make_unexpected(
                    wrong("/uavIds/" + std::to_string(gpsis.size()), "the UAV is not known"));
            }
            gpsis.push_back(gpsi);
        }
        if (gpsis.empty() || gpsis.size() > most_uavs) {
            return tl::make_unexpected(
                wrong("/uavIds", "1 to " + std::to_string(most_uavs) + " UAVs are possible"));
        }
        return json{{"subscription", wanted}, {"gpsis", gpsis}};
    };
    const auto check_dynamic_info = [&](const json& wanted) -> Checked {
        const auto gpsi = gpsi_of(wanted.at("uavId"));
        if (gpsi.empty()) {
            return tl::make_unexpected(wrong("/uavId", "the UAV is not known"));
        }
        const auto range = wanted.at("proxRangInfo").find("range");
        if (range == wanted.at("proxRangInfo").end() || range->get<double>() < 0) {
            return tl::make_unexpected(
                wrong("/proxRangInfo", "a range in metres is needed, rangeInfo is not looked at"));
        }
        return json{{"subscription", wanted}, {"gpsi", gpsi}, {"range", *range}};
    };
    const auto seen = [&](json subscription) { // no optional feature is there
        if (subscription.contains("suppFeat")) {
            subscription["suppFeat"] = "0";
        }
        return subscription;
    };

    const auto guarded = [&](const char* method,
                             const std::string& path,
                             const std::string& api,
                             auto handler) {
        server.add_route(
            method, path, [&, api, method, handler = std::move(handler)](const Request& req) {
                auto resp = consumers.empty() || consumers.contains(req.token_sub)
                                ? handler(req)
                                : problem_response(403,
                                                   "Forbidden",
                                                   "the caller is no consumer of this server",
                                                   std::nullopt);
                requests_total->Add(
                    1, {{"api", api}, {"method", method}, {"result", std::to_string(resp.status)}});
                return resp;
            });
    };
    const auto serve = [&]<typename Subscription>(const std::string& root,
                                                  int created,
                                                  ue_tracking::Resources& resources,
                                                  const auto& check,
                                                  const auto& tell) {
        const auto route = [&, root](const char* method, const std::string& path, auto handler) {
            guarded(method, path, root, std::move(handler));
        };
        const auto one = root + "/{id}";
        route("GET", root, [&](const Request&) {
            json out = json::array();
            for (const auto& [id, kept] : resources.all()) {
                out.push_back(seen(kept.at("subscription")));
            }
            return Response::json(200, out.dump());
        });
        route("POST", root, [&, root, created](const Request& req) {
            Response no;
            const auto body = sbi_core::http2::parse_json_body<Subscription>(req, no);
            if (!body.has_value()) {
                return no;
            }
            const auto kept = check(json(*body));
            if (!kept.has_value()) {
                return kept.error();
            }
            const auto id = resources.add(*kept);
            if (!id.has_value()) {
                return problem_response(500,
                                        "Internal Server Error",
                                        "too many subscriptions",
                                        "INSUFFICIENT_RESOURCES");
            }
            tell(*id, *kept); // of the UAVs that are followed already
            service->follow_soon();
            auto resp = Response::json(created, seen(kept->at("subscription")).dump());
            resp.headers.emplace("location", self_base + root + "/" + *id);
            return resp;
        });
        route("GET", one, [&](const Request& req) {
            const auto kept = resources.get(req.path_params.at("id"));
            return kept.has_value() ? Response::json(200, seen(kept->at("subscription")).dump())
                                    : not_there();
        });
        const auto change = [&](const std::string& id, const json& wanted) {
            const auto kept = check(wanted);
            if (!kept.has_value()) {
                return kept.error();
            }
            if (!resources.replace(id, *kept)) {
                return not_there();
            }
            tell(id, *kept);
            service->follow_soon();
            return Response::json(200, seen(kept->at("subscription")).dump());
        };
        // TS 29.257 5.3.2.2.3, note: another consumer than the one that made it may do this.
        route("PUT", one, [&, change](const Request& req) {
            Response no;
            const auto& id = req.path_params.at("id");
            if (!resources.get(id).has_value()) {
                return not_there();
            }
            const auto body = sbi_core::http2::parse_json_body<Subscription>(req, no);
            return body.has_value() ? change(id, json(*body)) : no;
        });
        if constexpr (std::is_same_v<Subscription, sbi_gen::UAVDynInfoSubsc>) {
            route("PATCH", one, [&, change](const Request& req) {
                const auto type = req.headers.find("content-type");
                if (type == req.headers.end() ||
                    !type->second.starts_with("application/merge-patch+json")) {
                    auto resp = problem_response(415,
                                                 "Unsupported Media Type",
                                                 "PATCH needs application/merge-patch+json",
                                                 std::nullopt);
                    resp.headers.emplace("accept-patch", "application/merge-patch+json");
                    return resp;
                }
                const auto& id = req.path_params.at("id");
                const auto kept = resources.get(id);
                if (!kept.has_value()) {
                    return not_there();
                }
                Response no;
                const auto patch =
                    sbi_core::http2::parse_json_body<sbi_gen::UAVDynInfoSubscPatch>(req, no);
                if (!patch.has_value()) {
                    return no;
                }
                auto wanted = kept->at("subscription");
                wanted.merge_patch(json(*patch));
                return change(id, wanted);
            });
        }
        route("DELETE", one, [&](const Request& req) {
            const auto& id = req.path_params.at("id");
            const auto kept = resources.get(id);
            if (!resources.remove(id)) {
                return not_there();
            }
            service->forget(id, kept.value_or(json::object()));
            service->follow_soon();
            return no_content();
        });
    };
    const auto tell_all = [&](const std::string& id, const json& kept) {
        for (const auto& gpsi : kept.at("gpsis")) {
            service->tell_status(id, kept, gpsi.get<std::string>());
        }
    };
    const auto tell_near = [&](const std::string& id, const json& kept) {
        service->tell_nearby(id, kept);
    };
    // 200, not 201: TS29257_UAE_RealtimeUAVStatus.yaml, against the text of 5.3.2.2.2.
    serve.operator()<sbi_gen::RTUavStatusSubsc>(kStatus, 200, *status, check_status, tell_all);
    serve.operator()<sbi_gen::UAVDynInfoSubsc>(
        kDynamicInfo, 201, *dynamic_info, check_dynamic_info, tell_near);

    uae::add_routes(
        {.add = guarded, .follow = [&] { service->follow_soon(); }, .self_base = self_base},
        management);

    // TS 29.257 5.8.2.2, TS 23.255 7.10.
    guarded("POST", kFlightRoute, "/uae-frs/v1", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::FlightRouteReq>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const json wanted = *body;
        if (gpsi_of(wanted.at("uavId")).empty()) {
            return wrong("/uavId", "the UAV is not known");
        }
        const auto& flight = wanted.at("flightChars");
        const auto& quality = flight.at("reqMinQos");
        const auto place = [](const json& waypoint) -> std::optional<uae::Place> {
            const auto at = ue_tracking::coordinates_of(
                {{"geographicArea", waypoint.at("location")}}, ue_tracking::Cells{});
            const auto time = sbi_core::parse_rfc3339(waypoint.at("time").get<std::string>());
            if (!at.has_value() || !time.has_value()) {
                return std::nullopt;
            }
            uae::Place out{.at = *at,
                           .altitude = std::nullopt,
                           .time = std::chrono::duration<double>(time->time_since_epoch()).count()};
            if (const auto altitude = waypoint.at("location").find("altitude");
                altitude != waypoint.at("location").end()) {
                out.altitude = altitude->get<double>();
            }
            return out;
        };
        const auto start = place(flight.at("flightStart"));
        const auto end = place(flight.at("flightEnd"));
        if (!start.has_value()) {
            return wrong("/flightChars/flightStart", "a point or a polygon, and a time are needed");
        }
        if (!end.has_value() || end->time <= start->time) {
            return wrong("/flightChars/flightEnd",
                         "a point or a polygon, and a time after the start are needed");
        }
        std::vector<uae::Coverage> usable;
        const auto available = flight.contains("servAvail")
                                   ? std::optional(flight.at("servAvail").get<int>())
                                   : std::nullopt;
        std::ranges::copy_if(sky->coverage, std::back_inserter(usable), [&](const auto& cell) {
            return uae::good_enough(cell, quality, available);
        });
        const auto route = uae::plan(*start, *end, *sky, usable);
        service->flight(gpsi_of(wanted.at("uavId")), route.has_value() ? end : std::nullopt);
        if (!route.has_value()) { // the API has no answer of its own for this
            return problem_response(403, "Forbidden", route.error(), std::nullopt);
        }
        json out{{"frWaypointsList", json::array()}};
        for (const auto& one : *route) {
            json location{{"shape", "POINT"},
                          {"point", {{"lat", one.at.latitude}, {"lon", one.at.longitude}}}};
            if (one.altitude.has_value()) {
                location["shape"] = "POINT_ALTITUDE";
                location["altitude"] = *one.altitude;
            }
            const std::chrono::system_clock::time_point time{
                std::chrono::seconds(std::llround(one.time))};
            out["frWaypointsList"].push_back(
                {{"location", location}, {"time", sbi_core::format_rfc3339(time)}});
        }
        if (wanted.contains("suppFeat")) {
            out["suppFeat"] = "0";
        }
        return Response::json(200, out.dump());
    });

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
                return service->reported(req.path_params.at("gpsi"), body) ? no_content()
                                                                           : not_there();
            } catch (const json::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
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
             {sbi_core::nrf::service_entry("uae-uav-status", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("uae-udi", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("uae-c2opmode-mngt", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("uae-ucm", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("uae-daa", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("uae-fpm", "v1", "1.0.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("uae-ntz", "v1", "1.0.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("uae-frs", "v1", "1.0.0", profile_ipv4, port)})},
    };
    // TS 32.254 5.4: who calls an API pays for it.
    std::unique_ptr<exposure_charging::ExposureCharging> charging;
    if (const auto settings = exposure_charging::parse_exposure_charging(
            config.value("exposure_charging", json::object()));
        !settings.has_value()) {
        nf_config::fatal("uae: exposure_charging: " + settings.error());
    } else if (settings->enabled) {
        charging = std::make_unique<exposure_charging::ExposureCharging>(
            *settings, "uae", instance_id, nrf_base, server_tls, "/uae-");
        server.set_interceptor([&charging](const Request& req,
                                           const std::string& route,
                                           const sbi_core::http2::Handler& handler) {
            return route.starts_with(kCallback) ? handler(req)
                                                : charging->on_request(req, route, handler);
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
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    // What the NEF did not take, or has ended, is asked for again.
    const std::jthread again([&](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            service->follow_soon();
            for (const auto& gpsi : drones->expire(uae::Drones::Clock::now())) {
                management.gone(gpsi);
            }
        }
    });

    // U1-AE. A drone or a controller shows itself with a key of its SIM (AKMA), and the AAnF names
    // its GPSI, so nobody registers another's.
    std::optional<app_keys::PhoneListener> listener;
    if (nf_config::require<bool>(u1, "enabled")) {
        const auto timeout = std::chrono::milliseconds(nf_config::require<int>(u1, "timeout_ms"));
        keys.emplace(nf_config::require<std::string>(u1, "aanf_base_url", "UAE_AANF_BASE_URL"),
                     nrf_base,
                     instance_id,
                     nf_config::require<std::string>(u1, "fqdn"),
                     std::chrono::seconds(nf_config::require<int>(u1, "context_seconds")),
                     timeout,
                     uae_tls(),
                     app_keys::KeySource::Identity::Gpsi);
        listener.emplace(
            app_keys::PhoneListener::Config{
                .name = "uae",
                .media_type = uae::kUaeInfoType,
                .address = nf_config::require<std::string>(u1, "bind_address"),
                .port = nf_config::require<unsigned short>(u1, "port"),
                .threads = nf_config::require<std::size_t>(u1, "threads"),
                .most_connections = nf_config::require<std::size_t>(u1, "max_connections")},
            [&](const std::string& name_space,
                const std::string& id) -> std::optional<app_keys::PhoneContext> {
                if (name_space != kAkma) {
                    return std::nullopt;
                }
                const auto found = keys->get(id, app_keys::kTls13PskProtocol);
                if (!found) {
                    spdlog::info("uae: no key for a drone: {}", found.error().why);
                    return std::nullopt;
                }
                return *found;
            },
            [&](const app_keys::PhoneContext& phone, const std::string& document) {
                app_keys::PhoneListener::Reply reply;
                const auto message = uae::read_message(document);
                if (!message.has_value()) {
                    reply.status = 400;
                    return reply;
                }
                auto asked = uae::parse_uae_info(*message);
                if (!asked.has_value()) {
                    auto answer = management.from_drone(phone.gpsi, *message);
                    requests_total->Add(1,
                                        {{"api", "u1-ae"},
                                         {"method", "message"},
                                         {"result", std::to_string(answer.status)}});
                    reply.status = answer.status;
                    if (answer.message.has_value()) {
                        reply.body = uae::write_message(std::move(*answer.message));
                    }
                    service->follow_soon(); // a host may have come
                    return reply;
                }
                asked->a_kid = phone.id;
                asked->address = phone.address;
                const auto now = uae::Drones::Clock::now();
                const auto named = uav_ids.find(asked->uav_id);
                const bool own = asked->uav_id == phone.gpsi ||
                                 (named != uav_ids.end() && named->second == phone.gpsi);
                const bool done = own && (asked->ends ? drones->remove(phone.gpsi)
                                                      : drones->add(phone.gpsi, *asked, now));
                std::optional<std::chrono::seconds> left;
                if (const auto drone = drones->get(phone.gpsi, now);
                    done && drone.has_value() && drone->until.has_value()) {
                    left = std::chrono::ceil<std::chrono::seconds>(*drone->until - now);
                }
                requests_total->Add(1,
                                    {{"api", "u1-ae"},
                                     {"method", asked->ends ? "de-registration" : "registration"},
                                     {"result", done ? "success" : "failure"}});
                if (done && asked->ends) {
                    management.gone(phone.gpsi);
                } else if (done) {
                    management.registered(phone.gpsi);
                }
                if (done) {
                    service->follow_soon();
                }
                reply.body = uae::write_result(asked->ends, done, left);
                return reply;
            });
        spdlog::info("uae: drones reach it at port {} (TLS 1.3, key of the SIM)", listener->port());
    }
    spdlog::info("uae: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    to_drones.stop(); // its answers go to `management`, which ends before it
    return 0;
}
