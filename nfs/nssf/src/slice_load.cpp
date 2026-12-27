#include "slice_load.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <condition_variable>

namespace nssf {

using nlohmann::json;

tl::expected<SliceLoadSettings, std::string> parse_slice_load(const json& setting) {
    SliceLoadSettings out;
    try {
        out.enabled = setting.value("enabled", out.enabled);
        out.nwdaf_base_url = setting.value("nwdaf_base_url", out.nwdaf_base_url);
        out.max_load_percent = setting.value("max_load_percent", out.max_load_percent);
        out.poll_interval = std::chrono::seconds(
            setting.value("poll_interval_seconds", std::int64_t{out.poll_interval.count()}));
    } catch (const json::exception& e) {
        return tl::unexpected(e.what());
    }
    if (out.enabled && out.nwdaf_base_url.empty()) {
        return tl::unexpected("nwdaf_base_url is needed");
    }
    if (out.max_load_percent < 1 || out.max_load_percent > 100) {
        return tl::unexpected("max_load_percent must be 1 to 100");
    }
    if (out.poll_interval.count() < 1) {
        return tl::unexpected("poll_interval_seconds must be at least 1");
    }
    return out;
}

std::vector<std::pair<sbi_gen::Snssai, std::int64_t>> load_levels(const json& analytics) {
    std::vector<std::pair<sbi_gen::Snssai, std::int64_t>> out;
    const auto data = analytics.get<sbi_gen::AnalyticsData_Nnwdaf_AnalyticsInfo>();
    if (data.sliceLoadLevelInfos.has_value()) {
        for (const auto& info : *data.sliceLoadLevelInfos) {
            for (const auto& slice : info.snssais) {
                out.emplace_back(slice, info.loadLevelInformation);
            }
        }
    }
    return out;
}

void SliceLoad::set(std::vector<std::pair<sbi_gen::Snssai, std::int64_t>> levels,
                    Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    levels_ = std::move(levels);
    answered_ = now;
}

std::vector<sbi_gen::Snssai> SliceLoad::overloaded(Clock::time_point now) const {
    std::vector<sbi_gen::Snssai> out;
    const std::lock_guard lock(mutex_);
    if (!answered_.has_value() || now - *answered_ > 3 * settings_.poll_interval) {
        return out;
    }
    for (const auto& [slice, level] : levels_) {
        if (level >= settings_.max_load_percent) {
            out.push_back(slice);
        }
    }
    return out;
}

void SliceLoad::run(const std::stop_token& stop,
                    sbi_core::http2::Client& client,
                    const std::function<std::vector<sbi_gen::Snssai>()>& slices) {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    std::mutex mutex;
    std::condition_variable_any wake;
    std::unique_lock lock(mutex);
    do {
        req.url = settings_.nwdaf_base_url +
                  "/nnwdaf-analyticsinfo/v1/analytics?event-id=SLICE_LOAD_LEVEL&event-filter=" +
                  sbi_core::uri::encode_query_value(json{{"snssais", slices()}}.dump());
        const auto resp = client.send(req);
        try {
            if (resp.has_value() && resp->status == 200) {
                set(load_levels(json::parse(resp->body)), Clock::now());
            } else if (resp.has_value() && resp->status == 204) {
                set({}, Clock::now()); // no data for these slices
            } else {
                spdlog::warn("nssf: the NWDAF gave no slice load ({})",
                             resp ? std::to_string(resp->status) : resp.error());
            }
        } catch (const json::exception& e) {
            spdlog::warn("nssf: unusable answer of the NWDAF: {}", e.what());
        }
        wake.wait_for(lock, stop, settings_.poll_interval, [] { return false; });
    } while (!stop.stop_requested());
}

} // namespace nssf
