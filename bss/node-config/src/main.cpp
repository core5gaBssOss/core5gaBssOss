// node-config (ADR-1022): keeps the settings of every node in an etcd cluster, gives them to the
// node when it starts, and collects what the nodes report about themselves. Run several of it: it
// has no state of its own. Not a 3GPP NF: a project-owned interface, no NRF registration.
//
// It starts with its own file: it cannot ask itself.

#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/otel.hpp"

#include <boost/asio/io_context.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "function_tables.hpp"
#include "nf_config/nf_config.hpp"
#include "routes.hpp"
#include "settings_tables.hpp"

int main() {
    sbi_core::init_logging("node-config");
    const auto config = nf_config::load("node-config", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "NODE_CONFIG_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "NODE_CONFIG_METRICS_BIND_ADDRESS");
    const auto operators = nf_config::require<std::vector<std::string>>(config, "operators");
    sbi_core::init_tracing("node-config");
    sbi_core::init_metrics(metrics_bind_address);

    const sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/node-config/cert.pem",
        .key_path = CERTS_DIR "/node-config/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    // The store has a certificate authority of its own: no other program gets a connection.
    node_config::Etcd etcd(nf_config::require<std::vector<std::string>>(
                               config, "etcd_endpoints", "NODE_CONFIG_ETCD_ENDPOINTS"),
                           {.cert_path = CERTS_DIR "/node-config/etcd/cert.pem",
                            .key_path = CERTS_DIR "/node-config/etcd/key.pem",
                            .ca_path = CERTS_DIR "/node-config/etcd/ca.crt"});
    const auto ring = aka_crypto::KeyRing::from_file(CERTS_DIR "/node-config/settings-keys");
    // ADR-1053: empty: etcd alone keeps the settings, as before.
    const auto database = nf_config::optional<std::string>(
                              config, "settings_database_url", "NODE_CONFIG_SETTINGS_DATABASE_URL")
                              .value_or("");
    std::optional<node_config::SettingsTables> tables;
    if (!database.empty()) {
        tables.emplace(database, ring);
    }
    node_config::Nodes nodes(
        etcd,
        ring,
        [] {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        },
        tables ? &*tables : nullptr);
    // The cluster may still be starting. Every document must open with the key file.
    for (int left = 60;; --left) {
        try {
            (void)nodes.all();
            break;
        } catch (const node_config::StoreUnavailable& e) {
            if (left == 0) {
                nf_config::fatal(std::string("node-config: ") + e.what());
            }
            std::this_thread::sleep_for(std::chrono::seconds(1));
        } catch (const std::exception& e) {
            nf_config::fatal(std::string("node-config: ") + e.what());
        }
    }

    const std::jthread synchronizer([&nodes, on = tables.has_value()](const std::stop_token& stop) {
        bool good = true;
        while (on && !stop.stop_requested()) {
            try {
                nodes.synchronize();
                if (!good) {
                    spdlog::info("node-config: PostgreSQL and etcd are the same again");
                }
                good = true;
            } catch (const std::exception& e) {
                if (good) {
                    spdlog::error("node-config: the settings are not synchronized: {}", e.what());
                }
                good = false;
            }
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    });

    // ADR-1112: empty: there are no business tables, and the console says so.
    node_config::FunctionTables function_tables(
        nf_config::optional<std::string>(
            config, "function_tables_database_url", "NODE_CONFIG_FUNCTIONS_DATABASE_URL")
            .value_or(""));

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, tls);

    node_config::register_routes(server, nodes, operators);
    node_config::register_table_routes(server, function_tables, operators);
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("node-config: listening on https://{}:{} (TLS 1.3 + mTLS)", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
