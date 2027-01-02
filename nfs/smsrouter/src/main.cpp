// nfs/smsrouter: the SMS Router (ADR-1106). The UDM gives it the SMSF of a user and tells the
// SMS-GMSC this router's address instead; the SMS goes through here. So nobody who sends an SMS
// learns the user's SUPI or serving node. TS 23.540 V19.2.0 5.1.3 and 5.1.9.
//
// Generated from specs/5G_APIs-REL-19/TS29577_Nrouter_SMService.yaml (TS 29.577 V19.4.0),
// forge.3gpp.org REL-19, commit bca84b6.
//
// DISCLOSED, not hidden: SBI only, no MAP and no Diameter. No MPS priority, no correlationId. The
// routing information is in this process: after a restart the SMS-GMSC asks the UDM again.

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
#include <semaphore>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29577_Nrouter_SMService.hpp"
#include "event_charging/event_charging.hpp"
#include "nf_config/nf_config.hpp"
#include "sms_routing/sms_routing.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/smsrouter/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/smsrouter/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kInfos = "/nrouter-smservice/v1/mt-sm-infos/{gpsi}";

sbi_core::http2::TlsConfig router_tls() {
    return {.cert_path = CERTS_DIR "/smsrouter/cert.pem",
            .key_path = CERTS_DIR "/smsrouter/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(router_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "smsrouter",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("smsrouter: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("smsrouter: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

// One SMS that the customer got through this router (TS 32.291 SMSChargingInformation), with its
// own rating group beside the SMSF's charge for the SMS itself.
json fee(const std::string& supi, const std::string& gpsi, std::int64_t rating_group) {
    return {
        {"sMSChargingInformation",
         {{"sMMessageType", "DELIVERY"},
          {"recipientInfo", json::array({{{"recipientSUPI", supi}, {"recipientGPSI", gpsi}}})}}},
        {"multipleUnitUsage",
         json::array(
             {{{"ratingGroup", rating_group},
               {"usedUnitContainer",
                json::array({{{"localSequenceNumber", 1}, {"serviceSpecificUnits", 1}}})}}})}};
}

} // namespace

int main() {
    sbi_core::init_logging("smsrouter");
    sbi_core::init_tracing("smsrouter");
    const auto config = nf_config::load("smsrouter", CONFIG_DIR);
    const auto port = nf_config::require<std::uint16_t>(config, "port", "SMSROUTER_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "SMSROUTER_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "smsrouter",
        nf_config::require<std::string>(config, "advertised_ipv4", "SMSROUTER_ADVERTISED_IPV4"),
        nrf_base);
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("smsrouter: ") + name + " must be at least 1");
        }
        return value;
    };
    const std::chrono::seconds answer_time(at_least_1("smsf_answer_seconds"));
    const std::chrono::seconds keep(at_least_1("route_seconds"));
    const auto most_waiting = at_least_1("max_sms_waiting");
    sbi_core::init_metrics(nf_config::require<std::string>(
        config, "metrics_bind_address", "SMSROUTER_METRICS_BIND_ADDRESS"));

    const std::string instance_id = sbi_core::generate_uuid_v4();
    sbi_core::http2::Client client(router_tls());
    const sms_routing::Send send = [&client](const auto& req) { return client.send(req); };
    sms_routing::Finder finder(send, nrf_base, "SMS_ROUTER", std::chrono::seconds(60));
    sms_routing::Routes routes(static_cast<std::size_t>(at_least_1("max_routes")), keep);
    std::counting_semaphore<> room(most_waiting);

    const auto& fees = config.at("charging");
    const auto rating_group = nf_config::require<std::int64_t>(fees, "rating_group");
    std::optional<event_charging::Client> charging;
    if (nf_config::require<bool>(fees, "enabled")) {
        // No NodeFunctionality of TS 32.291 is an SMS router's; the SMSF's is the nearest, and
        // nFName says who it is.
        charging.emplace(
            event_charging::Policy{.log_name = "smsrouter",
                                   .what = "private SMS",
                                   .chf_base_url = nf_config::require<std::string>(
                                       fees, "chf_base_url", "SMSROUTER_CHF_BASE_URL"),
                                   .spool_dir = nf_config::require<std::string>(fees, "spool_dir")},
            event_charging::Consumer{
                .node_functionality = "SMSF", .instance_id = instance_id, .plmn_id = {}},
            router_tls());
    }

    const auto meter = sbi_core::get_meter("smsrouter");
    const auto sms_total =
        meter->CreateUInt64Counter("smsrouter_sms_total", "SMS through this router, by result");
    const auto routes_total = meter->CreateUInt64Counter(
        "smsrouter_routes_total", "Routing information from the UDM, by result");

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, router_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "SMS_ROUTER",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto api_root = "https://" + profile_ipv4 + ":" + std::to_string(port);

    // Nrouter_SMService_RoutingInfo, TS 29.577 5.3.2.2.
    server.add_route("PUT", kInfos, [&](const Request& req) {
        auto route = sms_routing::read_route(req);
        if (!route) {
            routes_total->Add(1, {{"result", "refused"}});
            return std::move(route.error());
        }
        const auto& gpsi = req.path_params.at("gpsi");
        const auto put = routes.put(gpsi, std::move(*route));
        if (put == sms_routing::Routes::Put::Full) {
            routes_total->Add(1, {{"result", "refused"}});
            return problem_response(500,
                                    "Internal Server Error",
                                    "too many users have routing information here",
                                    "INSUFFICIENT_RESOURCES");
        }
        routes_total->Add(1, {{"result", "ok"}});
        sbi_gen::CreatedRoutingData_Nrouter_SMService here;
        here.routerIpv4 = profile_ipv4;
        here.routerNfInstanceId = instance_id;
        const bool created = put == sms_routing::Routes::Put::Created;
        auto resp = Response::json(created ? 201 : 200, json(here).dump());
        if (created) {
            resp.headers.emplace("location",
                                 api_root + "/nrouter-smservice/v1/mt-sm-infos/" + gpsi);
        }
        return resp;
    });

    // Nrouter_SMService_MtForwardSm, 5.3.2.3.
    server.add_route("POST", std::string(kInfos) + "/sendsms", [&](const Request& req) {
        const auto& gpsi = req.path_params.at("gpsi");
        const auto tell = [&sms_total](const char* result) {
            sms_total->Add(1, {{"result", result}});
        };
        const auto route = routes.get(gpsi);
        if (!route) {
            tell("no_route");
            return problem_response(
                404, "Not Found", "no routing information for this user", "ROUTING_INFO_NOT_FOUND");
        }
        auto sms = sms_routing::read_sms(req);
        if (!sms) {
            tell("refused");
            return std::move(sms.error());
        }
        if (!room.try_acquire()) {
            tell("busy");
            return problem_response(
                503, "Service Unavailable", "too many SMS wait for a phone", "NF_CONGESTION");
        }
        const auto outcome =
            sms_routing::forward_to_smsf(send, finder, *route, sms->payload, answer_time);
        room.release();
        const bool taken = sms_routing::acknowledged(outcome);
        tell(taken ? "delivered" : "not_delivered");
        if (taken && charging) {
            charging->report({.mode = event_charging::Mode::Pec,
                              .subscriber = route->supi,
                              .resource = {},
                              .id = {},
                              .release_key = {}},
                             fee(route->supi, gpsi, rating_group));
        }
        return sms_routing::answer(outcome);
    });

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "SMS_ROUTER"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices",
                        json::array({sbi_core::nrf::service_entry(
                            "nrouter-smservice", "v1", "1.2.0", profile_ipv4, port)})}};
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& changed) {
            sbi_core::apply_common_settings(server, changed);
        });
    server.start();
    const std::jthread sweeper([&routes](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(10))) {
            routes.sweep();
        }
    });
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("smsrouter: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
