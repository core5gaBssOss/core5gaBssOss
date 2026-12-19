#include "sbi_core/metrics.hpp"

#include <opentelemetry/exporters/prometheus/exporter_factory.h>
#include <opentelemetry/exporters/prometheus/exporter_options.h>
#include <opentelemetry/metrics/provider.h>
#include <opentelemetry/sdk/metrics/meter_provider.h>
#include <opentelemetry/sdk/metrics/meter_provider_factory.h>

#include <arpa/inet.h>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <netinet/in.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace sbi_core {

namespace {

// ADR-0822: the metrics endpoint is served by civetweb, whose accept thread sees a stop request
// only when its 2 s poll() returns. Destroying the exporter at exit therefore held every process
// for up to 2 s. A connection ends that poll() at once, so from exit on this process connects to
// its own metrics port until the listener is gone.
constexpr auto kWakeInterval = std::chrono::milliseconds(10);
constexpr int kWakeAttempts = 500; // 5 s: never outlive a listener that does not close

sockaddr_in g_metrics_address{}; // written by init_metrics, read by the exit handler

void wake_metrics_listener_at_exit() {
    try {
        // Detached and free of shared state: static destruction runs while it works.
        std::thread([address = g_metrics_address] {
            for (int i = 0; i < kWakeAttempts; ++i) {
                const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
                if (fd < 0) {
                    return;
                }
                const int rc =
                    ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
                ::close(fd);
                if (rc != 0) {
                    return; // the listener is closed
                }
                std::this_thread::sleep_for(kWakeInterval);
            }
        }).detach();
    } catch (const std::system_error&) {
        // No thread: the exit takes up to 2 s, as it would without this.
    }
}

// "0.0.0.0:9464" / "127.0.0.1:9464" -> the address to connect to. false for any other form (a host
// name, IPv6): the exit is then only slower.
bool parse_ipv4_endpoint(std::string_view endpoint, sockaddr_in& out) {
    const auto colon = endpoint.rfind(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    const std::string_view port_text = endpoint.substr(colon + 1);
    std::uint16_t port = 0;
    const auto [end, ec] =
        std::from_chars(port_text.data(), port_text.data() + port_text.size(), port);
    if (ec != std::errc() || end != port_text.data() + port_text.size() || port == 0) {
        return false;
    }
    out = {};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    if (::inet_pton(AF_INET, std::string(endpoint.substr(0, colon)).c_str(), &out.sin_addr) != 1) {
        return false;
    }
    if (out.sin_addr.s_addr == htonl(INADDR_ANY)) {
        out.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
    return true;
}

} // namespace

void init_metrics(const std::string& bind_address) {
    namespace metrics_exporter = opentelemetry::exporter::metrics;
    namespace metrics_sdk = opentelemetry::sdk::metrics;
    namespace metrics_api = opentelemetry::metrics;

    metrics_exporter::PrometheusExporterOptions opts;
    opts.url = bind_address;
    auto exporter = metrics_exporter::PrometheusExporterFactory::Create(opts);

    auto provider = metrics_sdk::MeterProviderFactory::Create();
    auto* sdk_provider = static_cast<metrics_sdk::MeterProvider*>(provider.get());
    sdk_provider->AddMetricReader(std::move(exporter));

    // See otel.cpp's init_tracing for why this goes through std::shared_ptr first:
    // nostd::shared_ptr has an ambiguous overload set when constructed directly from a
    // std::unique_ptr.
    std::shared_ptr<metrics_api::MeterProvider> shared_provider(std::move(provider));
    metrics_api::Provider::SetMeterProvider(
        opentelemetry::nostd::shared_ptr<metrics_api::MeterProvider>(shared_provider));

    // Registered after the global provider exists, so it runs before that provider is destroyed.
    if (parse_ipv4_endpoint(bind_address, g_metrics_address)) {
        std::atexit(wake_metrics_listener_at_exit);
    }
}

opentelemetry::nostd::shared_ptr<opentelemetry::metrics::Meter> get_meter(const std::string& name) {
    auto provider = opentelemetry::metrics::Provider::GetMeterProvider();
    return provider->GetMeter(name);
}

} // namespace sbi_core
