// ADR-0646, ADR-0891: the URR volume measurement over both directions
// (nfs/upf/src/usage_meter.hpp), checked against the Volume Threshold and Quota with one-shot
// latches, before a packet is forwarded. Pure logic, no BPF map, no ports.

#include <cstdint>
#include <thread>
#include <vector>

#include "usage_meter.hpp"

#include <gtest/gtest.h>

namespace {
constexpr std::uint32_t kTeid = 0x21;
constexpr bool kUp = true;
constexpr bool kDown = false;
constexpr auto kSinceLast = upf::usage::ReportingMode::SinceLastReport;
using upf::usage::Volumes;
} // namespace

TEST(UpfUsageMeter, BothDirectionsCountTowardTheThreshold) {
    // TS 29.244 V19.6.0 5.2.2.2: 600 uplink + 500 downlink cross a 1000-octet threshold although
    // neither direction alone does. A threshold stops nothing.
    upf::usage::Meter meter;
    meter.provision(kTeid, 1000, 0);
    EXPECT_FALSE(meter.admit(kTeid, kDown, 500).crossing.has_value());
    const auto a = meter.admit(kTeid, kUp, 600);
    EXPECT_TRUE(a.forward);
    ASSERT_TRUE(a.crossing.has_value());
    EXPECT_FALSE(a.crossing->quota_exhausted);
    EXPECT_EQ(a.crossing->volumes, (Volumes{1100, 600, 500}));
    EXPECT_TRUE(meter.admit(kTeid, kUp, 100000).forward);
}

TEST(UpfUsageMeter, ACrossingIsReportedOnceUntilTheUrrIsUpdated) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 1000, 0);
    ASSERT_TRUE(meter.admit(kTeid, kDown, 1000).crossing.has_value());
    EXPECT_FALSE(meter.admit(kTeid, kUp, 50).crossing.has_value());
    // Update URR re-arms with a new threshold; the counts carry on (5.2.2.2 NOTE 1).
    ASSERT_TRUE(meter.update(kTeid, 3000, 0));
    EXPECT_FALSE(meter.admit(kTeid, kDown, 1000).crossing.has_value());
    const auto c = meter.admit(kTeid, kUp, 950).crossing;
    ASSERT_TRUE(c.has_value());
    EXPECT_EQ(c->volumes, (Volumes{3000, 1000, 2000}));
}

// ADR-0891, the rule: never more than the quota. A packet that does not fit is not forwarded and
// not counted, the quota is reported once, and nothing passes until there is a new one.
TEST(UpfUsageMeter, NothingIsForwardedBeyondTheQuota) {
    for (const auto mode : {upf::usage::ReportingMode::Cumulative, kSinceLast}) {
        upf::usage::Meter meter;
        meter.set_mode(mode);
        meter.provision(kTeid, 0, 1000);
        EXPECT_TRUE(meter.admit(kTeid, kDown, 700).forward);
        const auto refused = meter.admit(kTeid, kUp, 301);
        EXPECT_FALSE(refused.forward);
        ASSERT_TRUE(refused.crossing.has_value());
        EXPECT_TRUE(refused.crossing->quota_exhausted);
        EXPECT_EQ(refused.crossing->volumes.total, 700U) << "what was forwarded";
        for (const std::uint64_t octets : {1ULL, 300ULL, 1500ULL}) {
            const auto later = meter.admit(kTeid, kDown, octets);
            EXPECT_FALSE(later.forward) << "the quota is used up";
            EXPECT_FALSE(later.crossing.has_value()) << "and reported already";
        }
        EXPECT_EQ(meter.volumes(kTeid)->total, 700U);
        // A new grant: relative to what was reported, as the SMF computes it in each mode.
        ASSERT_TRUE(meter.update(kTeid, 0, mode == kSinceLast ? 500 : 1200));
        EXPECT_TRUE(meter.admit(kTeid, kDown, 500).forward);
        EXPECT_FALSE(meter.admit(kTeid, kDown, 1).forward);
        EXPECT_EQ(meter.volumes(kTeid)->total, 1200U);
    }
}

TEST(UpfUsageMeter, APacketThatFillsTheQuotaExactlyPassesAndReportsIt) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 900, 1000);
    const auto a = meter.admit(kTeid, kDown, 1000);
    EXPECT_TRUE(a.forward);
    ASSERT_TRUE(a.crossing.has_value());
    // ADR-0669: the quota report covers the threshold that the same packet crossed.
    EXPECT_TRUE(a.crossing->quota_exhausted);
    const auto next = meter.admit(kTeid, kDown, 1);
    EXPECT_FALSE(next.forward);
    EXPECT_FALSE(next.crossing.has_value());
}

TEST(UpfUsageMeter, AThresholdCrossedOnItsOwnIsStillReportedBeforeTheQuota) {
    // ADR-0669 must not swallow a threshold that was crossed by an earlier packet than the quota.
    upf::usage::Meter meter;
    meter.provision(kTeid, 100, 200);
    const auto threshold = meter.admit(kTeid, kDown, 150).crossing;
    ASSERT_TRUE(threshold.has_value());
    EXPECT_FALSE(threshold->quota_exhausted);
    const auto quota = meter.admit(kTeid, kDown, 100).crossing;
    ASSERT_TRUE(quota.has_value());
    EXPECT_TRUE(quota->quota_exhausted);
    EXPECT_EQ(quota->volumes.total, 150U);
}

// The uplink and the downlink have threads of their own.
TEST(UpfUsageMeter, ThreadsTogetherDoNotPassTheQuota) {
    upf::usage::Meter meter;
    constexpr std::uint64_t kQuota = 1'000'000;
    meter.provision(kTeid, 0, kQuota);
    std::vector<std::uint64_t> sent(4, 0);
    {
        std::vector<std::jthread> threads;
        for (std::size_t t = 0; t < sent.size(); ++t) {
            threads.emplace_back([&meter, &mine = sent[t], up = t % 2 == 0] {
                for (int i = 0; i < 1000; ++i) {
                    if (meter.admit(kTeid, up, 1400).forward) {
                        mine += 1400;
                    }
                }
            });
        }
    }
    const auto forwarded = sent[0] + sent[1] + sent[2] + sent[3];
    EXPECT_EQ(forwarded, kQuota / 1400 * 1400);
    EXPECT_EQ(meter.volumes(kTeid)->total, forwarded);
}

TEST(UpfUsageMeter, APacketThatCouldNotBeSentIsGivenBack) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 0, 1000);
    ASSERT_TRUE(meter.admit(kTeid, kUp, 600).forward);
    meter.give_back(kTeid, kUp, 600);
    EXPECT_EQ(meter.volumes(kTeid), (Volumes{0, 0, 0}));
    EXPECT_TRUE(meter.admit(kTeid, kDown, 900).forward);
}

TEST(UpfUsageMeter, ASessionWithoutAUrrIsNotMeasured) {
    upf::usage::Meter meter;
    const auto a = meter.admit(kTeid, kDown, 100);
    EXPECT_TRUE(a.forward);
    EXPECT_FALSE(a.crossing.has_value());
    EXPECT_FALSE(meter.update(kTeid, 1, 1));
    EXPECT_FALSE(meter.volumes(kTeid).has_value());
}

TEST(UpfUsageMeter, ZeroMeansNotProvisioned) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 0, 0);
    const auto a = meter.admit(kTeid, kDown, 1'000'000);
    EXPECT_TRUE(a.forward);
    EXPECT_FALSE(a.crossing.has_value());
    EXPECT_EQ(meter.volumes(kTeid)->downlink, 1'000'000U);
}

TEST(UpfUsageMeter, DeletionReturnsTheUsageAndForgetsTheSession) {
    upf::usage::Meter meter;
    meter.provision(kTeid, 0, 0);
    meter.admit(kTeid, kDown, 70);
    meter.admit(kTeid, kUp, 30);
    EXPECT_EQ(meter.remove_final(kTeid), (Volumes{100, 30, 70}));
    EXPECT_FALSE(meter.remove_final(kTeid).has_value());
    // A new Create URR for a reused TEID starts from zero.
    meter.provision(kTeid, 0, 0);
    EXPECT_EQ(meter.volumes(kTeid), (Volumes{0, 0, 0}));
}

// ADR-0803 (ADR-0793 option B, stage 1): since-last-report, TS 29.244 V19.6.0 5.2.2.3.1.
TEST(UpfUsageMeterSinceLastReport, ReportsCarryTheUsageSinceTheLastReportAndSumToTheTotal) {
    upf::usage::Meter meter;
    meter.set_mode(kSinceLast);
    meter.provision(kTeid, 1000, 0);
    const auto first = meter.admit(kTeid, kDown, 1200).crossing;
    ASSERT_TRUE(first.has_value());
    EXPECT_FALSE(first->quota_exhausted);
    EXPECT_EQ(first->volumes, (Volumes{1200, 0, 1200}));
    // The counts were reset and the threshold re-applied: 900 more is below it again.
    EXPECT_FALSE(meter.admit(kTeid, kDown, 900).crossing.has_value());
    const auto second = meter.admit(kTeid, kUp, 200).crossing;
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->volumes, (Volumes{1100, 200, 900}));
    // Session Deletion: the remainder since the last report, 300.
    meter.admit(kTeid, kDown, 300);
    const auto remainder = meter.remove_final(kTeid);
    ASSERT_TRUE(remainder.has_value());
    EXPECT_EQ(*remainder, (Volumes{300, 0, 300}));
    EXPECT_FALSE(meter.remove_final(kTeid).has_value());
}

TEST(UpfUsageMeterSinceLastReport, ReportedUsageIsSubtractedFromTheQuota) {
    upf::usage::Meter meter;
    meter.set_mode(kSinceLast);
    meter.provision(kTeid, 600, 1000);
    const auto th = meter.admit(kTeid, kDown, 700).crossing;
    ASSERT_TRUE(th.has_value());
    EXPECT_FALSE(th->quota_exhausted);
    EXPECT_EQ(th->volumes.total, 700U);
    // 300 of the quota is left: 300 more use it up, before the re-applied 600 threshold.
    const auto qu = meter.admit(kTeid, kDown, 300);
    EXPECT_TRUE(qu.forward);
    ASSERT_TRUE(qu.crossing.has_value());
    EXPECT_TRUE(qu.crossing->quota_exhausted);
    EXPECT_EQ(qu.crossing->volumes.total, 300U);
    EXPECT_FALSE(meter.admit(kTeid, kDown, 1).forward);
}

TEST(UpfUsageMeterSinceLastReport, AnUpdateIsComparedWithTheCountsSinceTheLastReport) {
    // 5.2.2.3.1, last paragraph: a new threshold for an ongoing measurement is compared with the
    // ongoing counts, i.e. since the last report -- what the SMF's relative re-arm relies on.
    upf::usage::Meter meter;
    meter.set_mode(kSinceLast);
    meter.provision(kTeid, 1000, 0);
    ASSERT_TRUE(meter.admit(kTeid, kDown, 1000).crossing.has_value());
    EXPECT_FALSE(meter.admit(kTeid, kDown, 400).crossing.has_value());
    ASSERT_TRUE(meter.update(kTeid, 500, 0));
    EXPECT_FALSE(meter.check(kTeid).has_value());
    const auto c = meter.admit(kTeid, kDown, 100).crossing;
    ASSERT_TRUE(c.has_value());
    EXPECT_EQ(c->volumes.total, 500U);
}

TEST(UpfUsageMeterSinceLastReport, TheCumulativeModeIsTheDefault) {
    upf::usage::Meter meter;
    EXPECT_EQ(meter.mode(), upf::usage::ReportingMode::Cumulative);
    meter.provision(kTeid, 1000, 0);
    ASSERT_TRUE(meter.admit(kTeid, kDown, 1200).crossing.has_value());
    meter.admit(kTeid, kDown, 300);
    EXPECT_EQ(meter.remove_final(kTeid), (Volumes{1500, 0, 1500}));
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

// The session meter: a packet keeps the time running; the tick check finds a time crossing with no
// packet; the Session Deletion Response reads the duration before the session goes. ADR-0891: after
// the Time Quota no packet passes until there is a new one.
TEST(UpfDurationMeter, MeterTimeCrossingWithoutAPacketAndFinalDuration) {
    upf::usage::Meter meter;
    meter.set_clock(&fake_clock);
    g_fake_now_ms = 1000;
    meter.provision(kTeid, 0, 0);
    ASSERT_TRUE(meter.set_time(kTeid, time_limits(0, 60, 5)));
    EXPECT_EQ(meter.duration_teids(), (std::vector<std::uint32_t>{kTeid}));
    for (std::uint64_t t = 1000; t < 61000; t += 1000) {
        g_fake_now_ms = t;
        ASSERT_TRUE(meter.admit(kTeid, kDown, 160).forward);
    }
    // The 60th second is reached at 61000; checked on the tick, no packet needed.
    g_fake_now_ms = 61500;
    const auto c = meter.check(kTeid);
    ASSERT_TRUE(c.has_value());
    EXPECT_TRUE(c->time_quota);
    EXPECT_EQ(c->duration_s, std::optional<std::uint32_t>(60));
    EXPECT_EQ(c->volumes.downlink, 60U * 160U);
    const auto late = meter.admit(kTeid, kDown, 160);
    EXPECT_FALSE(late.forward);
    EXPECT_FALSE(late.crossing.has_value());
    // The call ends: after the 5 s Inactivity Detection Time the measurement stops at 64 s.
    g_fake_now_ms = 200000;
    EXPECT_EQ(meter.final_duration_s(kTeid), std::optional<std::uint32_t>(64));
    EXPECT_TRUE(meter.update_time(kTeid, std::nullopt, 120, std::nullopt));
    EXPECT_FALSE(meter.check(kTeid).has_value()); // 64 s < the new 120 s quota
    EXPECT_TRUE(meter.admit(kTeid, kDown, 160).forward);
}

TEST(UpfDurationMeter, APacketAfterTheTimeQuotaIsNotForwardedAndReportsIt) {
    upf::usage::Meter meter;
    meter.set_clock(&fake_clock);
    g_fake_now_ms = 0;
    meter.provision(kTeid, 0, 0);
    ASSERT_TRUE(meter.set_time(kTeid, time_limits(0, 60, 0)));
    ASSERT_TRUE(meter.admit(kTeid, kUp, 160).forward);
    g_fake_now_ms = 60000;
    const auto a = meter.admit(kTeid, kUp, 160);
    EXPECT_FALSE(a.forward);
    ASSERT_TRUE(a.crossing.has_value());
    EXPECT_TRUE(a.crossing->time_quota);
    EXPECT_EQ(meter.volumes(kTeid)->total, 160U);
}
