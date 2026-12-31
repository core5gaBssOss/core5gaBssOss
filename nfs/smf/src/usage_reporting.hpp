#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

// ADR-0803 (ADR-0793 option B, stage 1): the SMF's side of the usage reporting mode.
//
//   Cumulative (default, ADR-0071/ADR-0050): each Usage Report carries the URR's usage since the
//     session started; the SMF forwards it as is, and re-arms the URR with absolute values above
//     it (ADR-0050 stage 5).
//   SinceLastReport (TS 29.244 V19.6.0 5.2.2.3.1, TS 32.255 V19.7.0 5.2.1.2.1): each report
//     carries the usage since the previous one; the SMF forwards that interval as the
//     usedUnitContainer and re-arms the URR with values relative to the UP function's reset count.
//     An interval the CHF never received is sent again, or goes with the session's Release.
//
// Header-only and pure apart from the carry-forward store's lock, so the arithmetic is unit-tested.
namespace smf::usage {

enum class ReportingMode { Cumulative, SinceLastReport };

inline std::optional<ReportingMode> parse_reporting_mode(std::string_view text) {
    if (text == "cumulative") {
        return ReportingMode::Cumulative;
    }
    if (text == "since_last_report") {
        return ReportingMode::SinceLastReport;
    }
    return std::nullopt;
}

// The Volume Threshold and Volume Quota of an Update URR.
struct UrrLimits {
    std::uint64_t volume_threshold = 0;
    std::uint64_t volume_quota = 0;
    bool operator==(const UrrLimits&) const = default;
};

// ADR-0891: "granted octets" of a service that the CHF authorized without units: no quota, and a
// report every `step` octets. Far above any real grant and far from an overflow.
inline constexpr std::uint64_t kNoVolumeLimit = std::uint64_t{1} << 62;
inline std::uint64_t without_limit(std::uint64_t step) {
    return kNoVolumeLimit + step;
}

// ADR-0891: at how much of a grant the UPF reports and the SMF asks for the next one, in percent
// (config/smf.json quota_threshold_percent). What is left has to last until the CHF's answer is at
// the UPF, or packets are dropped meanwhile. Set once, before there are sessions.
inline std::atomic<std::uint32_t> threshold_percent = 90; // the ratio in TS 29.244 Annex C.2.1.1

inline std::uint64_t volume_threshold(std::uint64_t granted) {
    if (granted > kNoVolumeLimit) {
        return granted - kNoVolumeLimit;
    }
    const std::uint64_t percent = threshold_percent;
    return granted / 100 * percent + granted % 100 * percent / 100;
}
inline std::uint32_t time_threshold(std::uint32_t granted_s) {
    return static_cast<std::uint32_t>(std::uint64_t{granted_s} * threshold_percent / 100);
}

// After the CHF granted `new_grant` octets for a report of `reported` octets.
// Cumulative: above the running total. SinceLastReport: relative to the reset count.
inline UrrLimits
rearm_after_grant(ReportingMode mode, std::uint64_t reported, std::uint64_t new_grant) {
    const auto threshold = volume_threshold(new_grant);
    if (mode == ReportingMode::Cumulative) {
        return UrrLimits{reported + threshold, reported + new_grant};
    }
    return UrrLimits{threshold, new_grant};
}

// ADR-0891: a rating group's grant is shared by the URRs that count for it, so that all of them
// together do not pass it. `urrs`: how many there are, by rating group.
template <typename Units>
void share_grants(std::map<std::int64_t, Units>& granted_by_rg,
                  const std::map<std::int64_t, std::uint32_t>& urrs) {
    for (auto& [rating_group, units] : granted_by_rg) {
        if (const auto it = urrs.find(rating_group); it != urrs.end() && it->second > 1) {
            units /= it->second;
        }
    }
}

// ADR-0806: the Time Threshold and Time Quota of an Update URR, in seconds.
struct TimeRearm {
    std::uint32_t threshold_s = 0;
    std::uint32_t quota_s = 0;
    bool operator==(const TimeRearm&) const = default;
};

namespace detail {
inline std::uint32_t sat_add(std::uint32_t a, std::uint32_t b) {
    const std::uint64_t sum = static_cast<std::uint64_t>(a) + b;
    return sum > 0xFFFFFFFFULL ? 0xFFFFFFFFU : static_cast<std::uint32_t>(sum);
}
} // namespace detail

// ADR-0806: rearm_after_grant for a time grant of `new_grant_s` seconds, after a report of
// `reported_s` seconds (Duration Measurement): threshold and quota as for volume;
// cumulative: above the reported total; since-last-report: relative to the reset count.
inline TimeRearm
rearm_time_after_grant(ReportingMode mode, std::uint32_t reported_s, std::uint32_t new_grant_s) {
    const auto threshold = time_threshold(new_grant_s);
    if (mode == ReportingMode::Cumulative) {
        return TimeRearm{detail::sat_add(reported_s, threshold),
                         detail::sat_add(reported_s, new_grant_s)};
    }
    return TimeRearm{threshold, new_grant_s};
}

// ADR-0891: a URR that measures duration, for a service authorized without units.
inline TimeRearm
rearm_time_without_limit(ReportingMode mode, std::uint32_t reported_s, std::uint32_t step_s) {
    return TimeRearm{mode == ReportingMode::Cumulative ? detail::sat_add(reported_s, step_s)
                                                       : step_s,
                     0xFFFFFFFFU};
}

} // namespace smf::usage
