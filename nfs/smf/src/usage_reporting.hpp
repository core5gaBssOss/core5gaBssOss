#pragma once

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
//     An interval the CHF never received (Update failed, or the charging queue was full) is kept
//     per ChargingDataRef and added to that session's next Update, or to its Release.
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

// After the CHF granted `new_grant` octets for a report of `reported` octets: the threshold at
// 90% of the grant and the quota at the grant (TS 29.244 Annex C.2.1.1's 90/100 ratio, ADR-0050).
// Cumulative: above the running total. SinceLastReport: relative to the reset count.
inline UrrLimits
rearm_after_grant(ReportingMode mode, std::uint64_t reported, std::uint64_t new_grant) {
    const auto threshold = static_cast<std::uint64_t>(static_cast<double>(new_grant) * 0.9);
    if (mode == ReportingMode::Cumulative) {
        return UrrLimits{reported + threshold, reported + new_grant};
    }
    return UrrLimits{threshold, new_grant};
}

// After an Update that got no answer (ADR-0668): the next packet makes the UPF report again.
// Cumulative: one octet above the reported total, so the next report carries all the usage.
// SinceLastReport: one octet, the unsent interval being carried forward by the SMF instead.
inline UrrLimits rearm_after_failed_update(ReportingMode mode, std::uint64_t reported) {
    if (mode == ReportingMode::Cumulative) {
        return UrrLimits{reported + 1, reported + 1};
    }
    return UrrLimits{1, 1};
}

// After an Update the CHF answered without granting anything (zero units count as nothing): no
// balance, the service denied, or the CHF's own rating or balance system down. The SMF's default
// termination action (TS 32.255 V19.7.0 5.2.1.8) lets the packets pass, so the usage must go on
// being reported: the next report comes `step` octets later, and its Update asks again. Without
// this the UPF, which reports a crossing once, never reported the session again (ADR-0826).
inline UrrLimits
rearm_without_grant(ReportingMode mode, std::uint64_t reported, std::uint64_t step) {
    if (mode == ReportingMode::Cumulative) {
        return UrrLimits{reported + step, reported + step};
    }
    return UrrLimits{step, step};
}

// The same at Create (ADR-0826): puts `step` where `rating_group` has no grant, or a zero one, so a
// URR is provisioned for it. True if it did.
inline bool measure_without_grant(std::map<std::int64_t, std::uint64_t>& granted_by_rg,
                                  std::int64_t rating_group,
                                  std::uint64_t step) {
    auto& octets = granted_by_rg[rating_group];
    if (octets != 0) {
        return false;
    }
    octets = step;
    return true;
}

// SinceLastReport only: octets reported by the UPF that no CHF request has carried yet, per
// ChargingDataRef. Thread-safe.
class CarryForward {
public:
    void add(const std::string& charging_data_ref, std::uint64_t octets) {
        if (octets == 0) {
            return;
        }
        std::lock_guard lock(mutex_);
        pending_[charging_data_ref] += octets;
    }
    // Returns what is pending for the ref and forgets it.
    std::uint64_t take(const std::string& charging_data_ref) {
        std::lock_guard lock(mutex_);
        const auto it = pending_.find(charging_data_ref);
        if (it == pending_.end()) {
            return 0;
        }
        const std::uint64_t octets = it->second;
        pending_.erase(it);
        return octets;
    }
    std::size_t size() const {
        std::lock_guard lock(mutex_);
        return pending_.size();
    }

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::uint64_t> pending_;
};

} // namespace smf::usage
