#include "sbi_core/nrf_heartbeat.hpp"

#include "sbi_core/nf_profile.hpp"
#include "sbi_core/sbi_headers.hpp"

#include <spdlog/spdlog.h>

#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

#include "nf_config/live_settings.hpp"

namespace sbi_core::nrf {

namespace {

std::string instance_url(const Registration& reg) {
    return reg.nrf_base + "/nnrf-nfm/v1/nf-instances/" + reg.nf_instance_id;
}

std::string outcome(const tl::expected<http2::ClientResponse, std::string>& resp) {
    return resp ? "HTTP " + std::to_string(resp->status) : resp.error();
}

} // namespace

bool register_instance(http2::Client& client, const Registration& reg) {
    http2::ClientRequest put;
    put.method = "PUT";
    put.url = instance_url(reg);
    put.headers.emplace("content-type", "application/json");
    put.headers.emplace(headers::kSenderTimestamp,
                        headers::format_sender_timestamp(std::chrono::system_clock::now()));
    put.body = registered_profile(reg.profile).dump();
    const auto resp = client.send(put);
    if (!resp || (resp->status != 200 && resp->status != 201)) {
        spdlog::warn("{}: NRF registration failed ({})", reg.log_name, outcome(resp));
        return false;
    }
    spdlog::info("{}: registered with NRF (HTTP {})", reg.log_name, resp->status);
    if (reg.on_registered) {
        reg.on_registered();
    }
    return true;
}

HeartbeatResult heartbeat(http2::Client& client, const Registration& reg) {
    http2::ClientRequest patch;
    patch.method = "PATCH";
    patch.url = instance_url(reg);
    patch.headers.emplace("content-type", "application/json-patch+json");
    patch.body =
        nlohmann::json::array(
            {nlohmann::json{{"op", "replace"}, {"path", "/nfStatus"}, {"value", "REGISTERED"}}})
            .dump();
    const auto resp = client.send(patch);
    // 2a: 204, or 200 with the full profile.
    if (resp && (resp->status == 200 || resp->status == 204)) {
        return HeartbeatResult::Accepted;
    }
    if (resp && (resp->status == 404 || resp->status == 401)) {
        spdlog::warn(
            "{}: NRF heartbeat answered HTTP {}; registering again", reg.log_name, resp->status);
        return register_instance(client, reg) ? HeartbeatResult::Reregistered
                                              : HeartbeatResult::Failed;
    }
    spdlog::warn("{}: NRF heartbeat failed ({})", reg.log_name, outcome(resp));
    return HeartbeatResult::Failed;
}

void run_heartbeats(http2::Client& client, const Registration& reg, std::chrono::seconds interval) {
    run_heartbeats(client, reg, interval, std::stop_token{}); // returns only when asked to stop
    std::unreachable();
}

void run_heartbeats(http2::Client& client,
                    const Registration& reg,
                    std::chrono::seconds interval,
                    const std::stop_token& stop) {
    // ADR-1055: what operators change of the profile is registered instead of the next heart-beat.
    auto registered = registered_profile(reg.profile);
    const auto live =
        nf_config::on_change({"managedNFProfile"}, [](const nlohmann::json& settings) {
            use_profile_settings(settings.value("managedNFProfile", nlohmann::json::object()));
        });
    while (sleep_unless_stopped(stop, interval)) {
        if (auto now = registered_profile(reg.profile);
            now != registered && register_instance(client, reg)) {
            registered = std::move(now);
            continue;
        }
        static_cast<void>(heartbeat(client, reg));
    }
}

bool sleep_unless_stopped(const std::stop_token& stop, std::chrono::milliseconds duration) {
    std::mutex mutex;
    std::condition_variable_any cv;
    std::unique_lock lock(mutex);
    // The predicate is never true: only the timeout or a stop request ends the wait.
    static_cast<void>(cv.wait_for(lock, stop, duration, [] { return false; }));
    return !stop.stop_requested();
}

} // namespace sbi_core::nrf
