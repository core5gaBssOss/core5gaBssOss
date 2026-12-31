// ADR-0833: policy counters as configured, and the status a given spending has. TS 23.503: the
// number of statuses is one more than the number of limits.

#include "policy_counter.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json counters(json limits, const std::string& period = "month") {
    return {{"policy_counters",
             json::array({{{"policyCounterId", "data"},
                           {"baseStatus", "active"},
                           {"period", period},
                           {"limits", std::move(limits)}}})}};
}

} // namespace

TEST(PolicyCounter, EachLimitStartsItsStatus) {
    std::string error;
    const auto parsed = chf::parse_policy_counters(
        counters({{{"spend", 0.3}, {"status", "near"}}, {{"spend", 10}, {"status", "over"}}}),
        error);
    ASSERT_TRUE(parsed.has_value()) << error;
    const auto& counter = parsed->at(0);
    EXPECT_EQ(counter.status_at(-1), "active");
    EXPECT_EQ(counter.status_at(chf::to_micro(0.2)), "active");
    // 0.1 three times is exactly 0.3 in micro-units; as doubles it would not be.
    EXPECT_EQ(counter.status_at(3 * chf::to_micro(0.1)), "near");
    EXPECT_EQ(counter.status_at(chf::to_micro(9.99)), "near");
    EXPECT_EQ(counter.status_at(chf::to_micro(10)), "over");
}

TEST(PolicyCounter, AMonthlyCounterRestartsInUtc) {
    chf::PolicyCounter counter;
    EXPECT_EQ(chf::counter_period(counter, 1798761599), "");
    counter.monthly = true;
    EXPECT_EQ(chf::counter_period(counter, 1798761599), "2026-12"); // 2026-12-31T23:59:59Z
    EXPECT_EQ(chf::counter_period(counter, 1798761600), "2027-01");
    EXPECT_EQ(chf::counter_period_end(counter, 1798761599), 1798761600);
    EXPECT_EQ(chf::counter_period_end(counter, 1798761600), 1798761600 + 31 * 86400);
}

TEST(PolicyCounter, AnUnusableConfigurationIsRefused) {
    const json near{{"spend", 5}, {"status", "near"}};
    const json over{{"spend", 10}, {"status", "over"}};
    auto twice = counters({near});
    twice["policy_counters"].push_back(twice["policy_counters"][0]);
    for (const auto& config : {counters(json::array()),
                               counters({over, near}),
                               counters({near, near}),
                               counters({{{"spend", 0}, {"status", "x"}}}),
                               counters({{{"spend", "5"}, {"status", "x"}}}),
                               counters({near}, "week"),
                               twice,
                               json{{"policy_counters", 5}},
                               json{{"policy_counters", json::array({{{"limits", 1}}})}}}) {
        std::string error;
        EXPECT_FALSE(chf::parse_policy_counters(config, error).has_value()) << config;
        EXPECT_FALSE(error.empty());
    }
    std::string error;
    EXPECT_TRUE(chf::parse_policy_counters(json::object(), error)->empty());
}
