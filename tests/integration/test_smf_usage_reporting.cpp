// ADR-0803 (ADR-0793 option B, stage 1): the SMF's usage reporting arithmetic
// (nfs/smf/src/usage_reporting.hpp). Pure logic, no ports.

#include <cstdint>
#include <string>

#include "usage_reporting.hpp"

#include <gtest/gtest.h>

using smf::usage::ReportingMode;
using smf::usage::UrrLimits;

TEST(SmfUsageReporting, CumulativeReArmsAboveTheRunningTotal) {
    // ADR-0050 stage 5, unchanged: 5000 reported, 1000 granted -> 5900 / 6000.
    EXPECT_EQ(smf::usage::rearm_after_grant(ReportingMode::Cumulative, 5000, 1000),
              (UrrLimits{5900, 6000}));
    EXPECT_EQ(smf::usage::rearm_after_failed_update(ReportingMode::Cumulative, 5000),
              (UrrLimits{5001, 5001}));
}

TEST(SmfUsageReporting, SinceLastReportReArmsRelativeToTheResetCount) {
    // TS 29.244 V19.6.0 5.2.2.3.1: the UP function compares new values with its counts since the
    // last report, so the threshold and quota are the grant's 90% and 100%, not above 5000.
    EXPECT_EQ(smf::usage::rearm_after_grant(ReportingMode::SinceLastReport, 5000, 1000),
              (UrrLimits{900, 1000}));
    EXPECT_EQ(smf::usage::rearm_after_failed_update(ReportingMode::SinceLastReport, 5000),
              (UrrLimits{1, 1}));
}

// ADR-0826: an answer without a grant; the next report comes one step later, not never.
TEST(SmfUsageReporting, WithoutAGrantTheUsageIsReportedAgainAfterTheStep) {
    EXPECT_EQ(smf::usage::rearm_without_grant(ReportingMode::Cumulative, 5000, 700),
              (UrrLimits{5700, 5700}));
    EXPECT_EQ(smf::usage::rearm_without_grant(ReportingMode::SinceLastReport, 5000, 700),
              (UrrLimits{700, 700}));
}

TEST(SmfUsageReporting, AnUnchargedIntervalIsCarriedOnceToTheSessionsNextRequest) {
    smf::usage::CarryForward carry;
    carry.add("ref-1", 700);
    carry.add("ref-1", 300);
    carry.add("ref-2", 0); // nothing to carry is not stored
    EXPECT_EQ(carry.size(), 1u);
    EXPECT_EQ(carry.take("ref-1"), 1000u);
    EXPECT_EQ(carry.take("ref-1"), 0u);
    EXPECT_EQ(carry.take("ref-2"), 0u);
}

TEST(SmfUsageReporting, TheModeParsesOnlyItsTwoValues) {
    EXPECT_EQ(smf::usage::parse_reporting_mode("cumulative"), ReportingMode::Cumulative);
    EXPECT_EQ(smf::usage::parse_reporting_mode("since_last_report"),
              ReportingMode::SinceLastReport);
    EXPECT_FALSE(smf::usage::parse_reporting_mode("").has_value());
}

// ADR-0806: the time re-arm follows the volume rules -- 90% threshold, the grant as quota;
// cumulative above the reported Duration Measurement, since-last-report relative to the reset
// count; one second on after an Update that got no answer.
TEST(SmfUsageReporting, TimeRearmAfterGrant) {
    using smf::usage::ReportingMode;
    EXPECT_EQ(smf::usage::rearm_time_after_grant(ReportingMode::Cumulative, 300, 60),
              (smf::usage::TimeRearm{354, 360}));
    EXPECT_EQ(smf::usage::rearm_time_after_grant(ReportingMode::SinceLastReport, 300, 60),
              (smf::usage::TimeRearm{54, 60}));
    EXPECT_EQ(smf::usage::rearm_time_after_failed_update(ReportingMode::Cumulative, 300),
              (smf::usage::TimeRearm{301, 301}));
    EXPECT_EQ(smf::usage::rearm_time_after_failed_update(ReportingMode::SinceLastReport, 300),
              (smf::usage::TimeRearm{1, 1}));
    // ADR-0806 with ADR-0826: nothing granted, a duration URR reports again `step` seconds on.
    EXPECT_EQ(smf::usage::rearm_time_without_grant(ReportingMode::Cumulative, 300, 60),
              (smf::usage::TimeRearm{360, 360}));
    EXPECT_EQ(smf::usage::rearm_time_without_grant(ReportingMode::SinceLastReport, 300, 60),
              (smf::usage::TimeRearm{60, 60}));
    EXPECT_EQ(smf::usage::rearm_time_without_grant(ReportingMode::Cumulative, 0xFFFFFFF0U, 60),
              (smf::usage::TimeRearm{0xFFFFFFFFU, 0xFFFFFFFFU}));
    // Saturates instead of wrapping the Unsigned32 field.
    EXPECT_EQ(smf::usage::rearm_time_after_grant(ReportingMode::Cumulative, 0xFFFFFFF0U, 60),
              (smf::usage::TimeRearm{0xFFFFFFFFU, 0xFFFFFFFFU}));
}

TEST(SmfUsageReporting, CarryForwardKeepsSecondsApartFromOctets) {
    smf::usage::CarryForward carry;
    carry.add("ref", 100);
    carry.add_seconds("ref", 30);
    carry.add_seconds("ref", 12);
    EXPECT_EQ(carry.take("ref"), 100u);
    EXPECT_EQ(carry.take_seconds("ref"), 42u);
    EXPECT_EQ(carry.take_seconds("ref"), 0u);
}
