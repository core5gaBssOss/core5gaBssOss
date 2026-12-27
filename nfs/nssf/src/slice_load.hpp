#pragma once

// ADR-0900: the load of each slice, from the NWDAF over N34 (Nnwdaf_AnalyticsInfo, TS 29.520, event
// SLICE_LOAD_LEVEL), for the selection of slices at a registration (TS 23.501 5.15.5.2.1).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

namespace nssf {

// The `slice_load` setting.
struct SliceLoadSettings {
    bool enabled = false;
    std::string nwdaf_base_url;
    std::int64_t max_load_percent = 90; // from this load on a slice is avoided
    std::chrono::seconds poll_interval{30};
};

tl::expected<SliceLoadSettings, std::string> parse_slice_load(const nlohmann::json& setting);

// The load levels in an AnalyticsData; nothing when it holds none.
std::vector<std::pair<sbi_gen::Snssai, std::int64_t>> load_levels(const nlohmann::json& analytics);

class SliceLoad {
public:
    using Clock = std::chrono::steady_clock;
    explicit SliceLoad(SliceLoadSettings settings) : settings_(std::move(settings)) {}

    void set(std::vector<std::pair<sbi_gen::Snssai, std::int64_t>> levels, Clock::time_point now);
    // The slices to avoid. None once the last answer of the NWDAF is older than three polls.
    std::vector<sbi_gen::Snssai> overloaded(Clock::time_point now) const;

    // Asks the NWDAF about `slices()` each poll interval until `stop`.
    void run(const std::stop_token& stop,
             sbi_core::http2::Client& client,
             const std::function<std::vector<sbi_gen::Snssai>()>& slices);

private:
    const SliceLoadSettings settings_;
    mutable std::mutex mutex_;
    std::vector<std::pair<sbi_gen::Snssai, std::int64_t>> levels_;
    std::optional<Clock::time_point> answered_;
};

} // namespace nssf
