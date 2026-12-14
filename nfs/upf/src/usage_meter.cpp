#include "usage_meter.hpp"

#include <algorithm>

namespace upf::usage {

std::optional<ReportingMode> parse_reporting_mode(std::string_view text) {
    if (text == "cumulative") {
        return ReportingMode::Cumulative;
    }
    if (text == "since_last_report") {
        return ReportingMode::SinceLastReport;
    }
    return std::nullopt;
}

namespace {
std::uint64_t sat_sub(std::uint64_t a, std::uint64_t b) {
    return a > b ? a - b : 0;
}
} // namespace

Volumes minus(const Volumes& a, const Volumes& b) {
    return Volumes{
        sat_sub(a.total, b.total), sat_sub(a.uplink, b.uplink), sat_sub(a.downlink, b.downlink)};
}

UrrReporting::UrrReporting(std::uint64_t volume_threshold, std::uint64_t volume_quota)
    : volume_threshold_(volume_threshold), volume_quota_(volume_quota),
      threshold_left_(volume_threshold), quota_left_(volume_quota) {}

void UrrReporting::update(std::uint64_t volume_threshold, std::uint64_t volume_quota) {
    volume_threshold_ = volume_threshold;
    volume_quota_ = volume_quota;
    threshold_reported_ = false;
    quota_reported_ = false;
    // SinceLastReport: the baseline is kept, so "its ongoing measurements counts" (the usage since
    // the last report) are compared against the new values; the old remaining quota is discarded.
    threshold_left_ = volume_threshold;
    quota_left_ = volume_quota;
}

std::optional<Crossing> UrrReporting::evaluate(const Volumes& cumulative, ReportingMode mode) {
    if (mode == ReportingMode::Cumulative) {
        const Volumes& v = cumulative;
        // The quota first; a quota report also covers a threshold crossed by the same count
        // (ADR-0669). Each is reported once until update() re-arms it.
        if (volume_quota_ != 0 && v.total >= volume_quota_ && !quota_reported_) {
            quota_reported_ = true;
            if (volume_threshold_ != 0 && v.total >= volume_threshold_) {
                threshold_reported_ = true;
            }
            return Crossing{v, true};
        }
        if (volume_threshold_ != 0 && v.total >= volume_threshold_ && !threshold_reported_) {
            threshold_reported_ = true;
            return Crossing{v, false};
        }
        return std::nullopt;
    }
    // SinceLastReport (TS 29.244 V19.6.0 5.2.2.3.1).
    const Volumes delta = minus(cumulative, baseline_);
    const bool quota_hit = volume_quota_ != 0 && !quota_reported_ && delta.total >= quota_left_;
    const bool threshold_hit = volume_threshold_ != 0 && delta.total >= threshold_left_;
    if (!quota_hit && !threshold_hit) {
        return std::nullopt;
    }
    // The report resets the counts: what follows is measured from here.
    baseline_ = cumulative;
    // The quota is adjusted by subtracting the reported usage; once it reaches 0 it is reported
    // (VOLQU) once, until the CP provisions a new quota.
    if (volume_quota_ != 0 && !quota_reported_) {
        quota_left_ = sat_sub(quota_left_, delta.total);
    }
    if (quota_hit) {
        quota_reported_ = true;
    }
    // The thresholds are re-applied when a threshold triggered the report; otherwise the reported
    // usage is subtracted from them. A quota report that also reached the threshold re-applies
    // it too (as ADR-0669 does for the cumulative mode): subtracting would leave 0 and report
    // again on the next packet.
    if (volume_threshold_ != 0) {
        threshold_left_ = threshold_hit ? volume_threshold_ : sat_sub(threshold_left_, delta.total);
    }
    return Crossing{delta, quota_hit};
}

Volumes UrrReporting::final_usage(const Volumes& cumulative, ReportingMode mode) const {
    return mode == ReportingMode::Cumulative ? cumulative : minus(cumulative, baseline_);
}

void Meter::set_mode(ReportingMode mode) {
    std::lock_guard lock(mutex_);
    mode_ = mode;
}

ReportingMode Meter::mode() const {
    std::lock_guard lock(mutex_);
    return mode_;
}

void Meter::provision(std::uint32_t teid,
                      std::uint64_t volume_threshold,
                      std::uint64_t volume_quota) {
    std::lock_guard lock(mutex_);
    sessions_[teid] = State{UrrReporting(volume_threshold, volume_quota), 0, 0};
}

bool Meter::update(std::uint32_t teid, std::uint64_t volume_threshold, std::uint64_t volume_quota) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return false;
    }
    it->second.reporting.update(volume_threshold, volume_quota);
    return true;
}

bool Meter::add_downlink(std::uint32_t teid, std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return false;
    }
    it->second.downlink_octets += octets;
    return true;
}

bool Meter::add_uplink(std::uint32_t teid, std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return false;
    }
    it->second.uplink_octets += octets;
    return true;
}

std::optional<Crossing> Meter::check(std::uint32_t teid, std::uint64_t kernel_uplink_octets) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    State& s = it->second;
    const std::uint64_t uplink = kernel_uplink_octets + s.uplink_octets;
    const Volumes v{uplink + s.downlink_octets, uplink, s.downlink_octets};
    return s.reporting.evaluate(v, mode_);
}

std::optional<Counts> Meter::counts(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    return Counts{it->second.uplink_octets, it->second.downlink_octets};
}

std::optional<Counts> Meter::remove(std::uint32_t teid) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    const Counts c{it->second.uplink_octets, it->second.downlink_octets};
    sessions_.erase(it);
    return c;
}

std::optional<Volumes> Meter::remove_final(std::uint32_t teid, std::uint64_t kernel_uplink_octets) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    const State& s = it->second;
    const std::uint64_t uplink = kernel_uplink_octets + s.uplink_octets;
    const Volumes v{uplink + s.downlink_octets, uplink, s.downlink_octets};
    const Volumes out = s.reporting.final_usage(v, mode_);
    sessions_.erase(it);
    return out;
}

} // namespace upf::usage
