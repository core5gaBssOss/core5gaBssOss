// ADR-0740: SIMULATED OAM performance-data source (TS 23.288 6.2.3.2 OAM side). Not a 3GPP NF:
// it does not register with the NRF. See oam_pm_service.hpp for the operations it implements.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/otel.hpp"

#include <boost/asio/io_context.hpp>

#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

#include "nf_config/nf_config.hpp"
#include "oam_pm_service.hpp"
#include "sim_config.hpp"

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see simulators/oam-pm/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see simulators/oam-pm/CMakeLists.txt)"
#endif

namespace {

sbi_core::http2::TlsConfig tls() {
    return sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/oam-pm/cert.pem",
        .key_path = CERTS_DIR "/oam-pm/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

} // namespace

int main() {
    sbi_core::init_logging("oam-pm");
    sbi_core::init_tracing("oam-pm");

    const auto config = nf_config::load("oam-pm", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto tick_ms = nf_config::require<int>(config, "tick_interval_ms");
    auto sim = oam_pm::parse_sim_config(config);
    if (!sim.has_value()) {
        spdlog::critical("oam-pm: {}", sim.error());
        return EXIT_FAILURE;
    }
    if (const char* base = std::getenv("OAM_PM_ADVERTISED_BASE_URL")) {
        sim->advertised_base_url = base;
    }
    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("oam-pm");
    auto sent_counter = meter->CreateUInt64Counter(
        "oam_pm_notifications_sent_total", "notifyFileReady/notifyFilePreparationError delivered");
    auto failed_counter = meter->CreateUInt64Counter("oam_pm_notifications_failed_total",
                                                     "notifications the consumer did not accept");

    spdlog::warn("oam-pm: SIMULATED OAM source -- every measurement value it reports is "
                 "generated from config, not measured (ADR-0740)");

    oam_pm::OamPmService service(std::move(*sim));
    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, tls());
    service.register_routes(server);
    server.start();

    std::thread([&service, tick_ms, &sent_counter, &failed_counter] {
        sbi_core::http2::Client client(tls());
        while (true) {
            for (const auto& n : service.tick(std::chrono::system_clock::now())) {
                sbi_core::http2::ClientRequest req;
                req.method = "POST";
                req.url = n.url;
                req.headers.emplace("content-type", "application/json");
                req.body = n.body;
                const auto resp = client.send(req);
                if (resp.has_value() && resp->status == 204) {
                    sent_counter->Add(1);
                    spdlog::info("oam-pm: {} delivered to {}", n.notification_type, n.url);
                } else {
                    failed_counter->Add(1);
                    spdlog::warn("oam-pm: {} to {} not accepted ({})",
                                 n.notification_type,
                                 n.url,
                                 resp.has_value() ? std::to_string(resp->status) : resp.error());
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(tick_ms));
        }
    }).detach();

    spdlog::info("oam-pm: listening on {}:{}", sbi_bind_address, port);
    ioc.run();
    return EXIT_SUCCESS;
}
