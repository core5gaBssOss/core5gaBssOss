// nfs/icscf: I-CSCF (ADR-0825), the entry of the home IMS: routes a REGISTER and an incoming call
// to the user's S-CSCF, which it learns from the HSS or selects.
//
// Stage 2: TS 23.228 V19.8.0 5.2.2, 5.7 and Annex AA (the HSS over SBI). Stage 3: TS 24.229
// V19.7.0 5.3 for SIP (proxy.hpp, with the list of what is not built), TS 29.228 V19.2.0 6.7 for
// the selection (scscf_selector.hpp), TS 29.562 V19.6.0 for the HSS (hss_client.hpp) with
// TS29562_Nhss_{imsUECM,imsSDM}.yaml (specs/5G_APIs-REL-19, commit bca84b6), DTOs generated into
// sbi_gen.
//
// Listening points: SIP over UDP and TCP (Mw). It offers no SBI service; it registers with the NRF
// as NFType ICSCF, which also makes its access tokens possible.
//
// DISCLOSED, not hidden:
//   * Mw runs without TLS or IPsec of its own: TS 33.210 protects it between networks. The trust
//     domain is the addresses of `sip_trusted_networks`.
//   * The HSS (`hss_base_url`) and the S-CSCFs (`scscfs`) are configured, not discovered at the NRF
//     (TS 23.228 AA.3.2). An S-CSCF name from the HSS that is not configured goes to the DNS.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <latch>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "hss_client.hpp"
#include "ims_sip/endpoint.hpp"
#include "ims_sip/identity.hpp"
#include "ims_sip/trusted_networks.hpp"
#include "mns_core/live.hpp"
#include "nf_config/nf_config.hpp"
#include "proxy.hpp"
#include "scscf_selector.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/icscf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/icscf/CMakeLists.txt)"
#endif

http2::TlsConfig icscf_tls() {
    return http2::TlsConfig{
        .cert_path = CERTS_DIR "/icscf/cert.pem",
        .key_path = CERTS_DIR "/icscf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

// Runs on its own std::jthread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    http2::Client http_client(icscf_tls());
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
                                          .log_name = "icscf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!stop.stop_requested()) {
        if (sbi_core::nrf::register_instance(http_client, reg)) {
            spdlog::info("icscf: registered with NRF");
            break;
        }
        spdlog::warn("icscf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(
        http_client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

// These throw for a value that cannot be used.
ims_sip::TrustedNetworks sip_trusted_networks(const json& config) {
    try {
        return ims_sip::TrustedNetworks(
            nf_config::require<std::vector<std::string>>(config, "sip_trusted_networks"));
    } catch (const std::invalid_argument& error) {
        throw std::invalid_argument(std::string("sip_trusted_networks: ") + error.what());
    }
}

std::string sip_uri(const std::string& uri) {
    if (!ims_sip::valid_sip_uri(uri)) {
        throw std::invalid_argument("not a SIP URI: " + uri);
    }
    return uri;
}

std::vector<icscf::Scscf> scscfs(const json& config) {
    std::vector<icscf::Scscf> out;
    for (const auto& entry : nf_config::require<json>(config, "scscfs")) {
        out.push_back(
            {.server_name = sip_uri(nf_config::require<std::string>(entry, "server_name")),
             .next_hop = sip_uri(nf_config::require<std::string>(entry, "sip_uri")),
             .capabilities = nf_config::require<std::set<std::int64_t>>(entry, "capabilities")});
    }
    return out;
}

class EndpointSender : public icscf::SipSender {
public:
    void attach(ims_sip::Endpoint& endpoint) { endpoint_ = &endpoint; }
    void send(std::unique_ptr<resip::SipMessage> message) override {
        endpoint_->send(std::move(message));
    }
    void send_to(std::unique_ptr<resip::SipMessage> message, const resip::Uri& next) override {
        endpoint_->send_to(std::move(message), next);
    }
    void cancel(const resip::Data& transaction_id) override { endpoint_->cancel(transaction_id); }

private:
    ims_sip::Endpoint* endpoint_ = nullptr;
};

int run();

} // namespace

int main() {
    try {
        return run();
    } catch (const std::exception& error) {
        nf_config::fatal(std::string("icscf: ") + error.what());
    }
}

namespace {

int run() {
    sbi_core::init_logging("icscf");
    sbi_core::init_tracing("icscf");

    const auto config = nf_config::load("icscf", CONFIG_DIR);
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "ICSCF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "ICSCF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "icscf",
        nf_config::require<std::string>(config, "advertised_ipv4", "ICSCF_ADVERTISED_IPV4"),
        nrf_base);
    const auto workers = nf_config::require<std::size_t>(config, "hss_worker_threads");
    const auto max_pending = nf_config::require<std::size_t>(config, "hss_max_pending_queries");
    if (workers == 0 || max_pending == 0) {
        nf_config::fatal("icscf: hss_worker_threads and hss_max_pending_queries must not be 0");
    }
    mns::Live trusted(sip_trusted_networks(config));
    icscf::ScscfSelector selector(scscfs(config));
    icscf::ProxyConfig proxy_config{
        .own_uris = nf_config::require<std::vector<std::string>>(config, "sip_own_uris"),
        .response_timeout = std::chrono::milliseconds(nf_config::require<std::uint32_t>(
            config, "scscf_response_timeout_ms", "ICSCF_SCSCF_RESPONSE_TIMEOUT_MS")),
        .max_transactions = nf_config::require<std::size_t>(config, "sip_max_transactions")};
    for (const auto& uri : proxy_config.own_uris) {
        sip_uri(uri);
    }

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("icscf");
    auto answered = meter->CreateUInt64Counter(
        "icscf_sip_requests_total", "SIP requests answered, by method and final status code");
    auto reselected = meter->CreateUInt64Counter(
        "icscf_scscf_reselection_total", "S-CSCFs given up for a request, with another one sought");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("icscf: starting, nfInstanceId={}", instance_id);

    icscf::SbiHss hss(
        icscf_tls(), nf_config::require<std::string>(config, "hss_base_url", "ICSCF_HSS_BASE_URL"));
    boost::asio::thread_pool pool(workers);
    std::atomic<std::size_t> waiting{0};
    EndpointSender sender;
    icscf::Proxy proxy(
        std::move(proxy_config),
        selector,
        hss,
        sender,
        [&](icscf::Proxy::Job job) {
            if (waiting.fetch_add(1) >= max_pending) {
                waiting.fetch_sub(1);
                return false;
            }
            boost::asio::post(pool, [&waiting, job = std::move(job)] {
                try {
                    job();
                } catch (const std::exception& error) {
                    spdlog::error("icscf: routing failed: {}", error.what());
                }
                waiting.fetch_sub(1);
            });
            return true;
        },
        [&](const std::string& method, int code) {
            answered->Add(1, {{"method", method}, {"code", std::to_string(code)}});
        });

    std::latch endpoint_ready(1);
    ims_sip::Endpoint endpoint(
        ims_sip::EndpointConfig{
            .name = "icscf-mw",
            .address = nf_config::require<std::string>(
                config, "sip_bind_address", "ICSCF_SIP_BIND_ADDRESS"),
            .port = nf_config::require<std::uint16_t>(config, "sip_port", "ICSCF_SIP_PORT")},
        [&](std::unique_ptr<resip::SipMessage> message) {
            endpoint_ready.wait();
            const bool from_trusted = trusted.now()->sent(*message);
            proxy.receive(std::move(message), from_trusted);
        });
    sender.attach(endpoint);
    endpoint_ready.count_down();

    std::jthread timers([&](const std::stop_token& stop) {
        std::size_t reported = 0;
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            proxy.tick();
            if (const auto total = proxy.reselections(); total != reported) {
                reselected->Add(total - reported);
                reported = total;
            }
        }
    });

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "ICSCF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30}};
    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const auto live_servers =
        nf_config::on_change({"scscfs", "sip_trusted_networks"}, [&](const json& settings) {
            auto servers = scscfs(settings);
            trusted.set(sip_trusted_networks(settings));
            selector.set(std::move(servers));
            spdlog::info("icscf: the S-CSCFs and the trusted networks are new");
        });
    spdlog::info("icscf: SIP ready");
    boost::asio::io_context ioc;
    const auto work = boost::asio::make_work_guard(ioc); // runs until SIGTERM
    sbi_core::run_multi_threaded(ioc);
    nrf_lifecycle.request_stop();
    timers.request_stop();
    timers.join();
    pool.stop(); // queries not started are dropped; a UE retransmits
    pool.join();
    return 0;
}

} // namespace
