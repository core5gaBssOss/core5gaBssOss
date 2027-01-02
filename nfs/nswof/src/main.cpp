// NSWOF, the Non-Seamless WLAN Offload Function (ADR-0912): TS 23.501 V19.8.0 6.2.33, TS 33.501
// V19.7.0 annex S, TS 29.273 V19 4.1.2.5. A phone joins a WLAN with its SIM and without a 5G
// registration; its data then go to the internet from there, not through the 5G core. The access
// network speaks Diameter (SWa'), the AUSF Nausf_UEAuthentication (N60,
// specs/5G_APIs-REL-19/TS29509_Nausf_UEAuthentication.yaml, commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6). It offers no service itself.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address_v4.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "ausf_client.hpp"
#include "logins.hpp"
#include "nf_config/nf_config.hpp"
#include "swa_listener.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake"
#endif

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4) {
    sbi_core::http2::Client http_client({.cert_path = CERTS_DIR "/nswof/cert.pem",
                                         .key_path = CERTS_DIR "/nswof/key.pem",
                                         .ca_path = CERTS_DIR "/ca/ca.crt",
                                         .verify = {}});
    constexpr int kHeartbeatSeconds = 30;
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "NSWOF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        const auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("nswof: registered with NRF (HTTP {})", put_resp->status);
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("nswof: NRF registration attempt failed, retrying in 2s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(2))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .profile = profile,
                                   .log_name = "nswof",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// Throws for a value that cannot be used.
nswof::Logins::Config read_rules(const json& config) {
    nswof::Logins::Config out{
        .home = {},
        .login_time = std::chrono::seconds(nf_config::require<int>(config, "login_seconds")),
        .most_logins = nf_config::require<std::size_t>(config, "max_logins"),
        .session_seconds = nf_config::require<std::uint32_t>(config, "session_seconds")};
    for (const auto& plmn : nf_config::require<json>(config, "home_plmns")) {
        out.home.push_back(
            {.mcc = plmn.at("mcc").get<std::string>(), .mnc = plmn.at("mnc").get<std::string>()});
    }
    const auto digits = [](const std::string& text) {
        return text.find_first_not_of("0123456789") == std::string::npos;
    };
    if (out.home.empty() || std::ranges::any_of(out.home, [&](const nswof::Plmn& plmn) {
            return plmn.mcc.size() != 3 || plmn.mnc.size() < 2 || plmn.mnc.size() > 3 ||
                   !digits(plmn.mcc) || !digits(plmn.mnc);
        })) {
        throw std::invalid_argument("home_plmns needs an mcc of 3 and an mnc of 2 or 3 digits");
    }
    if (out.login_time < std::chrono::seconds(1) || out.most_logins < 1) {
        throw std::invalid_argument("login_seconds and max_logins must be 1 or more");
    }
    return out;
}

} // namespace

int main() {
    sbi_core::init_logging("nswof");
    sbi_core::init_tracing("nswof");
    const auto config = nf_config::load("nswof", CONFIG_DIR);
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "NSWOF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "NSWOF_NRF_BASE_URL");
    const auto ausf_base =
        nf_config::require<std::string>(config, "ausf_base_url", "NSWOF_AUSF_BASE_URL");
    const auto timeout = nf_config::require<int>(config, "timeout_ms");
    const auto watchdog = nf_config::require<int>(config, "watchdog_seconds");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "nswof",
        nf_config::require<std::string>(config, "advertised_ipv4", "NSWOF_ADVERTISED_IPV4"),
        nrf_base);

    nswof::SwaListener::Config swa;
    swa.address = nf_config::require<std::string>(config, "swa_bind_address");
    swa.port = nf_config::require<unsigned short>(config, "swa_port", "NSWOF_SWA_PORT");
    swa.self = {.host = nf_config::require<std::string>(config, "origin_host"),
                .realm = nf_config::require<std::string>(config, "origin_realm"),
                .ipv4 = boost::asio::ip::make_address_v4(profile_ipv4).to_uint()};
    swa.watchdog = std::chrono::seconds(watchdog);
    if (nf_config::require<bool>(config, "swa_tls")) {
        swa.tls = nswof::TlsFiles{.cert = CERTS_DIR "/nswof/cert.pem",
                                  .key = CERTS_DIR "/nswof/key.pem",
                                  .ca = CERTS_DIR "/ca/ca.crt"};
    }
    nswof::Logins::Config rules;
    try {
        rules = read_rules(config);
        swa.peers = nf_config::require<std::vector<std::string>>(config, "wlan_peers");
    } catch (const std::exception& e) {
        spdlog::critical("nswof: {}", e.what());
        return 1;
    }
    // RFC 3539 3.4.1: a watchdog of less than 6 seconds must not be used.
    if (timeout < 1 || watchdog < 6 || swa.self.host.empty() || swa.self.realm.empty()) {
        spdlog::critical("nswof: timeout_ms, watchdog_seconds, origin_host or origin_realm cannot "
                         "be used");
        return 1;
    }
    if (swa.peers.empty()) {
        spdlog::warn("nswof: wlan_peers is empty, no WLAN can connect");
    }

    sbi_core::init_metrics(metrics_bind_address);
    auto answers = sbi_core::get_meter("nswof")->CreateUInt64Counter(
        "nswof_eap_answers_total", "Answers to WLAN access networks, by Result-Code");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    const sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/nswof/cert.pem",
        .key_path = CERTS_DIR "/nswof/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::install_default_token_source(tls, nrf_base + "/oauth2/token", instance_id);
    nswof::SbiAusf ausf(ausf_base, std::chrono::milliseconds(timeout), tls);
    nswof::Logins logins(std::move(rules), ausf);

    boost::asio::io_context ioc; // only until the signal to stop: the listener has its own threads
    const auto work = boost::asio::make_work_guard(ioc);
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4);
    const auto where = swa.address + ":" + std::to_string(swa.port);
    try {
        nswof::SwaListener listener(
            std::move(swa), [&](const std::string& peer, const nswof::EapRequest& request) {
                auto answer = logins.handle(peer, request, nswof::Clock::now());
                answers->Add(1, {{"result", std::to_string(answer.result)}});
                return answer;
            });
        spdlog::info("nswof: listening for WLAN access networks on {}", where);
        const auto live_rules = nf_config::on_change(
            {"home_plmns", "login_seconds", "max_logins", "session_seconds", "wlan_peers"},
            [&](const json& settings) {
                auto next = read_rules(settings);
                listener.allow(settings.at("wlan_peers").get<std::vector<std::string>>());
                logins.set(std::move(next));
                spdlog::info("nswof: the networks and the limits are new");
            });
        sbi_core::run_multi_threaded(ioc);
    } catch (const std::exception& e) {
        spdlog::critical("nswof: cannot listen on {}: {}", where, e.what());
        return 1;
    }
    return 0;
}
