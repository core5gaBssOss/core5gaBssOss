// nfs/mmsc: the MMSC, the MMS Node of TS 32.270 (ADR-0926), reference point N100.
//
// Phones: MM1 over HTTP/1.1, OMA-TS-MMS_ENC-V1_3-20110913-A and OMA-TS-MMS_CTR-V1_3-20110913-A
// (mm1_listener.hpp, pdu.hpp). Charging: TS 32.270 V19.0.0 clauses 5.4 and 6.4,
// specs/5G_APIs-REL-19/TS32291_Nchf_ConvergedCharging.yaml (consumed; service.hpp, charging.hpp).
// Subscribers: TS29521_Nbsf_Management.yaml and TS29503_Nudm_SDM.yaml (consumed; directory.hpp).
// 5G_APIs commit bca84b60a37773133bcae97e5c6c0d10a93b47b6.
//
// It offers no SBI service. At the NRF it is an AF: TS 29.510 has no NFType for an MMS Node.
// What is not built is listed in service.hpp and charging.hpp.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <csignal>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>

#include "directory.hpp"
#include "mm1_listener.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/pg_pool.hpp"
#include "service.hpp"
#include "store.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

http2::TlsConfig mmsc_tls() {
    return {.cert_path = CERTS_DIR "/mmsc/cert.pem",
            .key_path = CERTS_DIR "/mmsc/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt"};
}

void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/mmsc/cert.pem",
        .key_path = CERTS_DIR "/mmsc/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client http_client(std::move(client_tls));

    for (int attempt = 0; attempt < 300; ++attempt) {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = nrf_base + "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000000";
        if (http_client.send(probe).has_value()) {
            break;
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            return;
        }
    }

    // ADR-0499 phase 3: every client of this NF sends each API's token from here on; until the
    // NRF issues one (after NFRegister, TS 33.501 13.4.1.1.2) requests go without.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "AF"},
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
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("mmsc: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("mmsc: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .profile = profile,
                                   .log_name = "mmsc",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

int main() {
    sbi_core::init_logging("mmsc");
    sbi_core::init_tracing("mmsc");
    const auto config = nf_config::load("mmsc", CONFIG_DIR);
    const auto seconds = [](const json& from, const char* name) {
        const auto value = nf_config::require<std::int64_t>(from, name);
        if (value < 1) {
            throw std::invalid_argument(std::string(name) + " must be 1 or more");
        }
        return std::chrono::seconds(value);
    };
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MMSC_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "mmsc",
        nf_config::require<std::string>(config, "advertised_ipv4", "MMSC_ADVERTISED_IPV4"),
        nrf_base);
    const auto& ch = config.at("mms_charging");
    const auto mode = nf_config::require<std::string>(ch, "retrieval_mode");
    const auto retrieval_mode = event_charging::parse_mode(mode);
    if (!retrieval_mode) {
        nf_config::fatal("mmsc: mms_charging.retrieval_mode must be ECUR, IEC or PEC, not \"" +
                         mode + "\"");
    }
    const auto read_rules = [&](const json& config) {
        const auto most_content = nf_config::require<std::size_t>(config, "max_content_octets");
        return mmsc::Rules{
            .message_id_domain = nf_config::require<std::string>(config, "message_id_domain"),
            .rating_group = nf_config::require<std::int64_t>(ch, "rating_group"),
            .retrieval_mode = *retrieval_mode,
            .max_recipients = nf_config::require<std::size_t>(config, "max_recipients"),
            .max_content_octets = most_content,
            .default_validity = seconds(config, "default_validity_seconds"),
            .max_validity = seconds(config, "max_validity_seconds"),
            .acknowledge_time = seconds(config, "acknowledge_seconds")};
    };
    const auto rules = [&] {
        try {
            return read_rules(config);
        } catch (const std::exception& e) {
            nf_config::fatal(std::string("mmsc: ") + e.what());
        }
    }();

    sbi_core::init_metrics(metrics_bind_address);
    auto requests = sbi_core::get_meter("mmsc")->CreateUInt64Counter(
        "mmsc_requests_total", "Submissions and retrievals of phones by result");

    // Before any thread starts, so that every thread leaves these signals to sigwait below.
    sigset_t stop_signals;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &stop_signals, nullptr);

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("mmsc: starting, nfInstanceId={}", instance_id);

    nf_config::PgPool pool(
        nf_config::require<std::string>(config, "database_url", "MMSC_DATABASE_URL"),
        nf_config::require<std::size_t>(config, "db_pool_size"));
    mmsc::Store store(pool);
    store.ensure_schema(); // fail fast: an MMSC that cannot store must not take messages

    const auto timeout = std::chrono::milliseconds(nf_config::require<int>(config, "timeout_ms"));
    mmsc::SbiDirectory directory({.bsf_base_url = nf_config::require<std::string>(
                                      config, "bsf_base_url", "MMSC_BSF_BASE_URL"),
                                  .udm_base_url = nf_config::require<std::string>(
                                      config, "udm_base_url", "MMSC_UDM_BASE_URL"),
                                  .dnn = nf_config::require<std::string>(config, "dnn"),
                                  .timeout = timeout},
                                 mmsc_tls());
    event_charging::Policy policy;
    policy.log_name = "mmsc";
    policy.what = "MMS";
    policy.chf_base_url = nf_config::require<std::string>(ch, "chf_base_url", "MMSC_CHF_BASE_URL");
    policy.continue_on_chf_failure = nf_config::require<bool>(ch, "continue_on_chf_failure");
    policy.timeout = timeout;
    policy.spool_dir =
        nf_config::optional<std::string>(ch, "spool_dir", "MMSC_CHARGING_SPOOL_DIR").value_or("");
    if (policy.spool_dir.empty()) {
        spdlog::warn("mmsc: no mms_charging.spool_dir -- outcomes the CHF has not taken are lost "
                     "at a restart");
    }
    event_charging::Client charging(policy,
                                    {.node_functionality = "MMS_Node",
                                     .instance_id = instance_id,
                                     .plmn_id = config.value("plmn_id", json{})},
                                    mmsc_tls());
    mmsc::Service service(
        rules, store, directory, charging, [&](const char* what, const char* result) {
            requests->Add(1, {{"request", what}, {"result", result}});
        });

    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4);
    const std::jthread housekeeping([&](const std::stop_token& stop) {
        for (int round = 0; sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1));
             ++round) {
            service.sweep(mmsc::Service::Clock::now());
            if (round % 60 == 0) {
                try {
                    store.purge(std::chrono::minutes(5));
                } catch (const std::exception& e) {
                    spdlog::warn("mmsc: old messages are not removed: {}", e.what());
                }
            }
        }
    });
    const auto address = nf_config::require<std::string>(config, "mm1_bind_address");
    const mmsc::Mm1Listener listener(
        {.address = address,
         .port = nf_config::require<unsigned short>(config, "mm1_port"),
         .threads = nf_config::require<std::size_t>(config, "mm1_threads"),
         .most_connections = nf_config::require<std::size_t>(config, "mm1_max_connections"),
         // The headers of a PDU come on top of its content.
         .largest_body = rules.max_content_octets + 16 * 1024},
        service);
    spdlog::info("mmsc: MM1 at http://{}:{}, metrics at http://{}/metrics",
                 address,
                 listener.port(),
                 metrics_bind_address);
    const auto live_rules =
        nf_config::on_change({"message_id_domain",
                              "max_recipients",
                              "max_content_octets",
                              "default_validity_seconds",
                              "max_validity_seconds",
                              "acknowledge_seconds"},
                             [&](const json& settings) {
                                 auto next = read_rules(settings);
                                 if (next.max_content_octets > rules.max_content_octets) {
                                     throw nf_config::LiveSettings::NeedsRestart(
                                         "MM1 was opened for messages of at most " +
                                         std::to_string(rules.max_content_octets) + " octets");
                                 }
                                 service.set(std::move(next));
                                 spdlog::info("mmsc: the limits of messages are new");
                             });
    int signal = 0;
    sigwait(&stop_signals, &signal);
    spdlog::info("mmsc: signal {}, stopping", signal);
    return 0;
}
