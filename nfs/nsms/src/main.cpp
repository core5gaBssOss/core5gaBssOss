// Management of network slices (ADR-0936): allocation, change, release and feasibility, TS 28.531
// V19.2.0 5.1 and 7. Generated DTOs from specs/5G_APIs-REL-19/TS28531_NSProvMnS.yaml (V18.6.0),
// TS28532_ProvMnS.yaml (V19.2.0) and TS28541_SliceNrm.yaml (V19.4.0), commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6.
//
// No NF: it is not at the NRF and takes no access tokens. Who may use it is local policy by client
// certificate (TS 33.501 15.4).

#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <optional>
#include <set>
#include <string>

#include "end_to_end_slices.hpp"
#include "mns_core/names.hpp"
#include "mns_core/objects.hpp"
#include "mns_core/slice_producer.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake"
#endif

int main() {
    sbi_core::init_logging("nsms");
    sbi_core::init_tracing("nsms");
    const auto config = nf_config::load("nsms", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "NSMS_SELF_BASE_URL");
    sbi_core::init_metrics(nf_config::require<std::string>(config, "metrics_bind_address"));

    nsms::Settings settings;
    try {
        settings = nsms::parse_settings(config);
    } catch (const std::exception& e) {
        nf_config::fatal("nsms: " + std::string(e.what()));
    }
    const auto managers =
        nf_config::require<std::set<std::string>>(config, "manager_certificate_names");
    const auto seconds = [&](const char* key, int fallback, int most) {
        const auto value = config.value(key, fallback);
        if (value < 1 || value > most) {
            nf_config::fatal("nsms: " + std::string(key) + " has to be 1 to " +
                             std::to_string(most));
        }
        return std::chrono::seconds(value);
    };
    const mns::SliceProducer::Settings producer_settings{.again =
                                                             seconds("reapply_seconds", 30, 3600),
                                                         .soon = std::chrono::milliseconds(500),
                                                         .reservations = false};

    sbi_core::http2::Client client({.cert_path = CERTS_DIR "/nsms/cert.pem",
                                    .key_path = CERTS_DIR "/nsms/key.pem",
                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                    .verify = {}});
    const mns::Send send = [&client](const auto& request) { return client.send(request); };

    std::optional<nf_config::NfState> state;
    std::optional<mns::ObjectStore> store;
    std::optional<nsms::EndToEndSlices> slices;
    try {
        state.emplace(nf_config::state_valkey(config, "NSMS", "nsms"),
                      config.value("state_name", "nsms"));
        store.emplace(settings.base_dn, state->map("objects"), self_base, send);
        slices.emplace(settings, send, state->map("placed"));
    } catch (const std::exception& e) {
        nf_config::fatal("nsms: Valkey: " + std::string(e.what()));
    }
    mns::SliceProducer producer(mns::slice_names(), *store, *slices, producer_settings);

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc,
                                   bind_address,
                                   port,
                                   {.cert_path = CERTS_DIR "/nsms/cert.pem",
                                    .key_path = CERTS_DIR "/nsms/key.pem",
                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                    .verify = {}});
    if (const auto limit = sbi_core::read_tps_limit(config); limit.enabled()) {
        server.set_tps_limit(limit.sustained_tps, limit.burst);
    }
    mns::add_prov_routes(server, producer, managers, self_base);
    mns::add_profile_routes(
        server, producer, managers, self_base, "/NSProvMnS/v18/ServiceProfiles", "networkSliceDN");
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("nsms: {} with the core of {}, listening on https://{}:{}",
                 settings.base_dn,
                 settings.subnet_manager,
                 bind_address,
                 port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
