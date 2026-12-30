// ADR-0885: usage of a subscriber as a series the model of the MTLF can learn, and what is abnormal
// against it (TS 23.288 6.7.5).
#include "usage_model.hpp"

#include <gtest/gtest.h>

using namespace nwdaf;

namespace {
constexpr std::int64_t kWindow = 300;
constexpr std::int64_t kNow = 300 * 1000;

UsageSeries steady(const char* supi, double octets, int windows = 20) {
    UsageSeries s{supi, "internet", kNow - windows * kWindow, {}};
    for (int i = 1; i <= windows; ++i) {
        s.octets[kNow - i * kWindow] = octets;
    }
    return s;
}

// The model that says: like the window before.
std::optional<double> as_before(const NfLoadFeatures& f) {
    return f[kNfLoadLags - 1];
}

UsageRule rule() {
    return {.ratio = 5, .floor_octets = 1e6, .max_level = 10, .confidence = 90, .max_reported = 10};
}
} // namespace

TEST(NwdafUsageModel, ALevelStandsForAnAmount) {
    EXPECT_EQ(usage_level(0), 0);
    EXPECT_EQ(usage_level(1e6), 48);
    EXPECT_EQ(usage_level(1e7), 56);
    EXPECT_EQ(usage_level(1e30), 100);
    for (const double octets : {1e3, 5e6, 2e9}) {
        EXPECT_NEAR(usage_octets(usage_level(octets)) / octets, 1, 0.16);
    }
}

TEST(NwdafUsageModel, IdleWindowsCountAndAYoungSeriesHasNoHistory) {
    auto s = steady("imsi-1", 1e6);
    s.octets.erase(kNow - 2 * kWindow);
    const auto history = usage_history(s, kNow, kWindow);
    ASSERT_EQ(history.size(), kNfLoadLags);
    EXPECT_EQ(history[kNfLoadLags - 2].load, 0);
    EXPECT_FALSE(history[kNfLoadLags - 2].registered);
    EXPECT_EQ(history[kNfLoadLags - 1].load, 48);
    EXPECT_TRUE(usage_history(steady("imsi-1", 1e6, 1), kNow, kWindow).empty());
}

TEST(NwdafUsageModel, TheTrainingDataNamesNobodyAndMarksTheNewestPart) {
    const auto series =
        usage_training_series({steady("imsi-1", 1e6)}, kWindow, kNow - 4 * kWindow, kNow);
    EXPECT_EQ(series.dump().find("imsi"), std::string::npos);
    ASSERT_EQ(series.size(), 1U);
    const auto& run = series.begin().value();
    ASSERT_EQ(run.size(), 20U);
    EXPECT_FALSE(run[15].contains("test"));
    EXPECT_TRUE(run[16].value("test", false));
}

TEST(NwdafUsageModel, TheNewestPartGoesByHowMuchThereIs) {
    auto s = steady("imsi-1", 1e6, 10);
    s.octets[0] = 1e6; // a single record of long ago does not move it
    const auto from = newest_part({s}, 5);
    EXPECT_GT(from, kNow - 3 * kWindow);
    EXPECT_LE(from, kNow - 2 * kWindow);
    EXPECT_EQ(newest_part({}, 5), 0);
}

TEST(NwdafUsageModel, ALongIdleTimeSplitsTheSeries) {
    auto s = steady("imsi-1", 1e6, 100);
    for (int i = 40; i < 60; ++i) {
        s.octets.erase(kNow - i * kWindow);
    }
    const auto series = usage_training_series({s}, kWindow, kNow, kNow);
    EXPECT_EQ(series.size(), 2U);
    for (const auto& run : series) {
        EXPECT_LE(run.size(), 41U + kNfLoadLags + 1);
    }
}

// The feature store leaves out what is shorter: it would take the place of a series to learn from.
TEST(NwdafUsageModel, ASeriesIsWorthReadingWhenItIsLongEnoughToTrainOn) {
    for (std::int64_t apart = 0; apart < 12; ++apart) {
        UsageSeries s{.subscriber = "imsi-1", .dnn = "internet", .first_start = 0, .octets = {}};
        s.octets[kNow - 20 * kWindow] = 1e6;
        s.octets[kNow - (20 - apart) * kWindow] = 1e6;
        EXPECT_EQ(!usage_training_series({s}, kWindow, kNow, kNow).empty(),
                  apart * kWindow >= trainable_span(kWindow))
            << apart;
    }
}

TEST(NwdafUsageModel, ManyTimesTheExpectedUsageIsAbnormal) {
    auto high = steady("imsi-high", 2e6);
    high.octets[kNow] = 2e8; // still running
    auto low = steady("imsi-low", 2e6);
    low.octets[kNow] = 4e6;
    auto heavy = steady("imsi-heavy", 2e8); // as always
    heavy.octets[kNow] = 2e8;
    const auto found = judge_usage({low, heavy, high}, kNow, kWindow, as_before, rule());
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found[0].supis->front(), "imsi-high");
    EXPECT_EQ(found[0].dnn, "internet");
    EXPECT_EQ(found[0].confidence, 90);
    EXPECT_EQ(found[0].excep.excepId.value, "UNEXPECTED_LARGE_RATE_FLOW");
    EXPECT_EQ(found[0].excep.excepLevel, 10);
}

TEST(NwdafUsageModel, LittleUsageIsNeverAbnormalAndNoPredictionIsNoFinding) {
    auto s = steady("imsi-1", 100);
    s.octets[kNow] = 4e6; // 40000 times as much, below 5 times the floor
    EXPECT_TRUE(judge_usage({s}, kNow, kWindow, as_before, rule()).empty());
    s.octets[kNow] = 6e6;
    EXPECT_EQ(judge_usage({s}, kNow, kWindow, as_before, rule()).size(), 1U);
    const auto none = [](const NfLoadFeatures&) { return std::optional<double>{}; };
    EXPECT_TRUE(judge_usage({s}, kNow, kWindow, none, rule()).empty());
}

TEST(NwdafUsageModel, TheLargestAreReportedWhenThereAreTooMany) {
    std::vector<UsageSeries> usage;
    for (int i = 0; i < 20; ++i) {
        usage.push_back(steady(("imsi-" + std::to_string(i)).c_str(), 1e6));
        usage.back().octets[kNow] = 1e7 * (i + 1);
    }
    const auto found = judge_usage(usage, kNow, kWindow, as_before, rule());
    ASSERT_EQ(found.size(), 10U);
    EXPECT_EQ(found[0].supis->front(), "imsi-19");
}
