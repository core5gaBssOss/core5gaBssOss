// service-traffic-gen CONFIG.json -- charged VoNR, VoLTE, 2G and 3G calls against a CHF (ADR-0856).
// Prints one JSON line with the counters every report_seconds and one at the end. SIGINT and
// SIGTERM finish the calls that are running. Exit code 1 when a call had no usable answer.

#include <spdlog/sinks/stdout_sinks.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <csignal>
#include <fstream>
#include <iostream>
#include <thread>

#include "traffic.hpp"

namespace {
std::atomic<bool> g_stop{false};
static_assert(std::atomic<bool>::is_always_lock_free);
} // namespace

int main(int argc, char** argv) {
    spdlog::set_default_logger(spdlog::stderr_logger_mt("service-traffic"));
    if (argc != 2) {
        std::cerr << "usage: service-traffic-gen CONFIG.json\n";
        return 2;
    }
    try {
        std::ifstream in(argv[1]);
        if (!in) {
            throw std::runtime_error(std::string("cannot read ") + argv[1]);
        }
        const auto file = nlohmann::json::parse(in);
        service_traffic::Generator generator(service_traffic::config_of(file));
        const auto every = std::chrono::seconds(file.value("report_seconds", 60));
        std::signal(SIGINT, [](int) { g_stop = true; });
        std::signal(SIGTERM, [](int) { g_stop = true; });
        {
            const std::jthread reporter([&](const std::stop_token& done) {
                auto next = std::chrono::steady_clock::now() + every;
                while (!done.stop_requested()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    if (std::chrono::steady_clock::now() >= next) {
                        std::cout << generator.report().dump() << std::endl;
                        next += every;
                    }
                }
            });
            generator.run(g_stop);
        }
        const auto report = generator.report();
        std::cout << report.dump() << std::endl;
        for (const auto& service : report.at("services")) {
            if (service.at("failed").get<std::uint64_t>() > 0) {
                return 1;
            }
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 2;
    }
}
