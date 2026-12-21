// ADR-0646: the URR volume measurement over both directions (nfs/upf/src/usage_meter.hpp) -- the
// uplink count read from the kernel plus the userspace downlink count, checked against the Volume
// Threshold and Quota with one-shot latches. Pure logic, no BPF map, no ports.

#include <cstdint>

#include "usage_meter.hpp"

#include <gtest/gtest.h>

namespace {
constexpr std::uint32_t kTeid = 0x21;
} // namespace

TEST(UpfUsageMeter, DownlinkOctetsCountTowardTheThreshold) {
    // TS 29.244 V19.6.0 5.2.2.2: the measurement covers both directions; 600 uplink + 500
    // downlink crosses a 1000-octet threshold although neither direction alone does.
    upf::usage::Meter meter;
    meter.provision(kTeid, 1000, 0);
    ASSERT_TRUE(meter.add_downlink(kTeid, 500));
    EXPECT_FALSE(meter.check(kTeid, 400).has_value());
    const auto c = meter.check(kTeid, 600);
    ASSERT_TRUE(c.has_value());
    EXPECT_FALSE(c->quota_exhausted);
    EXPECT_EQ(c->volumes, (upf::usage::Volumes{1100, 600, 500}));
}

TEST(UpfUsageMeter, ACrossingIsReportedOnceUntilTheUrrIsUpdated) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 1000, 0);
    meter.add_downlink(kTeid, 1000);
    ASSERT_TRUE(meter.check(kTeid, 0).has_value());
    // The kernel's own event for the same crossing, or the next packet: no second report.
    EXPECT_FALSE(meter.check(kTeid, 50).has_value());
    // Update URR re-arms with a new threshold; the counts carry on (5.2.2.2 NOTE 1).
    ASSERT_TRUE(meter.update(kTeid, 3000, 0));
    meter.add_downlink(kTeid, 1000);
    EXPECT_FALSE(meter.check(kTeid, 50).has_value());
    const auto c = meter.check(kTeid, 1000);
    ASSERT_TRUE(c.has_value());
    EXPECT_EQ(c->volumes.downlink, 2000u);
    EXPECT_EQ(c->volumes.total, 3000u);
}

TEST(UpfUsageMeter, TheQuotaIsCheckedBeforeTheThreshold) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 100, 200);
    meter.add_downlink(kTeid, 250);
    const auto first = meter.check(kTeid, 0);
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->quota_exhausted);
    // ADR-0669: the quota report covers the threshold the same packet crossed, so there is no
    // second, near-empty threshold report on the next check (as in gtpu_decap.bpf.c). Before,
    // the 500-UE run saw a +52-octet Update after every quota report.
    EXPECT_FALSE(meter.check(kTeid, 0).has_value());
}

TEST(UpfUsageMeter, AThresholdCrossedOnItsOwnIsStillReportedBeforeTheQuota) {
    // ADR-0669 must not swallow a threshold that was crossed by an earlier packet than the quota.
    upf::usage::Meter meter;
    meter.provision(kTeid, 100, 200);
    meter.add_downlink(kTeid, 150);
    const auto threshold = meter.check(kTeid, 0);
    ASSERT_TRUE(threshold.has_value());
    EXPECT_FALSE(threshold->quota_exhausted);
    meter.add_downlink(kTeid, 100);
    const auto quota = meter.check(kTeid, 0);
    ASSERT_TRUE(quota.has_value());
    EXPECT_TRUE(quota->quota_exhausted);
    EXPECT_FALSE(meter.check(kTeid, 0).has_value());
}

TEST(UpfUsageMeter, ASessionWithoutAUrrIsNotMeasured) {
    upf::usage::Meter meter;
    EXPECT_FALSE(meter.add_downlink(kTeid, 100));
    EXPECT_FALSE(meter.check(kTeid, 100).has_value());
    EXPECT_FALSE(meter.update(kTeid, 1, 1));
    EXPECT_FALSE(meter.counts(kTeid).has_value());
}

TEST(UpfUsageMeter, ZeroMeansNotProvisioned) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 0, 0);
    meter.add_downlink(kTeid, 1'000'000);
    EXPECT_FALSE(meter.check(kTeid, 1'000'000).has_value());
    EXPECT_EQ(meter.counts(kTeid)->downlink, 1'000'000u);
}

TEST(UpfUsageMeter, DeletionReturnsTheDownlinkCountAndForgetsTheSession) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 0, 0);
    meter.add_downlink(kTeid, 70);
    meter.add_downlink(kTeid, 30);
    EXPECT_EQ(meter.remove(kTeid), (upf::usage::Counts{0, 100}));
    EXPECT_FALSE(meter.remove(kTeid).has_value());
    // A new Create URR for a reused TEID starts from zero.
    meter.provision(kTeid, 0, 0);
    EXPECT_EQ(meter.counts(kTeid), (upf::usage::Counts{0, 0}));
}

TEST(UpfUsageMeter, TheUserspaceUplinkAddsToTheKernelUplink) {
    // ADR-0647: T-PDUs received on the userspace N3 socket never pass the XDP program.
    upf::usage::Meter meter;
    meter.provision(kTeid, 1000, 0);
    ASSERT_TRUE(meter.add_uplink(kTeid, 300));
    meter.add_downlink(kTeid, 200);
    EXPECT_FALSE(meter.check(kTeid, 400).has_value()); // 400 + 300 + 200 = 900
    const auto c = meter.check(kTeid, 500);
    ASSERT_TRUE(c.has_value());
    EXPECT_EQ(c->volumes, (upf::usage::Volumes{1000, 800, 200}));
    EXPECT_EQ(meter.remove(kTeid), (upf::usage::Counts{300, 200}));
    EXPECT_FALSE(meter.add_uplink(kTeid, 1));
}

// ADR-0803 (ADR-0793 option B, stage 1): since-last-report, TS 29.244 V19.6.0 5.2.2.3.1. The first
// three tests fail when UrrReporting always takes its cumulative path (the ADR-0071 behaviour),
// checked on 2026-12-14.
namespace {
constexpr auto kSinceLast = upf::usage::ReportingMode::SinceLastReport;
} // namespace

TEST(UpfUsageMeterSinceLastReport, ReportsCarryTheUsageSinceTheLastReportAndSumToTheTotal) {
    upf::usage::Meter meter;
    meter.set_mode(kSinceLast);
    meter.provision(kTeid, 1000, 0);
    meter.add_downlink(kTeid, 1200);
    const auto first = meter.check(kTeid, 0);
    ASSERT_TRUE(first.has_value());
    EXPECT_FALSE(first->quota_exhausted);
    EXPECT_EQ(first->volumes, (upf::usage::Volumes{1200, 0, 1200}));
    // The counts were reset and the threshold re-applied: 900 more is below it again.
    meter.add_downlink(kTeid, 900);
    EXPECT_FALSE(meter.check(kTeid, 0).has_value());
    // 200 more (100 of them uplink, read from the kernel) reaches it: the report carries 1100.
    meter.add_downlink(kTeid, 100);
    const auto second = meter.check(kTeid, 100);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->volumes, (upf::usage::Volumes{1100, 100, 1000}));
    // Session Deletion: the remainder since the last report, 300.
    meter.add_downlink(kTeid, 300);
    const auto remainder = meter.remove_final(kTeid, 100);
    ASSERT_TRUE(remainder.has_value());
    EXPECT_EQ(*remainder, (upf::usage::Volumes{300, 0, 300}));
    // The reports and the remainder add up to the session's usage, 2600.
    EXPECT_EQ(first->volumes.total + second->volumes.total + remainder->total, 2600u);
    EXPECT_FALSE(meter.remove_final(kTeid, 0).has_value());
}

TEST(UpfUsageMeterSinceLastReport, ReportedUsageIsSubtractedFromTheQuota) {
    upf::usage::Meter meter;
    meter.set_mode(kSinceLast);
    meter.provision(kTeid, 600, 1000);
    meter.add_downlink(kTeid, 700);
    const auto th = meter.check(kTeid, 0);
    ASSERT_TRUE(th.has_value());
    EXPECT_FALSE(th->quota_exhausted);
    EXPECT_EQ(th->volumes.total, 700u);
    // 300 of the quota is left: 300 more exhausts it, before the re-applied 600 threshold.
    meter.add_downlink(kTeid, 300);
    const auto qu = meter.check(kTeid, 0);
    ASSERT_TRUE(qu.has_value());
    EXPECT_TRUE(qu->quota_exhausted);
    EXPECT_EQ(qu->volumes.total, 300u);
}

TEST(UpfUsageMeterSinceLastReport, AnUpdateIsComparedWithTheCountsSinceTheLastReport) {
    // 5.2.2.3.1, last paragraph: a new threshold for an ongoing measurement is compared with the
    // ongoing counts, i.e. since the last report -- what the SMF's relative re-arm relies on.
    upf::usage::Meter meter;
    meter.set_mode(kSinceLast);
    meter.provision(kTeid, 1000, 0);
    meter.add_downlink(kTeid, 1000);
    ASSERT_TRUE(meter.check(kTeid, 0).has_value());
    meter.add_downlink(kTeid, 400);
    ASSERT_TRUE(meter.update(kTeid, 500, 0));
    EXPECT_FALSE(meter.check(kTeid, 0).has_value());
    meter.add_downlink(kTeid, 100);
    const auto c = meter.check(kTeid, 0);
    ASSERT_TRUE(c.has_value());
    EXPECT_EQ(c->volumes.total, 500u);
}

TEST(UpfUsageMeterSinceLastReport, TheCumulativeModeIsUnchangedAndStaysTheDefault) {
    upf::usage::Meter meter;
    EXPECT_EQ(meter.mode(), upf::usage::ReportingMode::Cumulative);
    meter.provision(kTeid, 1000, 0);
    meter.add_downlink(kTeid, 1200);
    ASSERT_TRUE(meter.check(kTeid, 0).has_value());
    meter.add_downlink(kTeid, 300);
    // The whole session's usage at deletion.
    EXPECT_EQ(meter.remove_final(kTeid, 0), (upf::usage::Volumes{1500, 0, 1500}));
    EXPECT_EQ(upf::usage::parse_reporting_mode("since_last_report"), kSinceLast);
    EXPECT_FALSE(upf::usage::parse_reporting_mode("delta").has_value());
}

// ---- ADR-0806: duration measurement (TS 29.244 V19.6.0 5.2.2.2.1, 8.2.45) ----

namespace {
std::uint64_t g_fake_now_ms = 0;
std::uint64_t fake_clock() {
    return g_fake_now_ms;
}
upf::usage::TimeLimits
time_limits(std::uint32_t threshold_s, std::uint32_t quota_s, std::uint32_t idt_s) {
    return upf::usage::TimeLimits{true, threshold_s, quota_s, idt_s};
}
} // namespace

// "the UP function shall start time metering when the first packet is received"; with no
// Inactivity Detection Time "the time measurement shall be performed continuously".
TEST(UpfDurationMeter, StartsAtTheFirstPacketAndRunsContinuouslyWithoutAnIdt) {
    upf::usage::DurationMeter d;
    EXPECT_EQ(d.elapsed_ms(5000), 0u);
    d.on_packet(1000);
    EXPECT_EQ(d.elapsed_ms(61000), 60000u);
}

// "suspend the time measurement when no packets are received during the provisioned Inactivity
// Detection Time ... resumed ... when subsequent traffic is received": a silence counts as the
// IDT, not as its whole length (the reading disclosed in usage_meter.hpp).
TEST(UpfDurationMeter, AnInactivityDetectionTimeSuspendsTheMeasurement) {
    upf::usage::DurationMeter d;
    d.set_inactivity_detection_s(2, 0);
    d.on_packet(0);
    d.on_packet(1000);
    EXPECT_EQ(d.elapsed_ms(1500), 1500u);
    EXPECT_EQ(d.elapsed_ms(10000), 3000u); // 0..1000 plus the 2 s after the last packet
    d.on_packet(20000);                    // resumed
    EXPECT_EQ(d.elapsed_ms(20500), 3500u);
}

// Cumulative: TIMTH at the Time Threshold, TIMQU at the Time Quota, each once, with the Duration
// Measurement in seconds.
TEST(UpfDurationMeter, CumulativeTimeThresholdThenTimeQuota) {
    upf::usage::UrrReporting r(0, 0);
    r.set_time(time_limits(54, 60, 0), 0);
    r.on_packet(0);
    const upf::usage::Volumes v{100, 100, 0};
    EXPECT_FALSE(r.evaluate_at(v, upf::usage::ReportingMode::Cumulative, 53999).has_value());
    const auto th = r.evaluate_at(v, upf::usage::ReportingMode::Cumulative, 54000);
    ASSERT_TRUE(th.has_value());
    EXPECT_TRUE(th->time_threshold);
    EXPECT_FALSE(th->time_quota);
    EXPECT_FALSE(th->quota_exhausted);
    EXPECT_FALSE(th->volume_threshold);
    EXPECT_EQ(th->duration_s, std::optional<std::uint32_t>(54));
    EXPECT_FALSE(r.evaluate_at(v, upf::usage::ReportingMode::Cumulative, 59000).has_value());
    const auto qu = r.evaluate_at(v, upf::usage::ReportingMode::Cumulative, 60000);
    ASSERT_TRUE(qu.has_value());
    EXPECT_TRUE(qu->time_quota);
    EXPECT_EQ(qu->duration_s, std::optional<std::uint32_t>(60));
    EXPECT_FALSE(r.evaluate_at(v, upf::usage::ReportingMode::Cumulative, 90000).has_value());
    EXPECT_EQ(r.final_duration_s(upf::usage::ReportingMode::Cumulative, 90000),
              std::optional<std::uint32_t>(90));
}

// Since-last-report (5.2.2.3.1): the report resets the time count, the threshold is re-applied,
// and the Session Deletion Response carries the seconds since the last report.
TEST(UpfDurationMeter, SinceLastReportResetsTheTimeCount) {
    upf::usage::UrrReporting r(0, 0);
    r.set_time(time_limits(30, 0, 0), 0);
    r.on_packet(0);
    const upf::usage::Volumes v{100, 100, 0};
    const auto first = r.evaluate_at(v, upf::usage::ReportingMode::SinceLastReport, 30000);
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->time_threshold);
    EXPECT_EQ(first->duration_s, std::optional<std::uint32_t>(30));
    EXPECT_FALSE(r.evaluate_at(v, upf::usage::ReportingMode::SinceLastReport, 59000).has_value());
    const auto second = r.evaluate_at(v, upf::usage::ReportingMode::SinceLastReport, 60000);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->duration_s, std::optional<std::uint32_t>(30));
    EXPECT_EQ(r.final_duration_s(upf::usage::ReportingMode::SinceLastReport, 70000),
              std::optional<std::uint32_t>(10));
}

// A volume-only URR reports no Duration Measurement, and a Volume Threshold report says VOLTH.
TEST(UpfDurationMeter, AVolumeOnlyUrrHasNoDuration) {
    upf::usage::UrrReporting r(900, 1000);
    const auto c = r.evaluate_at({950, 950, 0}, upf::usage::ReportingMode::Cumulative, 5000);
    ASSERT_TRUE(c.has_value());
    EXPECT_TRUE(c->volume_threshold);
    EXPECT_FALSE(c->duration_s.has_value());
    EXPECT_FALSE(r.final_duration_s(upf::usage::ReportingMode::Cumulative, 5000).has_value());
}

// The session meter: a packet the kernel counted (touch) or the meter counted keeps the time
// running; the tick check finds a time crossing with no packet; the Session Deletion Response
// reads the duration before the session goes.
TEST(UpfDurationMeter, MeterTimeCrossingWithoutAPacketAndFinalDuration) {
    upf::usage::Meter meter;
    meter.set_clock(&fake_clock);
    g_fake_now_ms = 1000;
    meter.provision(kTeid, 0, 0);
    EXPECT_FALSE(meter.touch(kTeid)); // not measuring duration yet
    ASSERT_TRUE(meter.set_time(kTeid, time_limits(0, 60, 5)));
    EXPECT_EQ(meter.duration_teids(), (std::vector<std::uint32_t>{kTeid}));
    EXPECT_TRUE(meter.touch(kTeid));
    for (std::uint64_t t = 1000; t <= 61000; t += 1000) {
        g_fake_now_ms = t;
        ASSERT_TRUE(meter.add_downlink(kTeid, 160));
    }
    // The 60th second is reached at 61000; checked on the tick, no packet needed.
    g_fake_now_ms = 61500;
    const auto c = meter.check(kTeid, 0);
    ASSERT_TRUE(c.has_value());
    EXPECT_TRUE(c->time_quota);
    EXPECT_EQ(c->duration_s, std::optional<std::uint32_t>(60));
    EXPECT_EQ(c->volumes.downlink, 61u * 160u);
    // The call ends: after the 5 s Inactivity Detection Time the measurement stops at 65 s.
    g_fake_now_ms = 200000;
    EXPECT_EQ(meter.final_duration_s(kTeid), std::optional<std::uint32_t>(65));
    EXPECT_TRUE(meter.update_time(kTeid, std::nullopt, 120, std::nullopt));
    EXPECT_FALSE(meter.check(kTeid, 0).has_value()); // 65 s < the new 120 s quota
}
