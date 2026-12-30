// nfs/vae: the VAE Server, the application enabler for V2X. A service for vehicles hears from it
// which other V2X UEs are near one of its vehicles, and whether a V2X service is offered in a
// geographical area (ADR-0978).
//
// Stage 2: TS 23.286 V19.1.0 9.10.3 and 9.16. Stage 3: TS 29.486 V19.5.0 5.6 and 5.7
// (TS29486_VAE_ServiceContinuity.yaml v1.3.0, TS29486_VAE_HDMapDynamicInfo.yaml v1.2.0);
// specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6. It registers with the NRF as an AF:
// TS29510_Nnrf_NFManagement.yaml has no NFType for a VAE server.
//
// DISCLOSED, not hidden: 2 of the 12 APIs of TS 29.486. There is no link to the vehicles (V1-AE, TS
// 24.486) and no other VAE server, so the places are those the core knows, by the monitoring events
// of the NEF (TS 29.122) in place of the SEAL servers: a cell, with the coordinates that the
// operator gives for it. This is no protection from collisions.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/bounded_worker.hpp"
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
#include "capif_aef/exposer.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "ue_tracking/positions.hpp"
#include "ue_tracking/resources.hpp"
#include "ue_tracking/tracker.hpp"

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
        if (!near.empty()) { // nearbyUeInfo has at least one: that all have left cannot be told
            send(subscription.at("notifUri").get<std::string>(),
                 {{"resourceUri", self_base_ + kNearby + "/" + id}, {"nearbyUeInfo", near}});
        }
    }
    void forget(const std::string& id) {
        const std::lock_guard lock(mutex_);
        told_.erase(id);
    }

private:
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

    ue_tracking::Resources& subscriptions_;
    const std::map<std::string, std::string> ues_;
    std::map<std::string, std::string> ids_; // V2X UE ID by GPSI
    const ue_tracking::Cells cells_;
    const std::string self_base_;
    sbi_core::http2::Client nef_client_{vae_tls()};
    ue_tracking::Tracker tracker_;
    std::mutex mutex_;
    std::map<std::string, json> told_; // by subscription
    sbi_core::http2::Client client_{vae_tls()};
    sbi_core::BoundedWorker notices_{10000};
    // Last: their threads end before what they use does.
    sbi_core::BoundedWorker nef_{100};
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

    std::optional<ue_tracking::Resources> subscriptions;
    std::optional<Nearby> nearby;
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
        if (!subscriptions->remove(id)) {
            return not_there();
        }
        nearby->forget(id);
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
         json::array({sbi_core::nrf::service_entry(
                          "vae-hdmap-dynamic-info", "v1", "1.2.0", profile_ipv4, port),
                      sbi_core::nrf::service_entry(
                          "vae-service-continuity", "v1", "1.3.0", profile_ipv4, port)})},
    };
    if (capif_exposer) {
        capif_exposer->start(server);
    }
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    // What the NEF did not take, or has ended, is asked for again.
    const std::jthread again([&](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            nearby->follow_soon();
        }
    });
    spdlog::info("vae: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
