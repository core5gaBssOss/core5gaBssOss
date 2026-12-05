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
