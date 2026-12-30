// nfs/vae: the VAE Server, the application enabler for V2X. A service for vehicles sends messages
// to its vehicles and hears from them, forms groups, has sessions with one vehicle, sets how
// vehicles speak to each other, asks for quality of service, and hears which vehicles are near and
// where a V2X service is offered (ADR-0978, ADR-0997).
//
// Stage 2: TS 23.286 V19.1.0 9. Stage 3: TS 29.486 V19.5.0 5.2, 5.4 to 5.11 and 5.13
// (TS29486_VAE_*.yaml; specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6); to the
// vehicles (V1-AE) TS 24.486 V19.0.0. It registers with the NRF as an AF:
// TS29510_Nnrf_NFManagement.yaml has no NFType for a VAE server.
//
// DISCLOSED, not hidden: 10 of the 12 APIs of TS 29.486; the distribution of files (it needs
// broadcast) and the zones for vulnerable road users are left out. There is no other VAE server.
// The places are those the core knows, by the monitoring events of the NEF (TS 29.122) in place of
// the SEAL servers: a cell, with the coordinates that the operator gives for it. This is no
// protection from collisions.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/charging_facts.hpp"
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
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29486_VAE_HDMapDynamicInfo.hpp"
#include "TS29486_VAE_ServiceContinuity.hpp"
#include "app_keys/key_source.hpp"
#include "app_keys/phone_listener.hpp"
#include "app_keys/phone_sender.hpp"
#include "capif_aef/exposer.hpp"
#include "exposure_charging/exposure_charging.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "service_routes.hpp"
#include "services.hpp"
#include "ue_tracking/positions.hpp"
#include "ue_tracking/resources.hpp"
#include "ue_tracking/tracker.hpp"
#include "vehicles.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/vae/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/vae/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kNearby = "/vae-hdmap-dynamic-info/v1/subscriptions";
constexpr const char* kAreas = "/vae-service-continuity/v1/geo-areas";
constexpr const char* kCallback = "/vae-callback/v1/monitoring";
constexpr const char* kQosCallback = "/vae-callback/v1/qos";
constexpr const char* kAkma = "3GPP-AKMA"; // the name space of its PSK identities

sbi_core::http2::TlsConfig vae_tls() {
    return {.cert_path = CERTS_DIR "/vae/cert.pem",
            .key_path = CERTS_DIR "/vae/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(vae_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "vae",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("vae: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("vae: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response not_there() {
    return problem_response(404, "Not Found", "no such subscription", std::nullopt);
}
Response no_content() {
    Response out;
    out.status = 204;
    return out;
}

// The subscriptions for what is near a vehicle, and their notifications.
class Nearby {
public:
    // `ues`: GPSI by V2X UE ID. Throws when the state cannot be read.
    Nearby(ue_tracking::Resources& subscriptions,
           std::map<std::string, std::string> ues,
           ue_tracking::Cells cells,
           std::string self_base,
           const std::string& nef_base,
           const std::string& nrf_base,
           const std::string& instance_id,
           nf_config::StateMap& followed)
        : subscriptions_(subscriptions), ues_(std::move(ues)), cells_(std::move(cells)),
          self_base_(std::move(self_base)), tracker_(nef_client_,
                                                     nef_base,
                                                     nrf_base,
                                                     instance_id,
                                                     self_base_ + kCallback,
                                                     followed,
                                                     [this](const std::string&) { tell_all(); }) {
        for (const auto& [id, gpsi] : ues_) {
            ids_.emplace(gpsi, id);
        }
    }

    // ADR-1004, before the server runs: whom to tell what a price can depend on.
    void tell_facts(sbi_core::ChargingFacts* facts) { facts_ = facts; }
    bool knows(const std::string& ue) const { return ues_.contains(ue); }
    bool reported(const std::string& gpsi, const json& notification) {
        return tracker_.notified(gpsi, notification);
    }

    // TS 23.286 9.16.4 step 2 asks for all UEs in the area. The NEF is asked for UEs, not for
    // areas, so all that are configured are followed while somebody has a subscription.
    void follow_soon() {
        if (!nef_.try_post([this] {
                std::set<std::string> wanted;
                if (!subscriptions_.all().empty()) {
                    for (const auto& [id, gpsi] : ues_) {
                        wanted.insert(gpsi);
                    }
                }
                tracker_.follow(wanted);
            })) {
            spdlog::warn("vae: too much to ask the NEF for, it is done later");
        }
    }

    void tell_all() {
        for (const auto& [id, subscription] : subscriptions_.all()) {
            tell(id, subscription);
        }
    }
    // TS 29.486 5.7.2.3.2. The same UEs at the same places are told once.
    void tell(const std::string& id, const json& subscription) {
        const auto host = ues_.find(subscription.at("ueId").get<std::string>());
        if (host == ues_.end()) { // taken out of the settings since
            return;
        }
        json near = json::array();
        for (const auto& one : ue_tracking::near(
                 host->second, subscription.at("range").get<double>(), tracker_.all(), cells_)) {
            const auto known = ids_.find(one.gpsi);
            // The API has the place as a UserLocation. One that is known as an area alone, which
            // this NEF never sends, cannot be told.
            if (known != ids_.end() && one.location.contains("userLocation")) {
                near.push_back({{"nearbyUeId", known->second},
                                {"location", one.location.at("userLocation")},
                                {"distance", std::llround(one.metres)}});
            }
        }
        const json told{{"near", near}, {"to", subscription}};
        {
            const std::lock_guard lock(mutex_);
            auto& last = told_[id];
            if (last == told) {
                return;
            }
            last = told;
        }
        if (facts_ != nullptr) {
            facts_->tell(host->second, "friend-near", !near.empty());
        }
        if (!near.empty()) { // nearbyUeInfo has at least one: that all have left cannot be told
            send(subscription.at("notifUri").get<std::string>(),
                 {{"resourceUri", self_base_ + kNearby + "/" + id}, {"nearbyUeInfo", near}});
        }
    }
    void forget(const std::string& id, const json& subscription) {
        if (const auto host = ues_.find(subscription.at("ueId").get<std::string>());
            facts_ != nullptr && host != ues_.end()) {
            facts_->tell(host->second, "friend-near", nullptr);
        }
        const std::lock_guard lock(mutex_);
        told_.erase(id);
    }

    void send(const std::string& uri, json body) {
        if (!notices_.try_post([this, uri, body = std::move(body)] {
                sbi_core::http2::ClientRequest req;
                req.method = "POST";
                req.url = uri;
                req.headers.emplace("content-type", "application/json");
                req.body = body.dump();
                const auto resp = client_.send(req);
                if (!resp.has_value() || resp->status / 100 != 2) {
                    spdlog::warn("vae: a notification was not taken: {}",
                                 resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                                  : resp.error());
                }
            })) {
            spdlog::warn("vae: too many notifications wait, one is lost");
        }
    }

private:
    ue_tracking::Resources& subscriptions_;
    const std::map<std::string, std::string> ues_;
    std::map<std::string, std::string> ids_; // V2X UE ID by GPSI
    const ue_tracking::Cells cells_;
    const std::string self_base_;
    sbi_core::http2::Client nef_client_{vae_tls()};
    ue_tracking::Tracker tracker_;
    std::mutex mutex_;
    std::map<std::string, json> told_; // by subscription
    sbi_core::ChargingFacts* facts_ = nullptr;
    sbi_core::http2::Client client_{vae_tls()};
    sbi_core::BoundedWorker notices_{10000};
    // Last: their threads end before what they use does.
    sbi_core::BoundedWorker nef_{100};
};

// The QoS sessions at the NEF (TS 29.122 AsSessionWithQoS), and callers whose answer matters.
class Network {
public:
    Network(std::string nef_base,
            const std::string& nrf_base,
            const std::string& instance_id,
            std::chrono::milliseconds answer)
        : oauth_(nef_, nrf_base + "/oauth2/token", instance_id, "3gpp-as-session-with-qos", "NEF"),
          root_(std::move(nef_base)), id_(instance_id) {
        application_.set_timeouts(answer, answer);
    }

    std::optional<std::string> reserve(const json& body) {
        const auto resp = at_nef(
            "POST", root_ + "/3gpp-as-session-with-qos/v1/" + id_ + "/subscriptions", body.dump());
        if (!resp.has_value() || resp->status != 201) {
            spdlog::warn("vae: the NEF gives no QoS: {}",
                         resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
            return std::nullopt;
        }
        const auto location = resp->headers.find("location");
        if (location == resp->headers.end()) {
            return std::nullopt;
        }
        return location->second.starts_with("/") ? root_ + location->second : location->second;
    }
    void release(const std::string& uri) {
        const auto resp = at_nef("DELETE", uri, {});
        if (!resp.has_value() || (resp->status / 100 != 2 && resp->status != 404)) {
            spdlog::warn("vae: the NEF has not ended a QoS session: {}",
                         resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        }
    }
    std::optional<std::pair<int, std::string>> ask(const std::string& uri, const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = uri;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = application_.send(req);
        return resp.has_value()
                   ? std::optional(std::pair(static_cast<int>(resp->status), resp->body))
                   : std::nullopt;
    }
    void later(std::function<void()> work) {
        if (!worker_.try_post(std::move(work))) {
            spdlog::warn("vae: too much to do for the QoS, some of it is lost");
        }
    }
    void stop() { worker_.stop(); }

private:
    tl::expected<sbi_core::http2::ClientResponse, std::string>
    at_nef(const std::string& method, const std::string& url, std::string body) {
        const auto token = oauth_.get_bearer_token();
        if (!token.has_value()) {
            return tl::make_unexpected("no token: " + token.error());
        }
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.headers.emplace("authorization", "Bearer " + *token);
        if (!body.empty()) {
            req.headers.emplace("content-type", "application/json");
            req.body = std::move(body);
        }
        return nef_.send(req);
    }

    sbi_core::http2::Client nef_{vae_tls()};
    sbi_core::http2::Client application_{vae_tls()};
    sbi_core::OAuth2Client oauth_;
    const std::string root_;
    const std::string id_;
    sbi_core::BoundedWorker worker_{10000}; // last: its thread uses the others
};

} // namespace

int main() {
    sbi_core::init_logging("vae");
    sbi_core::init_tracing("vae");
    const auto config = nf_config::load("vae", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "VAE_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address", "VAE_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "VAE_NRF_BASE_URL");
    const auto nef_base =
        nf_config::require<std::string>(config, "nef_base_url", "VAE_NEF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "VAE_SELF_BASE_URL");
    const auto most = nf_config::require<std::size_t>(config, "max_subscriptions");
    // Which API callers it serves, by NF instance ID. Empty: every one with a token.
    const auto consumers = nf_config::require<std::set<std::string>>(config, "consumers");
    // GPSI by V2X UE ID.
    const auto ues = nf_config::require<std::map<std::string, std::string>>(config, "v2x_ues");
    // The V2X services (V2X service IDs) offered in each area, by its GEO ID.
    const auto areas =
        nf_config::require<std::map<std::string, std::set<std::string>>>(config, "service_areas");
    const auto cells = ue_tracking::parse_cells(nf_config::require<json>(config, "cells"));
    if (!cells.has_value() || most < 1) {
        spdlog::critical("vae: the settings cannot be used: {}",
                         cells.has_value() ? "max_subscriptions" : "cells: " + cells.error());
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "vae",
        nf_config::require<std::string>(config, "advertised_ipv4", "VAE_ADVERTISED_IPV4"),
        nrf_base);
    auto valkey = nf_config::state_valkey(config, "VAE", "vae");
    if (!valkey.has_value()) {
        spdlog::critical("vae: redis_url is needed, the subscriptions are kept there");
        return 1;
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "VAE_STATE_NAME").value_or("vae"));

    sbi_core::init_metrics(metrics_bind_address);
    auto requests_total = sbi_core::get_meter("vae")->CreateUInt64Counter(
        "vae_requests_total", "Requests by API, method and result");
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());

    // ADR-1004: declared before what tells it something.
    const auto charging_facts =
        sbi_core::make_charging_facts(config, "vae", instance_id, nrf_base, vae_tls());
    std::optional<ue_tracking::Resources> subscriptions;
    std::optional<Nearby> nearby;
    const auto link = nf_config::require<json>(config, "vehicle_link");
    const auto device = nf_config::require<json>(config, "vehicle_messages");
    const auto device_timeout =
        std::chrono::milliseconds(nf_config::require<int>(device, "timeout_ms"));
    auto settings = vae::parse_settings(config);
    if (!settings.has_value()) {
        spdlog::critical("vae: the settings cannot be used: {}", settings.error());
        return 1;
    }
    settings->server_id = self_base;
    settings->self_base = self_base;
    settings->reports_to = "https://" + nf_config::require<std::string>(link, "fqdn") + ":" +
                           std::to_string(nf_config::require<int>(link, "port")) + "/reports/";
    settings->answer = 2 * device_timeout;
    std::map<std::string, std::unique_ptr<ue_tracking::Resources>> kept;
    std::optional<vae::Vehicles> vehicles;
    try {
        subscriptions.emplace(*state.map("nearby"), most);
        nearby.emplace(*subscriptions,
                       ues,
                       *cells,
                       self_base,
                       nef_base,
                       nrf_base,
                       instance_id,
                       *state.map("ues"));
        nearby->tell_facts(charging_facts.get());
        for (const char* name : {"messages",
                                 "deliveries",
                                 "groups",
                                 "sessions",
                                 "v2v",
                                 "pc5",
                                 "v2p",
                                 "requirements",
                                 "control"}) {
            kept.emplace(name, std::make_unique<ue_tracking::Resources>(*state.map(name), most));
        }
        vehicles.emplace(
            *state.map("vehicles"),
            nf_config::require<std::size_t>(link, "max_vehicles"),
            std::chrono::seconds(nf_config::require<int>(link, "registration_lifetime_seconds")));
    } catch (const std::exception& e) {
        spdlog::critical("vae: the kept state cannot be read: {}", e.what());
        return 1;
    }

    boost::asio::io_context ioc;
    // ADR-0994: the API invokers of CAPIF beside the callers with a token of the NRF.
    auto server_tls = vae_tls();
    std::unique_ptr<capif::Exposer> capif_exposer;
    try {
        capif_exposer = capif::make_exposer(config, CERTS_DIR, "vae", {"/vae-"}, server_tls);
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

    std::optional<app_keys::KeySource> keys; // of the vehicles, below
    Network network(nef_base, nrf_base, instance_id, device_timeout);
    app_keys::PhoneSender to_vehicles(
        {.name_space = kAkma,
         .media_type = vae::kVaeInfoType,
         .port = nf_config::require<unsigned short>(device, "port"),
         .timeout = device_timeout},
        nf_config::require<std::size_t>(device, "at_a_time"),
        10000,
        [&](const std::string& gpsi) -> std::optional<app_keys::PhoneContext> {
            const auto vehicle = vehicles->get(gpsi, vae::Vehicles::Clock::now());
            if (!vehicle.has_value() || !keys.has_value()) {
                return std::nullopt;
            }
            auto key = keys->get(vehicle->a_kid, app_keys::kTls13PskProtocol);
            if (!key.has_value()) {
                spdlog::info("vae: no key for a vehicle: {}", key.error().why);
                return std::nullopt;
            }
            key->id = vehicle->a_kid;
            key->address = vehicle->reception.address;
            key->port = vehicle->reception.port;
            key->path = vehicle->reception.path;
            return *key;
        });
    vae::Services services(
        std::move(*settings),
        {.send =
             [&](const std::string& gpsi,
                 std::string document,
                 app_keys::PhoneSender::Done done,
                 app_keys::PhoneCaller::Method method,
                 std::string path) {
                 to_vehicles.send(
                     gpsi, std::move(document), std::move(done), method, std::move(path));
             },
         .notify = [&](const std::string& uri, json body) { nearby->send(uri, std::move(body)); },
         .ask = [&](const std::string& uri, const json& body) { return network.ask(uri, body); },
         .gpsi_of = [&](const std::string& ue) -> std::string {
             const auto known = ues.find(ue);
             return known == ues.end() ? std::string{} : known->second;
         },
         .reserve = [&](const json& body) { return network.reserve(body); },
         .release = [&](const std::string& uri) { network.release(uri); },
         .later = [&](std::function<void()> work) { network.later(std::move(work)); },
         .fact = charging_facts == nullptr
                     ? decltype(vae::Services::Peers::fact){}
                     : [&](const std::string& subject,
                           const std::string& fact,
                           json value) { charging_facts->tell(subject, fact, std::move(value)); }},
        {.messages = *kept.at("messages"),
         .deliveries = *kept.at("deliveries"),
         .groups = *kept.at("groups"),
         .sessions = *kept.at("sessions"),
         .v2v = *kept.at("v2v"),
         .pc5 = *kept.at("pc5"),
         .v2p = *kept.at("v2p"),
         .requirements = *kept.at("requirements"),
         .control = *kept.at("control")},
        *vehicles);

    const auto route = [&](const char* method,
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

    // TS 29.486 5.7, TS 23.286 9.16.
    const std::string one = std::string(kNearby) + "/{subscriptionId}";
    route("POST", kNearby, kNearby, [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::HdMapDynamicInfoData>(req, no);
        if (!body.has_value()) {
            return no;
        }
        json subscription = *body;
        if (!nearby->knows(subscription.at("ueId").get<std::string>())) {
            return problem_response(403, "Forbidden", "the V2X UE is not known", std::nullopt);
        }
        if (subscription.contains("suppFeat")) { // no optional feature is there
            subscription["suppFeat"] = "0";
        }
        const auto id = subscriptions->add(subscription);
        if (!id.has_value()) {
            return problem_response(
                500, "Internal Server Error", "too many subscriptions", "INSUFFICIENT_RESOURCES");
        }
        nearby->tell(*id, subscription); // of the UEs that are followed already
        nearby->follow_soon();
        auto resp = Response::json(201, subscription.dump());
        resp.headers.emplace("location", self_base + kNearby + "/" + *id);
        return resp;
    });
    route("GET", one, kNearby, [&](const Request& req) {
        const auto kept = subscriptions->get(req.path_params.at("subscriptionId"));
        return kept.has_value() ? Response::json(200, kept->dump()) : not_there();
    });
    route("DELETE", one, kNearby, [&](const Request& req) {
        const auto& id = req.path_params.at("subscriptionId");
        const auto kept = subscriptions->get(id);
        if (!subscriptions->remove(id)) {
            return not_there();
        }
        if (kept.has_value()) {
            nearby->forget(id, *kept);
        }
        nearby->follow_soon();
        return no_content();
    });

    // TS 29.486 5.6, TS 23.286 9.10.3.
    route("GET", std::string(kAreas) + "/{geoId}", kAreas, [&](const Request& req) {
        const auto wanted = req.query_params.find("service-id");
        if (wanted == req.query_params.end() || wanted->second.empty()) {
            return problem_response(400,
                                    "Bad Request",
                                    "service-id is needed",
                                    "MANDATORY_QUERY_PARAM_MISSING",
                                    {sbi_core::invalid_query_param("service-id", "missing")});
        }
        const auto area = areas.find(req.path_params.at("geoId"));
        if (area == areas.end() || !area->second.contains(wanted->second)) {
            return problem_response(
                404, "Not Found", "the V2X service is not offered in this area", std::nullopt);
        }
        json info{{"serviceIds", json::array({wanted->second})}};
        if (req.query_params.contains("supp-feat")) {
            info["suppFeat"] = "0";
        }
        return Response::json(200, info.dump());
    });

    vae::add_routes({.add = route, .self_base = self_base}, services);

    // UserPlaneNotificationData of the NEF, TS 29.122. No token (TS 33.501 13.4.1.0).
    server.add_route(
        "POST",
        std::string(kQosCallback) + "/{id}/{ue}",
        [&](const Request& req) {
            const auto body = json::parse(req.body, nullptr, /*allow_exceptions=*/false);
            if (!body.is_object()) {
                return problem_response(
                    400, "Bad Request", "the body is no JSON object", "INVALID_MSG_FORMAT");
            }
            try {
                return services.qos_event(req.path_params.at("id"), req.path_params.at("ue"), body)
                           ? no_content()
                           : not_there();
            } catch (const json::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
        },
        sbi_core::http2::RouteAuth::None);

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
                return nearby->reported(req.path_params.at("gpsi"), body) ? no_content()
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
             {sbi_core::nrf::service_entry(
                  "vae-hdmap-dynamic-info", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "vae-service-continuity", "v1", "1.3.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "vae-message-delivery", "v1", "1.3.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("vae-dynamic-group", "v1", "1.3.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "vae-session-Oriented-service", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("vae-v2v-config-req", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("vae-pc5-prov-req", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("vae-v2P-app-req", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("vae-app-req", "v1", "1.3.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("vae-sqci", "v1", "1.0.0", profile_ipv4, port)})},
    };
    // TS 32.254 5.4: who calls an API pays for it.
    std::unique_ptr<exposure_charging::ExposureCharging> charging;
    if (const auto wanted = exposure_charging::parse_exposure_charging(
            config.value("exposure_charging", json::object()));
        !wanted.has_value()) {
        nf_config::fatal("vae: exposure_charging: " + wanted.error());
    } else if (wanted->enabled) {
        charging = std::make_unique<exposure_charging::ExposureCharging>(
            *wanted, "vae", instance_id, nrf_base, server_tls, "/vae-");
        server.set_interceptor([&charging](const Request& req,
                                           const std::string& route,
                                           const sbi_core::http2::Handler& handler) {
            return route.starts_with("/vae-callback/") ? handler(req)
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
            nearby->follow_soon();
        }
    });
    const std::jthread clock([&](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            services.tick();
        }
    });

    // V1-AE. A vehicle shows itself with a key of its SIM (AKMA), and the AAnF names its GPSI, so
    // nobody registers another's.
    std::optional<app_keys::PhoneListener> listener;
    if (nf_config::require<bool>(link, "enabled")) {
        const auto timeout = std::chrono::milliseconds(nf_config::require<int>(link, "timeout_ms"));
        keys.emplace(nf_config::require<std::string>(link, "aanf_base_url", "VAE_AANF_BASE_URL"),
                     nrf_base,
                     instance_id,
                     nf_config::require<std::string>(link, "fqdn"),
                     std::chrono::seconds(nf_config::require<int>(link, "context_seconds")),
                     timeout,
                     vae_tls(),
                     app_keys::KeySource::Identity::Gpsi);
        listener.emplace(
            app_keys::PhoneListener::Config{
                .name = "vae",
                .media_type = vae::kVaeInfoType,
                .address = nf_config::require<std::string>(link, "bind_address"),
                .port = nf_config::require<unsigned short>(link, "port"),
                .threads = nf_config::require<std::size_t>(link, "threads"),
                .most_connections = nf_config::require<std::size_t>(link, "max_connections")},
            [&](const std::string& name_space,
                const std::string& id) -> std::optional<app_keys::PhoneContext> {
                if (name_space != kAkma) {
                    return std::nullopt;
                }
                const auto found = keys->get(id, app_keys::kTls13PskProtocol);
                if (!found) {
                    spdlog::info("vae: no key for a vehicle: {}", found.error().why);
                    return std::nullopt;
                }
                return *found;
            },
            [&](const app_keys::PhoneContext& phone, const std::string& document) {
                app_keys::PhoneListener::Reply reply;
                const auto message = vae::read_message(document);
                if (!message.has_value()) {
                    reply.status = 400;
                    return reply;
                }
                auto answer = services.from_vehicle(phone, *message);
                requests_total->Add(1,
                                    {{"api", "v1-ae"},
                                     {"method", "message"},
                                     {"result", std::to_string(answer.status)}});
                reply.status = answer.status;
                if (answer.message.has_value()) {
                    reply.body = vae::write_message(std::move(*answer.message));
                }
                return reply;
            });
        spdlog::info("vae: V1-AE for the vehicles on port {}", listener->port());
    }
    spdlog::info("vae: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    // Their work uses `services`, which ends before them.
    to_vehicles.stop();
    network.stop();
    return 0;
}
