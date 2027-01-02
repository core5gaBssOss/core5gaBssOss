// nfs/pcscf: P-CSCF (ADR-0831), the UE's entry to the IMS. So far: registration and deregistration
// with IMS AKA, and the IPsec between the UE and itself.
//
// Stage 2: TS 23.228 V19.8.0 5.2.2, 5.3.1. Stage 3: TS 24.229 V19.7.0 5.2 for SIP
// (register_proxy.hpp, with the list of what is not built), TS 33.203 V19.1.0 clause 7 and annexes
// H and I for the security associations (associations.hpp, ipsec.hpp).
//
// Listening points, SIP over UDP and TCP: Gm (an unprotected port, and the protected ones) and Mw.
// Calls get their QoS flow from the PCF (media_policy.hpp, ADR-0838).
// It offers no SBI service but takes the PCF's termination requests (N5); it registers with the NRF
// as NFType PCSCF (TS 29.510).
//
// DISCLOSED, not hidden:
//   * `ipsec` "off" keeps the whole procedure but protects nothing: whoever can send from the
//     address and port of a UE is taken for it. For tests without CAP_NET_ADMIN only.
//   * The associations and registrations are in memory: after a restart every UE registers again.
//   * Mw runs without TLS or IPsec of its own: TS 33.210 protects it between networks. The trust
//     domain is the addresses of `sip_trusted_networks`. The I-CSCFs are configured (`icscfs`).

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
#include "sbi_core/told_parameters.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp" // TerminationInfo of TS 29.514, deduplicated there
#include "associations.hpp"
#include "call_proxy.hpp"
#include "ims_sip/endpoint.hpp"
#include "ims_sip/identity.hpp"
#include "ims_sip/sip_json.hpp"
#include "ims_sip/trusted_networks.hpp"
#include "ipsec.hpp"
#include "media_policy.hpp"
#include "nf_config/nf_config.hpp"
#include "reg_watch.hpp"
#include "register_proxy.hpp"
#include "told_messages.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/pcscf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/pcscf/CMakeLists.txt)"
#endif

// Where the PCF ends the QoS of a call: "{notifUri}/terminate" of TS 29.514 5.5.4; notifUri is this
// and the call's name.
constexpr const char* kPolicyCallback = "/callbacks/media-policy";

http2::TlsConfig pcscf_tls() {
    return http2::TlsConfig{
        .cert_path = CERTS_DIR "/pcscf/cert.pem",
        .key_path = CERTS_DIR "/pcscf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

// Runs on its own std::jthread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    http2::Client http_client(pcscf_tls());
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
                                          .log_name = "pcscf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!stop.stop_requested()) {
        if (sbi_core::nrf::register_instance(http_client, reg)) {
            spdlog::info("pcscf: registered with NRF");
            break;
        }
        spdlog::warn("pcscf: NRF registration attempt failed, retrying in 5s");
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
        nf_config::fatal(std::string("pcscf: sip_trusted_networks: ") + error.what());
    }
}

std::string sip_uri(const std::string& uri) {
    if (!ims_sip::valid_sip_uri(uri)) {
        nf_config::fatal("pcscf: not a SIP URI: " + uri);
    }
    return uri;
}

std::vector<std::string> sip_uris(const json& config, const char* key) {
    auto uris = nf_config::require<std::vector<std::string>>(config, key);
    if (uris.empty()) {
        nf_config::fatal(std::string("pcscf: ") + key + " is empty");
    }
    for (const auto& uri : uris) {
        sip_uri(uri);
    }
    return uris;
}

std::vector<pcscf::Algorithms> algorithms(const json& config) {
    std::vector<pcscf::Algorithms> out;
    for (const auto& entry : nf_config::require<json>(config, "ipsec_algorithms")) {
        out.push_back({.integrity = nf_config::require<std::string>(entry, "alg"),
                       .encryption = nf_config::require<std::string>(entry, "ealg")});
        if (!pcscf::supported(out.back())) {
            nf_config::fatal("pcscf: ipsec_algorithms: not a combination of TS 33.203 annex H: " +
                             out.back().integrity + " with " + out.back().encryption);
        }
    }
    if (out.empty()) {
        nf_config::fatal("pcscf: ipsec_algorithms is empty");
    }
    return out;
}

class NoIpsec : public pcscf::Ipsec {
public:
    bool add(const pcscf::SecurityAssociation&) override { return true; }
    void remove(const pcscf::SecurityAssociation&) override {}
};

std::unique_ptr<pcscf::Ipsec> make_ipsec(const std::string& mode,
                                         const std::string& own_ip,
                                         std::vector<std::uint16_t> ports,
                                         std::uint16_t server_port) {
    if (mode == "off") {
        spdlog::warn("pcscf: ipsec is off: nothing between the UEs and this P-CSCF is protected");
        return std::make_unique<NoIpsec>();
    }
    if (mode != "kernel") {
        nf_config::fatal("pcscf: ipsec must be \"kernel\" or \"off\"");
    }
    ports.push_back(server_port);
    try {
        return pcscf::make_kernel_ipsec(own_ip, ports);
    } catch (const std::exception& error) {
        nf_config::fatal(std::string("pcscf: ") + error.what());
    }
}

class EndpointSender : public pcscf::Sip {
public:
    explicit EndpointSender(const pcscf::ToldMessages& told) : told_(told) {}
    // nullptr on shutdown: one endpoint goes first while the other still delivers messages.
    void attach(ims_sip::Endpoint* gm, ims_sip::Endpoint* mw) {
        const std::scoped_lock lock(mutex_);
        gm_ = gm;
        mw_ = mw;
    }
    void to_ue(std::unique_ptr<resip::SipMessage> response) override {
        told_.to_ue(*response);
        const std::scoped_lock lock(mutex_);
        if (gm_ != nullptr) {
            gm_->send(std::move(response));
        }
    }
    void to_ue(std::unique_ptr<resip::SipMessage> request, const resip::Uri& ue) override {
        told_.to_ue(*request, ue);
        const std::scoped_lock lock(mutex_);
        if (gm_ != nullptr) {
            gm_->send_to(std::move(request), ue);
        }
    }
    void route_to_core(std::unique_ptr<resip::SipMessage> request) override {
        to_core(std::move(request)); // the endpoint sends both by what the message says
    }
    void cancel_to_core(const resip::Data& branch, const resip::Tokens* reasons) override {
        const std::scoped_lock lock(mutex_);
        if (mw_ != nullptr) {
            mw_->cancel(branch, reasons);
        }
    }
    void cancel_to_ue(const resip::Data& branch, const resip::Tokens* reasons) override {
        const std::scoped_lock lock(mutex_);
        if (gm_ != nullptr) {
            gm_->cancel(branch, reasons);
        }
    }
    void to_core(std::unique_ptr<resip::SipMessage> response) override {
        const std::scoped_lock lock(mutex_);
        if (mw_ != nullptr) {
            mw_->send(std::move(response));
        }
    }
    void to_core(std::unique_ptr<resip::SipMessage> request, const resip::Uri& next) override {
        const std::scoped_lock lock(mutex_);
        if (mw_ != nullptr) {
            mw_->send_to(std::move(request), next);
        }
    }

private:
    const pcscf::ToldMessages& told_;
    std::mutex mutex_;
    ims_sip::Endpoint* gm_ = nullptr;
    ims_sip::Endpoint* mw_ = nullptr;
};

} // namespace

int main() {
    sbi_core::init_logging("pcscf");
    sbi_core::init_tracing("pcscf");

    const auto config = nf_config::load("pcscf", CONFIG_DIR);
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "PCSCF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "PCSCF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "pcscf",
        nf_config::require<std::string>(config, "advertised_ipv4", "PCSCF_ADVERTISED_IPV4"),
        nrf_base);
    // A security association names the exact address, so 0.0.0.0 does not do.
    auto gm_address = nf_config::require<std::string>(config, "gm_address", "PCSCF_GM_ADDRESS");
    if (gm_address == "auto") {
        gm_address = profile_ipv4;
    }
    const auto sbi_bind = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto sbi_port = nf_config::require<std::uint16_t>(config, "port", "PCSCF_PORT");
    const pcscf::PolicyConfig policy_config{
        .bsf_base = nf_config::require<std::string>(config, "bsf_base_url", "PCSCF_BSF_BASE_URL"),
        .dnn = nf_config::require<std::string>(config, "ims_dnn"),
        .callback_base =
            nf_config::require<std::string>(config, "self_base_url", "PCSCF_SELF_BASE_URL") +
            kPolicyCallback,
        .workers = nf_config::require<std::size_t>(config, "policy_worker_threads"),
        .max_sessions = nf_config::require<std::size_t>(config, "max_dialogs"),
        .call_without_qos = nf_config::require<bool>(config, "call_without_qos")};
    if (policy_config.workers == 0) {
        nf_config::fatal("pcscf: policy_worker_threads must not be 0");
    }
    const auto gm_port = nf_config::require<std::uint16_t>(config, "gm_port", "PCSCF_GM_PORT");
    const auto server_port = nf_config::require<std::uint16_t>(config, "gm_protected_server_port");
    const auto client_ports =
        nf_config::require<std::vector<std::uint16_t>>(config, "gm_protected_client_ports");
    if (client_ports.size() < 3 || client_ports.size() > 6) {
        // A set in use, its successor and a challenge; TS 33.203 7.1 allows six SAs per direction.
        nf_config::fatal("pcscf: gm_protected_client_ports needs 3 to 6 ports");
    }
    const auto trusted = sip_trusted_networks(config);
    pcscf::RegisterConfig register_config{
        .protected_port = server_port,
        .core_uri =
            sip_uri(nf_config::require<std::string>(config, "sip_core_uri", "PCSCF_SIP_CORE_URI")),
        .visited_network = nf_config::require<std::string>(config, "visited_network_id"),
        .network = nf_config::require<std::string>(config, "network_ioi"),
        .icscfs = sip_uris(config, "icscfs"),
        .algorithms = algorithms(config),
        .response_timeout = std::chrono::milliseconds(
            nf_config::require<std::uint32_t>(config, "icscf_response_timeout_ms")),
        .max_transactions = nf_config::require<std::size_t>(config, "sip_max_transactions")};

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("pcscf");
    auto answered = meter->CreateUInt64Counter(
        "pcscf_sip_requests_total", "SIP requests answered, by method and final status code");
    auto registered = meter->CreateInt64UpDownCounter(
        "pcscf_registrations", "UEs with a registration through this P-CSCF");
    auto protected_sets = meter->CreateInt64UpDownCounter(
        "pcscf_security_association_sets", "Sets of IPsec security associations towards UEs");

    auto dialogs = meter->CreateInt64UpDownCounter(
        "pcscf_dialogs", "SIP dialogs (calls and subscriptions) with a UE");

    auto policy_requests = meter->CreateUInt64Counter(
        "pcscf_policy_requests_total",
        "Requests to the BSF and the PCF for the QoS of calls, by operation and status (0: none)");
    auto policy_sessions = meter->CreateInt64UpDownCounter(
        "pcscf_policy_sessions", "Calls with an application session at a PCF");
    auto policy_releases = meter->CreateUInt64Counter(
        "pcscf_calls_released_total", "Calls ended here because their QoS was refused or lost");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("pcscf: starting, nfInstanceId={}", instance_id);

    const auto ipsec = make_ipsec(nf_config::require<std::string>(config, "ipsec", "PCSCF_IPSEC"),
                                  gm_address,
                                  client_ports,
                                  server_port);
    pcscf::Associations associations(
        {.own_ip = gm_address,
         .server_port = server_port,
         .client_ports = client_ports,
         .algorithms = register_config.algorithms,
         .challenge_life = std::chrono::seconds(
             nf_config::require<std::uint32_t>(config, "reg_await_auth_seconds")),
         .max_sets = nf_config::require<std::size_t>(config, "max_security_association_sets")},
        *ipsec);
    // The server is there before the SIP: its messages ask it for the rules (ADR-1047).
    boost::asio::io_context ioc;
    http2::Server server(ioc, sbi_bind, sbi_port, pcscf_tls());
    server.set_nf_instance_id(instance_id);
    server.add_told_protocol({"SIP", ims_sip::unknown_parameter});
    const pcscf::ToldMessages told([&server] { return server.told_parameters(); },
                                   [&associations](const std::string& ip, std::uint16_t port) {
                                       return associations.user(ip, port);
                                   });
    EndpointSender sender(told);
    const pcscf::CallConfig call_config{.protected_address = gm_address,
                                        .protected_port = server_port,
                                        .core_uri = register_config.core_uri,
                                        .network = register_config.network,
                                        .max_transactions = register_config.max_transactions,
                                        .max_dialogs =
                                            nf_config::require<std::size_t>(config, "max_dialogs")};
    const pcscf::RegWatchConfig watch_config{.core_uri = register_config.core_uri,
                                             .network = register_config.network,
                                             .icscfs = register_config.icscfs};
    const auto count = [&](const std::string& method, int code) {
        answered->Add(1, {{"method", method}, {"code", std::to_string(code)}});
    };
    pcscf::RegisterProxy proxy(std::move(register_config), associations, sender, count);
    pcscf::CallProxy calls(call_config, proxy, sender, count);
    pcscf::PolicyClient policy(
        policy_config,
        pcscf_tls(),
        [&](const std::string& call, const pcscf::PolicyClient::Loss& loss) {
            if (calls.release(call, loss.cause, loss.ue_reachable)) {
                policy_releases->Add(1, {{"cause", loss.cause}});
            }
        },
        [&](const char* operation, long status) {
            policy_requests->Add(1, {{"operation", operation}, {"status", std::to_string(status)}});
        });
    calls.use(policy);
    pcscf::RegWatch watch(watch_config, proxy, sender);
    proxy.on_registered(
        [&](const std::string& impi,
            const pcscf::Registration& registration,
            std::chrono::seconds life) { watch.registered(impi, registration, life); });

    std::latch endpoints_ready(1);
    ims_sip::Endpoint mw(
        ims_sip::EndpointConfig{.name = "pcscf-mw",
                                .address = nf_config::require<std::string>(
                                    config, "sip_core_bind_address", "PCSCF_SIP_CORE_BIND_ADDRESS"),
                                .port = nf_config::require<std::uint16_t>(
                                    config, "sip_core_port", "PCSCF_SIP_CORE_PORT")},
        [&](std::unique_ptr<resip::SipMessage> message) {
            endpoints_ready.wait();
            if (message->isResponse()) {
                if (!calls.response_from_core(*message) && !watch.response(*message)) {
                    proxy.from_core(*message);
                }
                return;
            }
            const bool from_trusted = trusted.sent(*message);
            if (from_trusted && message->method() == resip::NOTIFY && watch.notify(*message)) {
                return;
            }
            calls.from_core(std::move(message), from_trusted);
        });
    ims_sip::Endpoint gm(
        ims_sip::EndpointConfig{.name = "pcscf-gm",
                                .address = gm_address,
                                .port = gm_port,
                                .protected_ports = ims_sip::ProtectedPorts{
                                    .server = server_port,
                                    .clients = client_ports,
                                    .client_for =
                                        [&](const std::string& ip, std::uint16_t port) {
                                            return associations.client_port(ip, port);
                                        },
                                    .client_towards =
                                        [&](const std::string& ip, std::uint16_t port) {
                                            return associations.client_port_towards(ip, port);
                                        }}},
        [&](std::unique_ptr<resip::SipMessage> message) {
            endpoints_ready.wait();
            told.from_ue(*message);
            if (message->isRequest() && message->method() == resip::REGISTER) {
                proxy.from_ue(std::move(message));
            } else {
                calls.from_ue(std::move(message));
            }
        });
    sender.attach(&gm, &mw);
    endpoints_ready.count_down();

    std::jthread timers([&](const std::stop_token& stop) {
        std::int64_t shown_registrations = 0;
        std::int64_t shown_sets = 0;
        std::int64_t shown_dialogs = 0;
        std::int64_t shown_policy = 0;
        const auto show = [](auto& counter, std::int64_t& shown, std::size_t now) {
            const auto value = static_cast<std::int64_t>(now);
            if (value != shown) {
                counter->Add(value - shown);
                shown = value;
            }
        };
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(200))) {
            proxy.tick();
            calls.tick();
            watch.tick();
            show(dialogs, shown_dialogs, calls.dialogs());
            show(policy_sessions, shown_policy, policy.sessions());
            show(registered, shown_registrations, proxy.registrations());
            show(protected_sets, shown_sets, proxy.security_associations());
        }
    });

    // terminationRequest of Npcf_PolicyAuthorization. A notification carries no access token
    // (TS 33.501 13.4.1.0); mutual TLS authenticates the PCF, and the call's name is not guessable.
    server.add_route(
        "POST",
        std::string(kPolicyCallback) + "/{call}/terminate",
        [&](const http2::Request& req) {
            http2::Response response;
            const auto info =
                http2::parse_json_body<sbi_gen::TerminationInfo_Npcf_PolicyAuthorization>(req,
                                                                                          response);
            if (!info) {
                return response;
            }
            if (!policy.terminated(req.path_params.at("call"), info->termCause.value)) {
                return http2::problem_response(
                    404, "Not Found", "No such call", "RESOURCE_CONTEXT_NOT_FOUND");
            }
            response.status = 204;
            return response;
        },
        http2::RouteAuth::None);

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "PCSCF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30}};
    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("pcscf: SIP ready");
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    sbi_core::run_multi_threaded(ioc);
    nrf_lifecycle.request_stop();
    timers.request_stop();
    timers.join();
    sender.attach(nullptr, nullptr);
    return 0;
}
