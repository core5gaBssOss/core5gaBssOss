// nfs/eir: 5G-EIR (5G Equipment Identity Register), N5g-eir_EquipmentIdentityCheck service.
// Source: specs/5G_APIs-REL-19/TS29511_N5g-eir_EquipmentIdentityCheck.yaml (v1.4.0), commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6. This project's thirteenth NF, first Tier 2 NF built
// (CLAUDE.md's own Tier 2 scope list), continuing the continuous move-to-next-NF process
// (docs/DECISIONS.md ADR-0184) after the original Tier 1 "still not done"
// nssf/nef/scp/bsf list closed out (ADR-0183 through ADR-0186). Real, standardized directory/
// binary/config name `eir` (not `5g-eir`) chosen deliberately -- CMake target names and generated
// identifiers starting with a digit are a real, avoidable source of tooling friction, not a
// change to the real NF identity. Real, self-caught bug during live verification: `kNfType` was
// initially written as `"5G-EIR"` (hyphen), which NRF's own `known_nf_types()` correctly rejected
// with a real `400` -- the real TS 29.510 `NFType` enum value is `5G_EIR` (underscore), confirmed
// by direct read of the YAML, not assumed; fixed below.
//
// In scope, agreed with the user before implementation: this service's entire real operation
// surface is exactly 1 operation (confirmed by direct read of the 120-line YAML, not estimated) --
// unlike NEF/SCP/BSF/NSSF, this is a real, COMPLETE NF this turn, not a disclosed partial slice:
//   GET {apiRoot}/equipment-status  GetEquipmentStatus
//
// The YAML has no operation that writes an equipment's status, so the lists are the operator's
// table of devices (ADR-1112, devices.hpp) and, for what is not in it, the setting
// `equipment_lists` (ADR-0894). The AMF asks during the initial
// registration when its `equipment_check` is on (TS 23.502 4.2.2.2.2 step 12, N17).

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
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "TS29511_N5g-eir_EquipmentIdentityCheck.hpp"
#include "devices.hpp"
#include "equipment_lists.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/table_copy.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/eir/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/eir/CMakeLists.txt)"
#endif

// Real TS 29.510 Nnrf_NFManagement NFType enum value is "5G_EIR" (underscore) -- confirmed by
// direct read of specs/5G_APIs-REL-19/TS29510_Nnrf_NFManagement.yaml, NOT "5G-EIR" as this
// project's own NF name (nfType != display name; TS 29.511's own service name uses a hyphen,
// TS 29.510's own enum uses an underscore -- both real, not a typo either way).
constexpr const char* kNfType = "5G_EIR";
constexpr const char* kApiRoot = "/n5g-eir-eic/v1";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/ausf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019). The thread is a
// std::jthread that main() stops and joins before it returns, as the UDR's (ADR-0757): detached, it
// could still be inside OpenSSL while the exit handlers freed OpenSSL's locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& eir_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/eir/cert.pem",
        .key_path = CERTS_DIR "/eir/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", eir_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", eir_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    // Every service with routes here, with info.version of its YAML: others find this NF by them,
    // and the NRF grants a token only for a service in the list.
    for (const auto& [name, version, full] : {std::array{"n5g-eir-eic", "v1", "1.4.0"}}) {
        profile["nfServices"].push_back(
            sbi_core::nrf::service_entry(name, version, full, profile_ipv4, port));
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + eir_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("eir: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("eir: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = eir_instance_id,
                                   .profile = profile,
                                   .log_name = "eir",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

int main() {
    sbi_core::init_logging("eir");
    sbi_core::init_tracing("eir");

    // ADR-0077 (user-directed, mandatory, project-wide): no DB URL/connection/deployment
    // parameter may be a hardcoded literal default in source -- real values live in the
    // checked-in config/eir.json, with an env var override per key still available.
    const auto config = nf_config::load("eir", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "EIR_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "eir",
        nf_config::require<std::string>(config, "advertised_ipv4", "EIR_ADVERTISED_IPV4"),
        nrf_base);

    std::atomic<std::shared_ptr<const eir::EquipmentLists>> equipment;
    const auto take_lists = [&equipment](const json& settings) {
        auto lists = eir::EquipmentLists::parse(settings.value("equipment_lists", json::object()));
        if (!lists.has_value()) {
            throw std::runtime_error("equipment_lists: " + lists.error());
        }
        spdlog::info("eir: {} entries in the equipment lists", lists->size());
        equipment.store(std::make_shared<const eir::EquipmentLists>(std::move(*lists)));
    };
    try {
        take_lists(config);
    } catch (const std::exception& e) {
        spdlog::critical("eir: {}", e.what());
        return 1;
    }
    // ADR-1029: a phone is blocked without a restart.
    const auto live_lists = nf_config::on_change({"equipment_lists"}, take_lists);

    // ADR-1112: the devices that the operator enters on the console. Without a database there are
    // the lists above only.
    std::atomic<std::shared_ptr<const eir::Devices>> devices{
        std::make_shared<const eir::Devices>()};
    std::optional<nf_config::TableCopy> device_table;
    if (const auto database =
            nf_config::optional<std::string>(config, "database_url", "EIR_DATABASE_URL")
                .value_or("");
        !database.empty()) {
        device_table.emplace(
            database, "eir", "equipment", [&devices](const std::vector<json>& rows) {
                devices.store(std::make_shared<const eir::Devices>(rows));
            });
    }

    sbi_core::init_metrics(metrics_bind_address);

    const std::string eir_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("eir: starting, nfInstanceId={}", eir_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/eir/cert.pem",
        .key_path = CERTS_DIR "/eir/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    auto meter = sbi_core::get_meter("eir");
    auto get_status_counter = meter->CreateUInt64Counter("eir_get_equipment_status_total",
                                                         "Total GetEquipmentStatus calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service
    // (scope n5g-eir-eic) unless `oauth2_required` is false -- the EIR has no notification route.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "EIR_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = eir_instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));

    // P15 / P4.12 (ADR-0280): optional TPS ceiling from this NF's own config (`max_tps`,
    // `tps_burst`), overridable per deployment via SBI_MAX_TPS. Absent means unlimited, so this
    // changes nothing until an operator opts in.
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
        spdlog::info("TPS ceiling active: {} req/s sustained, burst {}",
                     tps_limit.sustained_tps,
                     tps_limit.burst > 0.0 ? tps_limit.burst : tps_limit.sustained_tps);
    }

    // --- N5g-eir_EquipmentIdentityCheck: equipment-status ---

    server.add_route(
        "GET",
        std::string(kApiRoot) + "/equipment-status",
        [&equipment, &devices, &device_table, &get_status_counter](
            const sbi_core::http2::Request& req) {
            auto pei_it = req.query_params.find("pei");
            if (pei_it == req.query_params.end()) {
                // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0633): invalidParams names the absent
                // required query parameter pei (TS29511_N5g-eir_EquipmentIdentityCheck.yaml), in
                // TS29571_CommonData.yaml's "query <name>" encoding.
                return sbi_core::http2::problem_response(400,
                                                         "Missing mandatory query parameter",
                                                         "pei is required",
                                                         "MANDATORY_QUERY_PARAM_MISSING",
                                                         {sbi_core::invalid_query_param("pei")});
            }
            get_status_counter->Add(1);

            // A prohibited phone must not get through because the table was not read yet.
            if (device_table && !device_table->ready()) {
                return sbi_core::http2::problem_response(503,
                                                         "Service Unavailable",
                                                         "the table of devices is not read yet",
                                                         "NF_CONGESTION");
            }
            const auto supi = req.query_params.find("supi");
            auto status = devices.load()->status_of(
                pei_it->second, supi == req.query_params.end() ? std::string() : supi->second);
            if (!status) {
                status = equipment.load()->status_of(pei_it->second);
            }
            if (!status.has_value()) {
                // TS 29.511 6.1.3.2.3.1 / table 6.1.5.3-1: equipment unknown to the EIR.
                return sbi_core::http2::problem_response(404,
                                                         "PEI Not Found",
                                                         "No equipment status for pei " +
                                                             pei_it->second,
                                                         "ERROR_EQUIPMENT_UNKNOWN");
            }

            sbi_gen::EirResponseData resp_body;
            resp_body.status.value = *status;
            return sbi_core::http2::Response::json(200, json(resp_body).dump());
        });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle, eir_instance_id, nrf_base, profile_ipv4, port);

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("eir: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("eir: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
