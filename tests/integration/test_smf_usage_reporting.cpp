// ADR-0803 (ADR-0793 option B, stage 1): the SMF's usage reporting arithmetic
// (nfs/smf/src/usage_reporting.hpp). Pure logic, no ports.

#include <cstdint>
#include <map>
#include <string>
#include <utility>

#include "usage_reporting.hpp"

#include <gtest/gtest.h>

using smf::usage::ReportingMode;
using smf::usage::UrrLimits;

TEST(SmfUsageReporting, CumulativeReArmsAboveTheRunningTotal) {
    // ADR-0050 stage 5, unchanged: 5000 reported, 1000 granted -> 5900 / 6000.
    EXPECT_EQ(smf::usage::rearm_after_grant(ReportingMode::Cumulative, 5000, 1000),
              (UrrLimits{5900, 6000}));
}

TEST(SmfUsageReporting, SinceLastReportReArmsRelativeToTheResetCount) {
    // TS 29.244 V19.6.0 5.2.2.3.1: the UP function compares new values with its counts since the
    // last report, so the threshold and quota are the grant's 90% and 100%, not above 5000.
    EXPECT_EQ(smf::usage::rearm_after_grant(ReportingMode::SinceLastReport, 5000, 1000),
              (UrrLimits{900, 1000}));
}

// ADR-0891: a service authorized without units is reported every step and has no quota to run into.
TEST(SmfUsageReporting, WithoutUnitsTheUsageIsReportedEveryStepAndNotStopped) {
    const auto no_limit = smf::usage::without_limit(700);
    EXPECT_EQ(smf::usage::volume_threshold(no_limit), 700U);
    const auto cumulative =
        smf::usage::rearm_after_grant(ReportingMode::Cumulative, 5000, no_limit);
    EXPECT_EQ(cumulative.volume_threshold, 5700U);
    EXPECT_GT(cumulative.volume_quota, smf::usage::kNoVolumeLimit);
    const auto since_last =
        smf::usage::rearm_after_grant(ReportingMode::SinceLastReport, 5000, no_limit);
    EXPECT_EQ(since_last.volume_threshold, 700U);
    EXPECT_GT(since_last.volume_quota, smf::usage::kNoVolumeLimit);
}

// ADR-0891: the next grant is asked for at quota_threshold_percent of this one.
TEST(SmfUsageReporting, TheThresholdIsASetting) {
    const auto before = std::exchange(smf::usage::threshold_percent, 80U);
    EXPECT_EQ(smf::usage::rearm_after_grant(ReportingMode::Cumulative, 5000, 1001),
              (UrrLimits{5800, 6001}));
    EXPECT_EQ(smf::usage::volume_threshold(smf::usage::kNoVolumeLimit),
              smf::usage::kNoVolumeLimit / 5 * 4 + 3);
    EXPECT_EQ(smf::usage::time_threshold(60), 48U);
    smf::usage::threshold_percent = before;
}

// ADR-0891: the URRs of one rating group together do not get more than its grant.
TEST(SmfUsageReporting, TheUrrsOfARatingGroupShareItsGrant) {
    std::map<std::int64_t, std::uint64_t> octets{{1, 1000}, {2, 1001}, {3, 500}};
    smf::usage::share_grants(octets, {{1, 1}, {2, 3}});
    EXPECT_EQ(octets, (std::map<std::int64_t, std::uint64_t>{{1, 1000}, {2, 333}, {3, 500}}));
}

TEST(SmfUsageReporting, TheModeParsesOnlyItsTwoValues) {
    EXPECT_EQ(smf::usage::parse_reporting_mode("cumulative"), ReportingMode::Cumulative);
    EXPECT_EQ(smf::usage::parse_reporting_mode("since_last_report"),
              ReportingMode::SinceLastReport);
    EXPECT_FALSE(smf::usage::parse_reporting_mode("").has_value());
}

// ADR-0806: the time re-arm follows the volume rules -- 90% threshold, the grant as quota;
// cumulative above the reported Duration Measurement, since-last-report relative to the reset
// count.
TEST(SmfUsageReporting, TimeRearmAfterGrant) {
    using smf::usage::ReportingMode;
    EXPECT_EQ(smf::usage::rearm_time_after_grant(ReportingMode::Cumulative, 300, 60),
              (smf::usage::TimeRearm{354, 360}));
    EXPECT_EQ(smf::usage::rearm_time_after_grant(ReportingMode::SinceLastReport, 300, 60),
              (smf::usage::TimeRearm{54, 60}));
    // ADR-0891: authorized without units.
    EXPECT_EQ(smf::usage::rearm_time_without_limit(ReportingMode::Cumulative, 300, 60),
              (smf::usage::TimeRearm{360, 0xFFFFFFFFU}));
    EXPECT_EQ(smf::usage::rearm_time_without_limit(ReportingMode::SinceLastReport, 300, 60),
              (smf::usage::TimeRearm{60, 0xFFFFFFFFU}));
    // Saturates instead of wrapping the Unsigned32 field.
    EXPECT_EQ(smf::usage::rearm_time_after_grant(ReportingMode::Cumulative, 0xFFFFFFF0U, 60),
              (smf::usage::TimeRearm{0xFFFFFFFFU, 0xFFFFFFFFU}));
}
