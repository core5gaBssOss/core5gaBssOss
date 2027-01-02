// nfs/scscf: S-CSCF. Registration and authentication with IMS AKA, and deregistration by the user,
// by the HSS and by expiry (ADR-0824); the registration-state event package (ADR-0832).
//
// Stage 2: TS 23.228 V19.8.0 5.2.2, 5.3 and Annex AA (the HSS over SBI). Stage 3: TS 24.229
// V19.7.0 5.4.1 and 5.4.2.1 for SIP (registrar.hpp, reg_event.hpp), TS 29.562 V19.6.0 for the HSS
// (hss_client.hpp) with TS29562_Nhss_{imsUEAU,imsUECM,imsSDM}.yaml (specs/5G_APIs-REL-19, commit
// bca84b6), DTOs generated into sbi_gen.
//
// Listening points: SIP over UDP and TCP (Mw, towards the P-CSCF and I-CSCF), and SBI for the
// HSS's DeregistrationNotification callback. The S-CSCF registers with the NRF as NFType SCSCF.
//
// DISCLOSED, not hidden (registrar.hpp and reg_event.hpp have their own lists):
//   * Calls (calls.hpp, ADR-0835) and application servers over ISC with the user's initial filter
//     criteria (filter_criteria.hpp, ADR-0840) have their own lists. The shared iFC sets the HSS
//     names by number are this S-CSCF's configuration (`shared_ifc_sets`).
//   * Mw runs without TLS or IPsec of its own: TS 33.210 protects it between networks. The
//     "integrity-protected" parameter is believed from the addresses of `sip_trusted_networks`
//     only; anything else is refused with 403.
//   * The HSS is configured (`hss_base_url`), not discovered at the NRF (TS 23.228 AA.3.2).
//   * Changes of a subscriber's IMS profile while registered are not followed: no
//     Nhss_imsSDM subscription yet. A re-authentication reads the profile again.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <latch>
#include <memory>
#include <resip/stack/Helper.hxx>
#include <rutil/BaseException.hxx>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "TS29562_Nhss_imsUECM.hpp"
#include "as_registrations.hpp"
#include "calls.hpp"
#include "hss_client.hpp"
#include "ims_sip/endpoint.hpp"
#include "ims_sip/identity.hpp"
#include "ims_sip/trusted_networks.hpp"
#include "nf_config/nf_config.hpp"
#include "reg_event.hpp"
#include "registrar.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/scscf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/scscf/CMakeLists.txt)"
#endif

// The path of our deregCallbackUri; TS 29.562 leaves it to the S-CSCF.
constexpr const char* kDeregistrationPath = "/callbacks/ims-deregistration";

http2::TlsConfig scscf_tls() {
    return http2::TlsConfig{
        .cert_path = CERTS_DIR "/scscf/cert.pem",
        .key_path = CERTS_DIR "/scscf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

// Runs on its own std::jthread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    http2::Client http_client(scscf_tls());
    for (int attempt = 0; attempt < 300; ++attempt) {
        http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = nrf_base + "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000000";
        if (http_client.send(probe).has_value()) {
            break;
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            return;
        }
    }
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "scscf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!stop.stop_requested()) {
        if (sbi_core::nrf::register_instance(http_client, reg)) {
            spdlog::info("scscf: registered with NRF");
            break;
        }
        spdlog::warn("scscf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(
        http_client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

ims_sip::TrustedNetworks sip_trusted_networks(const json& config) {
    try {
        return ims_sip::TrustedNetworks(
            nf_config::require<std::vector<std::string>>(config, "sip_trusted_networks"));
    } catch (const std::invalid_argument& error) {
        nf_config::fatal(std::string("scscf: sip_trusted_networks: ") + error.what());
    }
}

// `shared_ifc_sets`: [{"id": <CscfFilterSetId>, "ifcs": [<TS 29.562 Ifc>, ...]}, ...]
scscf::SharedIfcSets shared_ifc_sets(const json& config) {
    scscf::SharedIfcSets out;
    for (const auto& set : config.value("shared_ifc_sets", json::array())) {
        out[set.at("id").get<std::int64_t>()] = set.at("ifcs").get<std::vector<sbi_gen::Ifc>>();
    }
    return out;
}

std::vector<std::string> sip_uris(const json& config, const char* key) {
    auto uris = nf_config::require<std::vector<std::string>>(config, key);
    if (uris.empty() || !std::ranges::all_of(uris, ims_sip::valid_sip_uri)) {
        nf_config::fatal(std::string("scscf: ") + key + " needs SIP URIs");
    }
    return uris;
}

bool is_reg_event(const resip::SipMessage& message) {
    try {
        return message.method() == resip::SUBSCRIBE && message.exists(resip::h_Event) &&
               message.header(resip::h_Event).value() == "reg";
    } catch (const resip::BaseException&) {
        return false; // the header is malformed
    }
}

class EndpointSender : public scscf::CallSip {
public:
    explicit EndpointSender(std::function<ims_sip::Endpoint&()> endpoint)
        : endpoint_(std::move(endpoint)) {}
    void send(Message message) override { endpoint_().send(std::move(message)); }
    void send_to(Message request, const resip::Uri& next) override {
        endpoint_().send_to(std::move(request), next);
    }
    void cancel(const resip::Data& branch, const resip::Tokens* reasons) override {
        endpoint_().cancel(branch, reasons);
    }

private:
    std::function<ims_sip::Endpoint&()> endpoint_;
};

} // namespace

int main() {
    sbi_core::init_logging("scscf");
    sbi_core::init_tracing("scscf");

    const auto config = nf_config::load("scscf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "SCSCF_PORT");
    const auto bind = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "SCSCF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "SCSCF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "scscf",
        nf_config::require<std::string>(config, "advertised_ipv4", "SCSCF_ADVERTISED_IPV4"),
        nrf_base);
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "SCSCF_SELF_BASE_URL");
    const auto workers = nf_config::require<std::size_t>(config, "sip_worker_threads");
    const auto max_pending = nf_config::require<std::size_t>(config, "sip_max_pending_requests");
    if (workers == 0 || max_pending == 0) {
        nf_config::fatal("scscf: sip_worker_threads and sip_max_pending_requests must not be 0");
    }
    const auto trusted = sip_trusted_networks(config);
    const scscf::RegistrarConfig registrar_config{
        .server_name = nf_config::require<std::string>(config, "server_name", "SCSCF_SERVER_NAME"),
        .route_uri =
            nf_config::require<std::string>(config, "sip_route_uri", "SCSCF_SIP_ROUTE_URI"),
        .home_network = nf_config::require<std::string>(config, "home_network"),
        .min_expires = std::chrono::seconds(nf_config::require<std::uint32_t>(
            config, "min_expires_seconds", "SCSCF_MIN_EXPIRES_SECONDS")),
        .max_expires =
            std::chrono::seconds(nf_config::require<std::uint32_t>(config, "max_expires_seconds")),
        .max_users = nf_config::require<std::size_t>(config, "max_registered_users")};
    for (const auto& uri : {registrar_config.server_name, registrar_config.route_uri}) {
        if (!ims_sip::valid_sip_uri(uri)) {
            nf_config::fatal("scscf: not a SIP URI: " + uri);
        }
    }
    const scscf::RegEventConfig event_config{.route_uri = registrar_config.route_uri,
                                             .home_network = registrar_config.home_network,
                                             .max_expires = registrar_config.max_expires,
                                             .max_per_user = nf_config::require<std::size_t>(
                                                 config, "max_reg_event_subscriptions_per_user")};
    if (registrar_config.min_expires > registrar_config.max_expires) {
        nf_config::fatal("scscf: min_expires_seconds is larger than max_expires_seconds");
    }

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("scscf");
    auto registers = meter->CreateUInt64Counter("scscf_register_total",
                                                "REGISTER requests answered, by status code");
    auto subscribes = meter->CreateUInt64Counter("scscf_subscribe_total",
                                                 "SUBSCRIBE requests answered, by status code");
    auto call_requests = meter->CreateUInt64Counter(
        "scscf_requests_total",
        "Requests of calls and other services answered, by method and final status code");
    auto released = meter->CreateUInt64Counter("scscf_calls_released_total",
                                               "Calls ended because a registration ended");
    auto dialogs = meter->CreateInt64UpDownCounter(
        "scscf_dialogs", "SIP dialogs (calls and subscriptions) of served users");
    auto ended = meter->CreateUInt64Counter("scscf_registration_ended_total",
                                            "Registration sets ended other than by the user, by "
                                            "reason (hss, expiry, application_server)");
    auto shed = meter->CreateUInt64Counter(
        "scscf_sip_overload_total", "SIP requests answered 503: too many waiting for a worker");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("scscf: starting, nfInstanceId={}", instance_id);

    scscf::SbiHss hss(
        scscf_tls(),
        {.hss_base = nf_config::require<std::string>(config, "hss_base_url", "SCSCF_HSS_BASE_URL"),
         .server_name = registrar_config.server_name,
         .instance_id = instance_id,
         .dereg_callback_uri = self_base + kDeregistrationPath});
    scscf::Registrar registrar(registrar_config, hss);
    std::latch endpoint_ready(1);
    std::unique_ptr<ims_sip::Endpoint> endpoint;
    // Handlers use this pointer: endpoint.reset() clears the unique_ptr before the endpoint's own
    // destructor has joined the thread they run on.
    ims_sip::Endpoint* sip = nullptr;
    scscf::RegEvents events(event_config, registrar, [&](std::unique_ptr<resip::SipMessage> m) {
        endpoint_ready.wait();
        sip->send(std::move(m));
    });
    const scscf::CallsConfig calls_config{
        .server_name = registrar_config.server_name,
        .route_uri = registrar_config.route_uri,
        .home_network = registrar_config.home_network,
        .icscfs = sip_uris(config, "icscfs"),
        .max_transactions = nf_config::require<std::size_t>(config, "sip_max_transactions"),
        .max_dialogs = nf_config::require<std::size_t>(config, "max_dialogs"),
        .shared_ifc_sets = shared_ifc_sets(config),
        .as_answer_within = std::chrono::milliseconds(
            nf_config::require<std::int64_t>(config, "as_answer_timeout_ms"))};
    EndpointSender sender([&]() -> ims_sip::Endpoint& {
        endpoint_ready.wait();
        return *sip;
    });
    scscf::Calls calls(calls_config, registrar, sender, [&](const std::string& method, int code) {
        call_requests->Add(1, {{"method", method}, {"code", std::to_string(code)}});
    });
    // The registrar waits for the HSS, so requests leave the endpoint's handler thread at once.
    boost::asio::thread_pool pool(workers);
    // ADR-0920: application servers are told of registrations (TS 24.229 5.4.1.7).
    scscf::AsRegistrations as_registrations(
        {.server_name = registrar_config.server_name,
         .route_uri = calls_config.route_uri,
         .home_network = registrar_config.home_network,
         .shared_ifc_sets = calls_config.shared_ifc_sets},
        [&](std::unique_ptr<resip::SipMessage> m) {
            endpoint_ready.wait();
            sip->send(std::move(m));
        },
        [&](const std::string& impi) {
            boost::asio::post(pool, [&, impi] {
                const auto count = registrar.deregister(impi);
                ended->Add(count, {{"reason", "application_server"}});
                spdlog::warn("scscf: {} registration sets ended: an application server that the "
                             "user needs does not answer",
                             count);
            });
        });
    registrar.on_change([&](const scscf::Change& change) {
        // Calls first: the BYE must reach the UE before its P-CSCF hears of the deregistration.
        if (const auto count = calls.changed(change); count > 0) {
            released->Add(count);
            spdlog::info("scscf: released {} calls: the registration ended", count);
        }
        events.changed(change);
        as_registrations.changed(change);
    });

    boost::asio::io_context ioc;
    http2::Server server(ioc, bind, port, scscf_tls());
    server.set_nf_instance_id(instance_id);
    // Nhss_imsUECM DeregistrationNotification. A notification carries no access token (TS 33.501
    // 13.4.1.0); mutual TLS authenticates the HSS.
    server.add_route(
        "POST",
        kDeregistrationPath,
        [&](const http2::Request& req) {
            http2::Response response;
            const auto data =
                http2::parse_json_body<sbi_gen::DeregistrationData_Nhss_imsUECM>(req, response);
            if (!data) {
                return response;
            }
            std::vector<std::string> impis{data->impi};
            if (data->associatedImpis) {
                impis.insert(
                    impis.end(), data->associatedImpis->begin(), data->associatedImpis->end());
            }
            // Only PERMANENT_TERMINATION tells the UE not to register again (5.4.1.5).
            const auto removed = registrar.deregistered_by_hss(impis,
                                                               data->deregReason.reasonCode.value ==
                                                                       "PERMANENT_TERMINATION"
                                                                   ? scscf::End::kRejected
                                                                   : scscf::End::kDeactivated);
            ended->Add(removed, {{"reason", "hss"}});
            spdlog::info("scscf: the HSS ended {} registration sets, reason {}",
                         removed,
                         data->deregReason.reasonCode.value);
            response.status = 204;
            return response;
        },
        http2::RouteAuth::None);

    std::atomic<std::size_t> waiting{0};
    const auto reply = [&](const resip::SipMessage& request, int code) {
        std::unique_ptr<resip::SipMessage> response(resip::Helper::makeResponse(request, code));
        response->remove(resip::h_Contacts);
        sip->send(std::move(response));
    };
    const auto on_message = [&](std::unique_ptr<resip::SipMessage> message) {
        endpoint_ready.wait();
        if (message->isResponse()) {
            if (!as_registrations.response(*message) &&
                !calls.response(*message)) { // to a NOTIFY or a BYE of our own
                events.answered(*message);
            }
            return;
        }
        if (!trusted.sent(*message)) {
            if (message->method() == resip::ACK) {
                return;
            }
            spdlog::warn("scscf: SIP request from outside sip_trusted_networks refused");
            return reply(*message, 403);
        }
        if (message->method() != resip::REGISTER && !is_reg_event(*message)) {
            return calls.request(std::move(message));
        }
        if (waiting.fetch_add(1) >= max_pending) {
            waiting.fetch_sub(1);
            shed->Add(1);
            return reply(*message, 503);
        }
        boost::asio::post(pool, [&, request = std::shared_ptr(std::move(message))] {
            const bool subscribe = request->method() == resip::SUBSCRIBE;
            try {
                if (subscribe) {
                    const int code = events.subscribe(*request);
                    subscribes->Add(1, {{"code", std::to_string(code)}});
                    waiting.fetch_sub(1);
                    return;
                }
                auto response = registrar.handle(*request);
                registers->Add(
                    1,
                    {{"code", std::to_string(response->header(resip::h_StatusLine).statusCode())}});
                sip->send(std::move(response));
            } catch (const std::exception& error) {
                // reSIProcate parses a header when it is first read and throws if it is malformed.
                spdlog::warn("scscf: SIP request not understood: {}", error.what());
                (subscribe ? subscribes : registers)->Add(1, {{"code", "400"}});
                reply(*request, 400);
            }
            waiting.fetch_sub(1);
        });
    };
    endpoint = std::make_unique<ims_sip::Endpoint>(
        ims_sip::EndpointConfig{
            .name = "scscf-mw",
            .address = nf_config::require<std::string>(
                config, "sip_bind_address", "SCSCF_SIP_BIND_ADDRESS"),
            .port = nf_config::require<std::uint16_t>(config, "sip_port", "SCSCF_SIP_PORT")},
        on_message);
    sip = endpoint.get();
    endpoint_ready.count_down();

    std::jthread expiry([&](const std::stop_token& stop) {
        std::int64_t shown_dialogs = 0;
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            if (const auto count = registrar.expire(); count > 0) {
                ended->Add(count, {{"reason", "expiry"}});
                spdlog::info("scscf: {} registration sets expired", count);
            }
            events.expire();
            calls.tick();
            if (const auto now = static_cast<std::int64_t>(calls.dialogs()); now != shown_dialogs) {
                dialogs->Add(now - shown_dialogs);
                shown_dialogs = now;
            }
        }
    });

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "SCSCF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30}};
    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("scscf: SIP ready, callbacks on https://{}:{} (TLS 1.3 + mTLS)", bind, port);
    sbi_core::run_multi_threaded(ioc);
    nrf_lifecycle.request_stop();
    expiry.request_stop();
    pool.stop(); // requests not started are dropped; a UE retransmits
    pool.join();
    endpoint.reset();
    return 0;
}
