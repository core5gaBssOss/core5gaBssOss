// nfs/ipsmgw: the IP-SM-GW (ADR-1106). It brings an SMS to a phone that is registered in the IMS in
// a SIP MESSAGE, and through the SMSF when that fails. TS 23.540 V19.2.0 5.1.4 and 5.1.6, TS 24.341
// V19.0.0 5.3.3.
//
// Generated from specs/5G_APIs-REL-19/TS29577_Nipsmgw_SMService.yaml (TS 29.577 V19.4.0),
// forge.3gpp.org REL-19, commit bca84b6.
//
// DISCLOSED, not hidden: only SMS to phones; an SMS that a phone sends over the IMS gets 501, as
// does "memory available". SBI only, no MAP and no Diameter. No subscription to the reg event: that
// a phone can take SMS over IP is seen when the IMS refuses the MESSAGE. This gateway tells the UDM
// itself which users it serves; TS 29.503 has the HSS in between. No report of the delivery status
// to the UDM. The users are in this process: after a restart a user is back with the next REGISTER,
// until then SMS go through the SMSF. An SMS in the IMS is not charged here.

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
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <latch>
#include <memory>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "TS29577_Nipsmgw_SMService.hpp"
#include "ims_sip/endpoint.hpp"
#include "ims_sip/identity.hpp"
#include "ims_sip/relay.hpp"
#include "ims_sip/trusted_networks.hpp"
#include "nf_config/nf_config.hpp"
#include "sip_delivery.hpp"
#include "sms_routing/sms_routing.hpp"
#include "users.hpp"
#include "ways.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/ipsmgw/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/ipsmgw/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kInfos = "/nipsmgw-smservice/v1/mt-sm-infos/{gpsi}";

sbi_core::http2::TlsConfig gateway_tls() {
    return {.cert_path = CERTS_DIR "/ipsmgw/cert.pem",
            .key_path = CERTS_DIR "/ipsmgw/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(gateway_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "ipsmgw",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("ipsmgw: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("ipsmgw: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

ims_sip::TrustedNetworks sip_trusted_networks(const json& config) {
    try {
        return ims_sip::TrustedNetworks(
            nf_config::require<std::vector<std::string>>(config, "sip_trusted_networks"));
    } catch (const std::invalid_argument& error) {
        nf_config::fatal(std::string("ipsmgw: sip_trusted_networks: ") + error.what());
    }
}

} // namespace

int main() {
    sbi_core::init_logging("ipsmgw");
    sbi_core::init_tracing("ipsmgw");
    const auto config = nf_config::load("ipsmgw", CONFIG_DIR);
    const auto port = nf_config::require<std::uint16_t>(config, "port", "IPSMGW_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "IPSMGW_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "ipsmgw",
        nf_config::require<std::string>(config, "advertised_ipv4", "IPSMGW_ADVERTISED_IPV4"),
        nrf_base);
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("ipsmgw: ") + name + " must be at least 1");
        }
        return value;
    };
    const std::chrono::seconds answer_time(at_least_1("smsf_answer_seconds"));
    const auto own_uri = nf_config::require<std::string>(config, "sip_uri", "IPSMGW_SIP_URI");
    if (!ims_sip::valid_sip_uri(own_uri)) {
        nf_config::fatal("ipsmgw: sip_uri is not a SIP URI");
    }
    const auto order =
        ipsmgw::parse_order(nf_config::require<std::string>(config, "way_to_phones"));
    if (!order) {
        nf_config::fatal("ipsmgw: way_to_phones must be IMS_FIRST, SMSF_FIRST or IMS_ONLY");
    }
    const auto trusted = sip_trusted_networks(config);
    const auto max_registers = static_cast<std::size_t>(at_least_1("max_registers_waiting"));
    sbi_core::init_metrics(nf_config::require<std::string>(
        config, "metrics_bind_address", "IPSMGW_METRICS_BIND_ADDRESS"));

    const std::string instance_id = sbi_core::generate_uuid_v4();
    sbi_core::http2::Client client(gateway_tls());
    const sms_routing::Send send = [&client](const auto& req) { return client.send(req); };
    sms_routing::Finder finder(send, nrf_base, "IP_SM_GW", std::chrono::seconds(60));
    sms_routing::Routes routes(static_cast<std::size_t>(at_least_1("max_routes")),
                               std::chrono::seconds(at_least_1("route_seconds")));
    ipsmgw::Users users(
        {.hss_base = nf_config::require<std::string>(config, "hss_base_url", "IPSMGW_HSS_BASE_URL"),
         .udm_base = nf_config::require<std::string>(config, "udm_base_url", "IPSMGW_UDM_BASE_URL"),
         .instance_id = instance_id,
         .ipv4 = profile_ipv4,
         .most = static_cast<std::size_t>(at_least_1("max_users"))},
        send);
    const auto most_waiting = at_least_1("max_sms_waiting");
    std::counting_semaphore<> room(most_waiting);

    const auto meter = sbi_core::get_meter("ipsmgw");
    const auto sms_total =
        meter->CreateUInt64Counter("ipsmgw_sms_total", "SMS to phones, by way and result");
    const auto registers_total = meter->CreateUInt64Counter(
        "ipsmgw_register_total", "Third-party REGISTER requests, by result");
    const auto users_now =
        meter->CreateInt64ObservableGauge("ipsmgw_users", "Users that get SMS in the IMS now");
    users_now->AddCallback(
        [](opentelemetry::metrics::ObserverResult result, void* of) {
            opentelemetry::nostd::get<opentelemetry::nostd::shared_ptr<
                opentelemetry::metrics::ObserverResultT<std::int64_t>>>(result)
                ->Observe(static_cast<std::int64_t>(static_cast<ipsmgw::Users*>(of)->size()));
        },
        &users);

    // SIP. Handlers use the pointer: see nfs/imsas/src/main.cpp.
    std::latch endpoint_ready(1);
    ims_sip::Endpoint* sip = nullptr;
    ipsmgw::SipDelivery delivery(
        {.own_uri = own_uri,
         .report_time = std::chrono::seconds(at_least_1("phone_report_seconds")),
         .most = static_cast<std::size_t>(most_waiting)},
        [&](std::unique_ptr<resip::SipMessage> message) {
            endpoint_ready.wait();
            sip->send(std::move(message));
        });
    boost::asio::thread_pool pool(
        static_cast<std::size_t>(at_least_1("sip_worker_threads"))); // wait for the HSS and UDM
    std::atomic<std::size_t> registers_waiting{0};
    const auto third_party_register = [&](const resip::SipMessage& m) {
        const auto impu = ims_sip::public_identity(m.header(resip::h_To).uri());
        const bool leaves = m.exists(resip::h_Expires) && m.header(resip::h_Expires).value() == 0;
        const bool usable =
            !impu.empty() &&
            (leaves || (m.exists(resip::h_Contacts) && !m.header(resip::h_Contacts).empty()));
        sip->send(ims_sip::make_answer(m, usable ? 200 : 400));
        if (usable) {
            // TS 24.229 5.4.1.7: the Contact of a third-party REGISTER is the S-CSCF.
            const bool done =
                leaves ? users.left(impu)
                       : users.registered(impu, m.header(resip::h_Contacts).front().uri());
            registers_total->Add(1, {{"result", done ? "taken" : "failed"}});
        }
    };
    const auto on_message = [&](std::unique_ptr<resip::SipMessage> message) {
        endpoint_ready.wait();
        if (message->isResponse()) {
            return delivery.response(*message);
        }
        if (message->method() == resip::ACK) {
            return;
        }
        if (!trusted.sent(*message)) {
            spdlog::warn("ipsmgw: SIP request from outside sip_trusted_networks refused");
            return sip->send(ims_sip::make_answer(*message, 403));
        }
        if (message->method() != resip::REGISTER) {
            return delivery.request(*message);
        }
        if (registers_waiting.fetch_add(1) >= max_registers) {
            registers_waiting.fetch_sub(1);
            return sip->send(ims_sip::make_answer(*message, 503));
        }
        boost::asio::post(pool, [&, request = std::shared_ptr(std::move(message))] {
            try {
                third_party_register(*request);
            } catch (const std::exception& error) {
                spdlog::warn("ipsmgw: REGISTER not understood: {}", error.what());
                sip->send(ims_sip::make_answer(*request, 400));
            }
            registers_waiting.fetch_sub(1);
        });
    };
    auto endpoint = std::make_unique<ims_sip::Endpoint>(
        ims_sip::EndpointConfig{
            .name = "ipsmgw-isc",
            .address = nf_config::require<std::string>(
                config, "sip_bind_address", "IPSMGW_SIP_BIND_ADDRESS"),
            .port = nf_config::require<std::uint16_t>(config, "sip_port", "IPSMGW_SIP_PORT")},
        on_message);
    sip = endpoint.get();
    endpoint_ready.count_down();

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, gateway_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "IP_SM_GW",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto api_root = "https://" + profile_ipv4 + ":" + std::to_string(port);

    // Nipsmgw_SMService_RoutingInfo, TS 29.577 5.2.2.2.
    server.add_route("PUT", kInfos, [&](const Request& req) {
        auto route = sms_routing::read_route(req);
        if (!route) {
            return std::move(route.error());
        }
        const auto& gpsi = req.path_params.at("gpsi");
        const auto put = routes.put(gpsi, std::move(*route));
        if (put == sms_routing::Routes::Put::Full) {
            return problem_response(500,
                                    "Internal Server Error",
                                    "too many users have routing information here",
                                    "INSUFFICIENT_RESOURCES");
        }
        sbi_gen::CreatedRoutingData_Nipsmgw_SMService here;
        here.ipsmgwIpv4 = profile_ipv4;
        here.ipSmGwNfInstanceId = instance_id;
        const bool created = put == sms_routing::Routes::Put::Created;
        auto resp = Response::json(created ? 201 : 200, json(here).dump());
        if (created) {
            resp.headers.emplace("location",
                                 api_root + "/nipsmgw-smservice/v1/mt-sm-infos/" + gpsi);
        }
        return resp;
    });

    // Nipsmgw_SMService_MtForwardSm, 5.2.2.3: the domain, then the next one (TS 23.540 5.1.6 step
    // 11: "has tried all selectable domains").
    server.add_route("POST", std::string(kInfos) + "/sendsms", [&](const Request& req) {
        const auto& gpsi = req.path_params.at("gpsi");
        const auto route = routes.get(gpsi);
        const auto user = users.find(gpsi, route ? route->supi : std::string{});
        if (!route && !user) {
            return problem_response(
                404, "Not Found", "no routing information for this user", "ROUTING_INFO_NOT_FOUND");
        }
        auto sms = sms_routing::read_sms(req);
        if (!sms) {
            return std::move(sms.error());
        }
        if (!room.try_acquire()) {
            return problem_response(
                503, "Service Unavailable", "too many SMS wait for a phone", "NF_CONGESTION");
        }
        const auto tell = [&sms_total](const char* way, bool taken) {
            sms_total->Add(1, {{"way", way}, {"result", taken ? "delivered" : "not_delivered"}});
        };
        ipsmgw::Ways ways;
        if (user) {
            ways.ims = [&] {
                auto report = delivery.deliver(*user, sms->rp);
                tell("ims", report && report->mti == sms_core::RpMti::AckMsToNetwork);
                return report;
            };
        }
        if (route) {
            ways.smsf = [&] {
                auto out =
                    sms_routing::forward_to_smsf(send, finder, *route, sms->payload, answer_time);
                tell("smsf", sms_routing::acknowledged(out));
                return out;
            };
        }
        const auto outcome = ipsmgw::deliver(*order, ways, sms->cp);
        room.release();
        return sms_routing::answer(outcome);
    });

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "IP_SM_GW"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices",
                        json::array({sbi_core::nrf::service_entry(
                            "nipsmgw-smservice", "v1", "1.2.0", profile_ipv4, port)})}};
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
    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info(
        "ipsmgw: SIP ready as {}, listening on https://{}:{}", own_uri, bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    nrf_lifecycle.request_stop();
    pool.stop();
    pool.join();
    endpoint.reset();
    return 0;
}
