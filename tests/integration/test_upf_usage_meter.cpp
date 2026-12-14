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

// ADR-0802 (ADR-0793 option B, stage 1): since-last-report, TS 29.244 V19.6.0 5.2.2.3.1. Each
// expectation below fails in the cumulative mode (the ADR-0071 behaviour), checked by running
// these tests with kMode set to Cumulative.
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
