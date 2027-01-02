// nfs/imsgwf: IMS-GWF. Online charging of IMS calls towards the CHF, over Diameter Ro or over
// Nchf (N45, ADR-0904; setting `charging_interface`), as a SIP
// application server that the S-CSCF reaches over ISC with the served user's initial filter
// criteria (ADR-0841, ADR-0840).
//
// Stage 2: TS 32.240, TS 32.260 V19.3.0 4.3 (the IMS-GWF as CTF), 5.3.2.2 (SCUR) and 5.3.2.3
// (service termination); TS 23.218 5.2 (an AS on ISC). Stage 3: TS 32.299 V19.0.0 (Ro, IMS-
// Information with Node-Functionality AS: 7.2.113 has no IMS-GWF value, user decision 2026-12-21),
// RFC 4006 (Credit-Control), RFC 6733 (base); TS 24.229 V19.7.0 5.7 (an AS acting as a proxy);
// TS 29.562 V19.6.0 Nhss_imsSDM for the user's IMSI (TS29562_Nhss_imsSDM.yaml,
// specs/5G_APIs-REL-19, commit bca84b6). It registers with the NRF as NFType IMS_AS
// (TS29510_Nnrf_NFManagement.yaml).
//
// Listening points: SIP over UDP and TCP (ISC, from the S-CSCF); a Diameter client towards the
// CHF; no SBI server of its own (no service the NRF could list).
//
// DISCLOSED, not hidden (gateway.hpp, ro_client.hpp and identities.hpp have their own lists):
//   * ISC runs without TLS or IPsec of its own, like Mw: requests from outside
//     `sip_trusted_networks` are refused with 403.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <latch>
#include <memory>
#include <resip/stack/Helper.hxx>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>

#include "gateway.hpp"
#include "identities.hpp"
#include "ims_sip/endpoint.hpp"
#include "ims_sip/identity.hpp"
#include "ims_sip/trusted_networks.hpp"
#include "mns_core/live.hpp"
#include "nchf_client.hpp"
#include "nf_config/nf_config.hpp"
#include "ro_client.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/imsgwf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/imsgwf/CMakeLists.txt)"
#endif

http2::TlsConfig imsgwf_tls() {
    return http2::TlsConfig{
        .cert_path = CERTS_DIR "/imsgwf/cert.pem",
        .key_path = CERTS_DIR "/imsgwf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

// Runs on its own std::jthread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    http2::Client http_client(imsgwf_tls());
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
                                          .log_name = "imsgwf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!stop.stop_requested()) {
        if (sbi_core::nrf::register_instance(http_client, reg)) {
            spdlog::info("imsgwf: registered with NRF");
            break;
        }
        spdlog::warn("imsgwf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(
        http_client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

class EndpointSender : public imsgwf::GatewaySip {
public:
    explicit EndpointSender(std::function<ims_sip::Endpoint&()> endpoint)
        : endpoint_(std::move(endpoint)) {}
    void send(Message message) override { endpoint_().send(std::move(message)); }
    void cancel(const resip::Data& branch, const resip::Tokens* reasons) override {
        endpoint_().cancel(branch, reasons);
    }

private:
    std::function<ims_sip::Endpoint&()> endpoint_;
};

// These throw for a value that cannot be used.
ims_sip::TrustedNetworks sip_trusted_networks(const json& config) {
    try {
        return ims_sip::TrustedNetworks(
            nf_config::require<std::vector<std::string>>(config, "sip_trusted_networks"));
    } catch (const std::invalid_argument& error) {
        throw std::invalid_argument(std::string("sip_trusted_networks: ") + error.what());
    }
}

imsgwf::GatewayConfig read_gateway(const json& config) {
    imsgwf::GatewayConfig out{
        .route_uri =
            nf_config::require<std::string>(config, "sip_route_uri", "IMSGWF_SIP_ROUTE_URI"),
        .diameter_identity = nf_config::require<std::string>(config, "diameter_origin_host"),
        .rating_group = nf_config::require<std::uint32_t>(config, "rating_group"),
        .requested_seconds = nf_config::require<std::uint32_t>(config, "requested_seconds"),
        .reauthorise_before = std::chrono::seconds(
            nf_config::require<std::uint32_t>(config, "reauthorise_before_seconds")),
        .charge_terminating = nf_config::require<bool>(config, "charge_terminating"),
        .continue_uncharged = nf_config::require<bool>(config, "continue_uncharged"),
        .max_calls = nf_config::require<std::size_t>(config, "max_calls"),
        .max_transactions = nf_config::require<std::size_t>(config, "sip_max_transactions")};
    if (!ims_sip::valid_sip_uri(out.route_uri)) {
        throw std::invalid_argument("sip_route_uri is not a SIP URI");
    }
    return out;
}

std::uint32_t ipv4_host_order(const std::string& address) {
    in_addr out{};
    if (::inet_pton(AF_INET, address.c_str(), &out) != 1) {
        nf_config::fatal("imsgwf: advertised_ipv4 is not an IPv4 address: " + address);
    }
    return ntohl(out.s_addr);
}

int run();

} // namespace

int main() {
    try {
        return run();
    } catch (const std::exception& error) {
        nf_config::fatal(std::string("imsgwf: ") + error.what());
    }
}

namespace {

int run() {
    std::signal(SIGPIPE, SIG_IGN); // a CHF that goes away is a lost connection, not an exit
    sbi_core::init_logging("imsgwf");
    sbi_core::init_tracing("imsgwf");

    const auto config = nf_config::load("imsgwf", CONFIG_DIR);
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "IMSGWF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "IMSGWF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "imsgwf",
        nf_config::require<std::string>(config, "advertised_ipv4", "IMSGWF_ADVERTISED_IPV4"),
        nrf_base);
    const auto workers = nf_config::require<std::size_t>(config, "sip_worker_threads");
    const auto max_pending = nf_config::require<std::size_t>(config, "sip_max_pending_requests");
    if (workers == 0 || max_pending == 0) {
        nf_config::fatal("imsgwf: sip_worker_threads and sip_max_pending_requests must not be 0");
    }
    mns::Live trusted(sip_trusted_networks(config));
    const auto origin_host = nf_config::require<std::string>(config, "diameter_origin_host");
    const auto gateway_config = read_gateway(config);

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("imsgwf");
    auto calls_gauge = meter->CreateInt64UpDownCounter("imsgwf_calls", "Calls charged now");
    auto refused = meter->CreateUInt64Counter(
        "imsgwf_calls_refused_total", "Calls refused 403: the CHF granted nothing, or no charging");
    auto released = meter->CreateUInt64Counter("imsgwf_calls_released_total",
                                               "Calls ended by the IMS-GWF: their units ran out");
    auto uncharged = meter->CreateUInt64Counter(
        "imsgwf_calls_uncharged_total",
        "Calls let through uncharged: 4011 from the CHF, or failure handling CONTINUE");
    auto shed = meter->CreateUInt64Counter(
        "imsgwf_sip_overload_total", "SIP requests answered 503: too many waiting for a worker");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("imsgwf: starting, nfInstanceId={}", instance_id);

    const auto chf_answer_within = std::chrono::milliseconds(
        nf_config::require<std::uint32_t>(config, "ro_answer_timeout_ms"));
    const auto interface =
        nf_config::require<std::string>(config, "charging_interface", "IMSGWF_CHARGING_INTERFACE");
    std::unique_ptr<imsgwf::Ro> charging;
    if (interface == "nchf") {
        charging = std::make_unique<imsgwf::NchfClient>(
            imsgwf_tls(),
            imsgwf::NchfClient::Config{.chf_base_url = nf_config::require<std::string>(
                                           config, "chf_base_url", "IMSGWF_CHF_BASE_URL"),
                                       .nf_instance_id = instance_id,
                                       .answer_within = chf_answer_within});
    } else if (interface == "ro") {
        charging = std::make_unique<imsgwf::RoClient>(imsgwf::RoClient::Config{
            .host = nf_config::require<std::string>(
                config, "chf_diameter_host", "IMSGWF_CHF_DIAMETER_HOST"),
            .port = nf_config::require<std::uint16_t>(
                config, "chf_diameter_port", "IMSGWF_CHF_DIAMETER_PORT"),
            .self = {.origin_host = origin_host,
                     .origin_realm =
                         nf_config::require<std::string>(config, "diameter_origin_realm"),
                     .destination_realm =
                         nf_config::require<std::string>(config, "diameter_destination_realm"),
                     .host_ipv4 = ipv4_host_order(profile_ipv4)},
            .answer_within = chf_answer_within,
            .watchdog = std::chrono::seconds(
                nf_config::require<std::uint32_t>(config, "diameter_watchdog_seconds"))});
    } else {
        nf_config::fatal("imsgwf: charging_interface must be \"ro\" or \"nchf\"");
    }
    imsgwf::HssIdentities identities(
        imsgwf_tls(),
        {.hss_base = nf_config::require<std::string>(config, "hss_base_url", "IMSGWF_HSS_BASE_URL"),
         .ttl = std::chrono::seconds(
             nf_config::require<std::uint32_t>(config, "identity_cache_seconds"))});

    std::latch endpoint_ready(1);
    std::unique_ptr<ims_sip::Endpoint> endpoint;
    // Handlers use this pointer: endpoint.reset() clears the unique_ptr before the endpoint's own
    // destructor has joined the thread they run on.
    ims_sip::Endpoint* sip = nullptr;
    EndpointSender sender([&]() -> ims_sip::Endpoint& {
        endpoint_ready.wait();
        return *sip;
    });
    imsgwf::Gateway gateway(gateway_config, *charging, identities, sender);

    // An initial INVITE waits for the HSS and the CHF, so requests leave the endpoint's thread.
    boost::asio::thread_pool pool(workers);
    std::atomic<std::size_t> waiting{0};
    const auto on_message = [&](std::unique_ptr<resip::SipMessage> message) {
        endpoint_ready.wait();
        if (message->isResponse()) {
            gateway.response(*message); // also the answers to BYEs of our own
            return;
        }
        if (!trusted.now()->sent(*message)) {
            if (message->method() != resip::ACK) {
                spdlog::warn("imsgwf: SIP request from outside sip_trusted_networks refused");
                sip->send(ims_sip::make_answer(*message, 403));
            }
            return;
        }
        if (waiting.fetch_add(1) >= max_pending) {
            waiting.fetch_sub(1);
            shed->Add(1);
            if (message->method() != resip::ACK) {
                sip->send(ims_sip::make_answer(*message, 503));
            }
            return;
        }
        boost::asio::post(pool, [&, request = std::shared_ptr(std::move(message))]() mutable {
            gateway.request(std::make_unique<resip::SipMessage>(*request));
            waiting.fetch_sub(1);
        });
    };
    endpoint = std::make_unique<ims_sip::Endpoint>(
        ims_sip::EndpointConfig{
            .name = "imsgwf-isc",
            .address = nf_config::require<std::string>(
                config, "sip_bind_address", "IMSGWF_SIP_BIND_ADDRESS"),
            .port = nf_config::require<std::uint16_t>(config, "sip_port", "IMSGWF_SIP_PORT")},
        on_message);
    sip = endpoint.get();
    endpoint_ready.count_down();

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "IMS_AS"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30}};
    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const auto live_settings = nf_config::on_change({"sip_trusted_networks",
                                                     "rating_group",
                                                     "requested_seconds",
                                                     "reauthorise_before_seconds",
                                                     "charge_terminating",
                                                     "continue_uncharged",
                                                     "max_calls"},
                                                    [&](const json& settings) {
                                                        auto next = read_gateway(settings);
                                                        trusted.set(sip_trusted_networks(settings));
                                                        gateway.set(std::move(next));
                                                        spdlog::info("imsgwf: the rules for calls "
                                                                     "are new");
                                                    });
    spdlog::info("imsgwf: SIP ready on {}", gateway_config.route_uri);

    imsgwf::Counts shown{};
    std::int64_t shown_calls = 0;
    static std::atomic<bool> stopping{false};
    std::signal(SIGTERM, [](int) { stopping = true; });
    std::signal(SIGINT, [](int) { stopping = true; });
    while (!stopping) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        gateway.tick();
        const auto now = gateway.counts();
        refused->Add(now.refused - shown.refused);
        released->Add(now.released - shown.released);
        uncharged->Add(now.uncharged - shown.uncharged);
        shown = now;
        if (const auto calls = static_cast<std::int64_t>(gateway.calls()); calls != shown_calls) {
            calls_gauge->Add(calls - shown_calls);
            shown_calls = calls;
        }
    }
    spdlog::info("imsgwf: stopping");
    nrf_lifecycle.request_stop();
    pool.stop();
    pool.join();
    endpoint.reset();
    return 0;
}

} // namespace
