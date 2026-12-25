#include "usage_meter.hpp"

#include <algorithm>
#include <chrono>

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
    return evaluate_at(cumulative, mode, 0);
}

bool UrrReporting::fits(std::uint64_t total, ReportingMode mode) const {
    if (volume_quota_ == 0) {
        return true;
    }
    if (quota_reported_) {
        return false;
    }
    return mode == ReportingMode::Cumulative ? total <= volume_quota_
                                             : sat_sub(total, baseline_.total) <= quota_left_;
}

bool UrrReporting::time_left(ReportingMode mode, std::uint64_t now_ms) const {
    if (!time_.measure || time_.quota_s == 0) {
        return true;
    }
    if (time_quota_reported_) {
        return false;
    }
    const auto duration = static_cast<std::uint32_t>(duration_.elapsed_ms(now_ms) / 1000);
    return mode == ReportingMode::Cumulative
               ? duration < time_.quota_s
               : sat_sub(duration, time_baseline_s_) < time_quota_left_;
}

Admission UrrReporting::admit(Volumes& cumulative,
                              bool uplink,
                              std::uint64_t octets,
                              ReportingMode mode,
                              std::uint64_t now_ms) {
    if (!time_left(mode, now_ms)) {
        return {false, evaluate_at(cumulative, mode, now_ms)};
    }
    if (!fits(cumulative.total + octets, mode)) {
        return {false, evaluate_at(cumulative, mode, now_ms, /*refused=*/!quota_reported_)};
    }
    cumulative.total += octets;
    (uplink ? cumulative.uplink : cumulative.downlink) += octets;
    on_packet(now_ms);
    return {true, evaluate_at(cumulative, mode, now_ms)};
}

std::optional<Crossing> UrrReporting::evaluate_at(const Volumes& cumulative,
                                                  ReportingMode mode,
                                                  std::uint64_t now_ms,
                                                  bool refused) {
    // ADR-0806: the duration measured so far, whole seconds (8.2.45 "used time in seconds"; the
    // sub-second rest is carried in the meter, not lost between reports).
    const std::uint32_t duration =
        time_.measure ? static_cast<std::uint32_t>(duration_.elapsed_ms(now_ms) / 1000) : 0;
    if (mode == ReportingMode::Cumulative) {
        const Volumes& v = cumulative;
        Crossing c{v};
        bool hit = false;
        // The quota first; a quota report also covers a threshold crossed by the same count
        // (ADR-0669). Each is reported once until update() re-arms it.
        if (volume_quota_ != 0 && (refused || v.total >= volume_quota_) && !quota_reported_) {
            quota_reported_ = true;
            if (volume_threshold_ != 0 && v.total >= volume_threshold_) {
                threshold_reported_ = true;
            }
            c.quota_exhausted = true;
            hit = true;
        } else if (volume_threshold_ != 0 && v.total >= volume_threshold_ && !threshold_reported_) {
            threshold_reported_ = true;
            c.volume_threshold = true;
            hit = true;
        }
        // ADR-0806: the time checks, the same one-shot rules.
        if (time_.measure) {
            if (time_.quota_s != 0 && duration >= time_.quota_s && !time_quota_reported_) {
                time_quota_reported_ = true;
                if (time_.threshold_s != 0 && duration >= time_.threshold_s) {
                    time_threshold_reported_ = true;
                }
                c.time_quota = true;
                hit = true;
            } else if (time_.threshold_s != 0 && duration >= time_.threshold_s &&
                       !time_threshold_reported_) {
                time_threshold_reported_ = true;
                c.time_threshold = true;
                hit = true;
            }
            c.duration_s = duration;
        }
        if (!hit) {
            return std::nullopt;
        }
        return c;
    }
    // SinceLastReport (TS 29.244 V19.6.0 5.2.2.3.1).
    const Volumes delta = minus(cumulative, baseline_);
    const bool quota_hit =
        volume_quota_ != 0 && !quota_reported_ && (refused || delta.total >= quota_left_);
    const bool threshold_hit = volume_threshold_ != 0 && delta.total >= threshold_left_;
    // ADR-0806: the same for the time measurement.
    const std::uint32_t time_delta = duration > time_baseline_s_ ? duration - time_baseline_s_ : 0;
    const bool time_quota_hit = time_.measure && time_.quota_s != 0 && !time_quota_reported_ &&
                                time_delta >= time_quota_left_;
    const bool time_threshold_hit =
        time_.measure && time_.threshold_s != 0 && time_delta >= time_threshold_left_;
    if (!quota_hit && !threshold_hit && !time_quota_hit && !time_threshold_hit) {
        return std::nullopt;
    }
    // The report resets the counts -- all of them, volume and time: what follows is measured from
    // here.
    baseline_ = cumulative;
    time_baseline_s_ = duration;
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
    // ADR-0806: the same adjustments for the time threshold and quota.
    if (time_.measure && time_.quota_s != 0 && !time_quota_reported_) {
        time_quota_left_ = time_quota_left_ > time_delta ? time_quota_left_ - time_delta : 0;
    }
    if (time_quota_hit) {
        time_quota_reported_ = true;
    }
    if (time_.measure && time_.threshold_s != 0) {
        time_threshold_left_ =
            time_threshold_hit
                ? time_.threshold_s
                : (time_threshold_left_ > time_delta ? time_threshold_left_ - time_delta : 0);
    }
    Crossing c{delta, quota_hit};
    c.volume_threshold = threshold_hit && !quota_hit;
    c.time_quota = time_quota_hit;
    c.time_threshold = time_threshold_hit && !time_quota_hit;
    if (time_.measure) {
        c.duration_s = time_delta;
    }
    return c;
}

Volumes UrrReporting::final_usage(const Volumes& cumulative, ReportingMode mode) const {
    return mode == ReportingMode::Cumulative ? cumulative : minus(cumulative, baseline_);
}

std::optional<std::uint32_t> UrrReporting::final_duration_s(ReportingMode mode,
                                                            std::uint64_t now_ms) const {
    if (!time_.measure) {
        return std::nullopt;
    }
    const auto duration = static_cast<std::uint32_t>(duration_.elapsed_ms(now_ms) / 1000);
    if (mode == ReportingMode::Cumulative) {
        return duration;
    }
    return duration > time_baseline_s_ ? duration - time_baseline_s_ : 0;
}

void UrrReporting::set_time(const TimeLimits& limits, std::uint64_t now_ms) {
    time_ = limits;
    duration_.set_inactivity_detection_s(limits.inactivity_detection_s, now_ms);
    time_threshold_reported_ = false;
    time_quota_reported_ = false;
    time_threshold_left_ = limits.threshold_s;
    time_quota_left_ = limits.quota_s;
}

void UrrReporting::update_time(std::optional<std::uint32_t> threshold_s,
                               std::optional<std::uint32_t> quota_s,
                               std::optional<std::uint32_t> inactivity_detection_s,
                               std::uint64_t now_ms) {
    if (inactivity_detection_s.has_value()) {
        time_.inactivity_detection_s = *inactivity_detection_s;
        duration_.set_inactivity_detection_s(*inactivity_detection_s, now_ms);
    }
    if (!threshold_s.has_value() && !quota_s.has_value()) {
        return;
    }
    // As update() for the volume: new values, latches clear, any remaining quota discarded; the
    // duration measured so far (and in SinceLastReport the time already reported) carries on.
    if (threshold_s.has_value()) {
        time_.threshold_s = *threshold_s;
    }
    if (quota_s.has_value()) {
        time_.quota_s = *quota_s;
    }
    time_threshold_reported_ = false;
    time_quota_reported_ = false;
    time_threshold_left_ = time_.threshold_s;
    time_quota_left_ = time_.quota_s;
}

void DurationMeter::set_inactivity_detection_s(std::uint32_t seconds, std::uint64_t now_ms) {
    if (started_ && running_) {
        // Close the open period where the old value ends it, and go on from now if it is still
        // running, so the new value applies from here.
        const std::uint64_t end = elapsed_ms(now_ms) - accumulated_ + period_start_;
        accumulated_ += end - period_start_;
        const bool still_running = idt_ms_ == 0 || now_ms <= last_packet_ + idt_ms_;
        running_ = still_running;
        period_start_ = now_ms; // the last packet stays where it was: no packet arrived now
    }
    idt_ms_ = static_cast<std::uint64_t>(seconds) * 1000;
}

void DurationMeter::on_packet(std::uint64_t now_ms) {
    if (started_ && running_) {
        if (now_ms < last_packet_) {
            return; // an earlier time read by another thread: nothing to extend
        }
        if (idt_ms_ == 0 || now_ms <= last_packet_ + idt_ms_) {
            last_packet_ = now_ms;
            return;
        }
        // Suspended Inactivity Detection Time after the last packet; this packet resumes it.
        const std::uint64_t end = last_packet_ + idt_ms_;
        accumulated_ += end > period_start_ ? end - period_start_ : 0;
    }
    started_ = true;
    running_ = true;
    period_start_ = now_ms;
    last_packet_ = now_ms;
}

std::uint64_t DurationMeter::elapsed_ms(std::uint64_t now_ms) const {
    if (!started_ || !running_) {
        return accumulated_;
    }
    std::uint64_t end = idt_ms_ == 0 ? now_ms : std::min(now_ms, last_packet_ + idt_ms_);
    end = std::max(end, last_packet_);
    return accumulated_ + (end > period_start_ ? end - period_start_ : 0);
}

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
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
    sessions_[teid] = State{UrrReporting(volume_threshold, volume_quota), {}};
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

Admission Meter::admit(std::uint32_t teid, bool uplink, std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return {};
    }
    State& s = it->second;
    return s.reporting.admit(s.used, uplink, octets, mode_, clock_());
}

void Meter::give_back(std::uint32_t teid, bool uplink, std::uint64_t octets) {
    std::lock_guard lock(mutex_);
    if (const auto it = sessions_.find(teid); it != sessions_.end()) {
        it->second.used =
            minus(it->second.used, Volumes{octets, uplink ? octets : 0, uplink ? 0 : octets});
    }
}

std::optional<Crossing> Meter::check(std::uint32_t teid) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    return it->second.reporting.evaluate_at(it->second.used, mode_, clock_());
}

bool Meter::set_time(std::uint32_t teid, const TimeLimits& limits) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return false;
    }
    it->second.reporting.set_time(limits, clock_());
    return true;
}

bool Meter::update_time(std::uint32_t teid,
                        std::optional<std::uint32_t> threshold_s,
                        std::optional<std::uint32_t> quota_s,
                        std::optional<std::uint32_t> inactivity_detection_s) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return false;
    }
    it->second.reporting.update_time(threshold_s, quota_s, inactivity_detection_s, clock_());
    return true;
}

std::vector<std::uint32_t> Meter::duration_teids() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint32_t> out;
    for (const auto& [teid, state] : sessions_) {
        if (state.reporting.time_limits().measure) {
            out.push_back(teid);
        }
    }
    return out;
}

std::optional<std::uint32_t> Meter::final_duration_s(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    return it->second.reporting.final_duration_s(mode_, clock_());
}

void Meter::set_clock(std::uint64_t (*clock)()) {
    std::lock_guard lock(mutex_);
    clock_ = clock;
}

std::optional<Volumes> Meter::volumes(std::uint32_t teid) const {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    return it == sessions_.end() ? std::nullopt : std::optional(it->second.used);
}

std::optional<Volumes> Meter::remove_final(std::uint32_t teid) {
    std::lock_guard lock(mutex_);
    const auto it = sessions_.find(teid);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    const Volumes out = it->second.reporting.final_usage(it->second.used, mode_);
    sessions_.erase(it);
    return out;
}

} // namespace upf::usage
