#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

// ADR-0646: the URR's volume measurement over both directions (TS 29.244 V19.6.0 5.2.2.2).
//
// The uplink is counted in the kernel: the XDP program adds each decapsulated T-PDU's length to
// its urr_map entry (ADR-0050) and raises a ring-buffer event when the uplink count alone crosses
// the Volume Threshold or Volume Quota. The downlink (ADR-0645) is userspace, so this meter keeps
// the downlink count and decides threshold and quota crossings on the sum, Total = Uplink +
// Downlink, with its own one-shot latches. Every crossing the UPF reports goes through check(),
// whichever side noticed it, so a crossing is reported once even when both the kernel event and a
// userspace check see it.
//
// ADR-0647 adds a second uplink path, the userspace N3 receive socket, whose T-PDUs the kernel
// never sees: the meter counts those too, and Uplink = the kernel's count + this userspace count.
//
// Pure logic, no BPF map: the caller passes the uplink count it read from urr_map.
namespace upf::usage {

// The three counters of a volume Usage Report (TS 29.244 5.2.2.2, Figure 8.2.44-1), in octets.
struct Volumes {
    std::uint64_t total = 0;
    std::uint64_t uplink = 0;
    std::uint64_t downlink = 0;
    bool operator==(const Volumes&) const = default;
};

// What the meter itself counted for a session.
struct Counts {
    std::uint64_t uplink = 0; // userspace N3 receive path only (ADR-0647)
    std::uint64_t downlink = 0;
    bool operator==(const Counts&) const = default;
};

struct Crossing {
    Volumes volumes;
    bool quota_exhausted = false; // VOLQU
    // ADR-0805: the other Usage Report Trigger bits (TS 29.244 8.2.41; several may be set) and,
    // when the URR measures duration (Measurement Method DURAT), the Duration Measurement in
    // seconds (8.2.45).
    bool volume_threshold = false; // VOLTH
    bool time_threshold = false;   // TIMTH
    bool time_quota = false;       // TIMQU
    std::optional<std::uint32_t> duration_s;
};

// ADR-0805: time-based measurement of one URR (TS 29.244 V19.6.0 5.2.2.2.1). Times are
// milliseconds on a monotonic clock, passed in so the rules are unit-tested.
//  - Time metering starts when the first packet is received (no "Immediate Start Time Metering"
//    flag is supported).
//  - With an Inactivity Detection Time, time measurement is suspended when no packets are received
//    during it and resumed by the next packet. Read here as: each packet keeps the meter running
//    for the Inactivity Detection Time after it (the 5.2.2.2.1 NOTE 2 quota consumption timer), so
//    a silence longer than it counts as that time, not as the whole silence. Figure 5.2.2.2-1 is
//    not in the text version of the specification in specs/, so this reading is not checked
//    against the figure.
//  - With no (or a zero) Inactivity Detection Time, the time is measured continuously.
class DurationMeter {
public:
    void set_inactivity_detection_s(std::uint32_t seconds, std::uint64_t now_ms);
    std::uint32_t inactivity_detection_s() const { return idt_ms_ / 1000; }
    void on_packet(std::uint64_t now_ms);
    std::uint64_t elapsed_ms(std::uint64_t now_ms) const;
    bool started() const { return started_; }

private:
    std::uint64_t idt_ms_ = 0;
    bool started_ = false;
    bool running_ = false;           // a period is open
    std::uint64_t accumulated_ = 0;  // closed periods
    std::uint64_t period_start_ = 0; // open period
    std::uint64_t last_packet_ = 0;
};

// ADR-0805: the time part of a URR -- Time Threshold (8.2.14), Time Quota (8.2.51) and
// Inactivity Detection Time (8.2.18), seconds, 0 = not provisioned -- and whether it measures
// duration at all (Measurement Method DURAT).
struct TimeLimits {
    bool measure = false;
    std::uint32_t threshold_s = 0;
    std::uint32_t quota_s = 0;
    std::uint32_t inactivity_detection_s = 0;
    bool operator==(const TimeLimits&) const = default;
};

// ADR-0803 (ADR-0793 option B, stage 1): what a Usage Report carries.
//   Cumulative: the URR's usage since it was created, thresholds and quota compared against that
//     running total, each reported once until the CP re-arms it (this project's behaviour since
//     ADR-0071; the default).
//   SinceLastReport: TS 29.244 V19.6.0 5.2.2.3.1 -- on each report the UP function "reset[s] its
//     ongoing measurement counts", re-applies the thresholds when a threshold triggered the
//     report (otherwise subtracts the reported usage from them), and subtracts the reported usage
//     from the quota. The Session Deletion Response carries the usage since the last report.
// The counters themselves stay cumulative (the XDP program's per-TEID count cannot be reset
// atomically with a report); "reset" is a per-URR baseline of what has already been reported.
enum class ReportingMode { Cumulative, SinceLastReport };
std::optional<ReportingMode> parse_reporting_mode(std::string_view text);

Volumes minus(const Volumes& a, const Volumes& b); // saturating, per counter

// The reporting state of one URR: its provisioned Volume Threshold / Volume Quota (0 = not
// provisioned), the one-shot latches, and for SinceLastReport the baseline and what remains of
// the threshold and quota. Pure logic, not thread-safe: the owner locks.
class UrrReporting {
public:
    UrrReporting() = default;
    UrrReporting(std::uint64_t volume_threshold, std::uint64_t volume_quota);
    // Update URR: new values, latches clear. Cumulative: compared against the running total.
    // SinceLastReport: the ongoing counts since the last report are compared against the new
    // values; any remaining quota is discarded (5.2.2.3.1, last paragraph).
    void update(std::uint64_t volume_threshold, std::uint64_t volume_quota);
    // `cumulative`: the URR's usage since creation. A crossing to report, if any; the state then
    // records it as reported.
    std::optional<Crossing> evaluate(const Volumes& cumulative, ReportingMode mode);
    // What the Session Deletion Response reports for this URR.
    Volumes final_usage(const Volumes& cumulative, ReportingMode mode) const;

    // ADR-0805: the time part. set_time() at Create URR, update_time() at Update URR (the values
    // present replace the stored ones; the duration measured so far carries on, as the volume
    // counts do). A packet of the URR: on_packet(). evaluate_at() is evaluate() with the time
    // checks added; a report caused by either measurement resets both in SinceLastReport.
    void set_time(const TimeLimits& limits, std::uint64_t now_ms);
    void update_time(std::optional<std::uint32_t> threshold_s,
                     std::optional<std::uint32_t> quota_s,
                     std::optional<std::uint32_t> inactivity_detection_s,
                     std::uint64_t now_ms);
    const TimeLimits& time_limits() const { return time_; }
    void on_packet(std::uint64_t now_ms) { duration_.on_packet(now_ms); }
    std::optional<Crossing>
    evaluate_at(const Volumes& cumulative, ReportingMode mode, std::uint64_t now_ms);
    // The Duration Measurement the Session Deletion Response reports; std::nullopt when the URR
    // does not measure duration.
    std::optional<std::uint32_t> final_duration_s(ReportingMode mode, std::uint64_t now_ms) const;

private:
    std::uint64_t volume_threshold_ = 0;
    std::uint64_t volume_quota_ = 0;
    bool threshold_reported_ = false;
    bool quota_reported_ = false;
    // SinceLastReport only.
    Volumes baseline_{};
    std::uint64_t threshold_left_ = 0;
    std::uint64_t quota_left_ = 0;
    // ADR-0805.
    TimeLimits time_{};
    DurationMeter duration_{};
    bool time_threshold_reported_ = false;
    bool time_quota_reported_ = false;
    std::uint32_t time_baseline_s_ = 0; // SinceLastReport: seconds already reported
    std::uint32_t time_threshold_left_ = 0;
    std::uint32_t time_quota_left_ = 0;
};

// Milliseconds on the steady clock, the time base of DurationMeter in the UPF.
std::uint64_t now_ms();

// Thread-safe: the PFCP thread provisions, the ring-buffer thread and the downlink thread count
// and check.
class Meter {
public:
    // ADR-0803: set once at start-up, before any URR is provisioned.
    void set_mode(ReportingMode mode);
    ReportingMode mode() const;
    // Create URR (Session Establishment): a fresh measurement, downlink count 0, latches clear.
    // 0 means "not provisioned" for either value, as in the kernel's urr_state.
    void provision(std::uint32_t teid, std::uint64_t volume_threshold, std::uint64_t volume_quota);
    // Update URR (Session Modification): new values, the counts carried on (TS 29.244 5.2.2.2
    // NOTE 1, the convention ADR-0050 Stage 5 follows for the uplink), latches clear. False when
    // the session has no URR.
    bool update(std::uint32_t teid, std::uint64_t volume_threshold, std::uint64_t volume_quota);
    // One forwarded downlink T-PDU. False when the session has no URR: its traffic is not
    // measured, as for the uplink.
    bool add_downlink(std::uint32_t teid, std::uint64_t octets);
    // One uplink T-PDU received on the userspace N3 path (ADR-0647). False without a URR.
    bool add_uplink(std::uint32_t teid, std::uint64_t octets);
    // Total = `kernel_uplink_octets` + the meter's own uplink and downlink counts against the
    // session's threshold and quota. The
    // quota is checked first and each is reported once until update() re-arms it, mirroring the
    // kernel's urr_state latches.
    std::optional<Crossing> check(std::uint32_t teid, std::uint64_t kernel_uplink_octets);
    // ADR-0805: the time part of the session URR (Create URR / Update URR); false without a URR.
    bool set_time(std::uint32_t teid, const TimeLimits& limits);
    bool update_time(std::uint32_t teid,
                     std::optional<std::uint32_t> threshold_s,
                     std::optional<std::uint32_t> quota_s,
                     std::optional<std::uint32_t> inactivity_detection_s);
    // A packet of the session URR that the meter does not count itself (the kernel-counted
    // uplink): it still starts and keeps the duration measurement running. True when the URR
    // measures duration.
    bool touch(std::uint32_t teid);
    // The sessions whose URR measures duration: a time crossing needs no packet, so the datapath
    // checks these on its tick.
    std::vector<std::uint32_t> duration_teids() const;
    // Session Deletion's Duration Measurement, read before remove_final(); std::nullopt when the
    // URR does not measure duration.
    std::optional<std::uint32_t> final_duration_s(std::uint32_t teid) const;
    // Tests: the clock the meter reads (default: now_ms()).
    void set_clock(std::uint64_t (*clock)());
    std::optional<Counts> counts(std::uint32_t teid) const;
    // Session Deletion: forgets the session and returns what the meter counted.
    std::optional<Counts> remove(std::uint32_t teid);
    // ADR-0803: Session Deletion's Usage Report -- the volumes for `kernel_uplink_octets` plus the
    // meter's counts, as the reporting mode reports them (all of it, or since the last report);
    // forgets the session. std::nullopt when the session has no URR.
    std::optional<Volumes> remove_final(std::uint32_t teid, std::uint64_t kernel_uplink_octets);

private:
    struct State {
        UrrReporting reporting;
        std::uint64_t downlink_octets = 0;
        std::uint64_t uplink_octets = 0; // userspace N3 path only
    };
    mutable std::mutex mutex_;
    ReportingMode mode_ = ReportingMode::Cumulative;
    std::unordered_map<std::uint32_t, State> sessions_;
    std::uint64_t (*clock_)() = &now_ms;
};

} // namespace upf::usage
