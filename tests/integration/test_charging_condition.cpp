// ADR-1003: what a price makes of a fact.

#include "../../nfs/chf/src/charging_condition.hpp"
#include "../../nfs/chf/src/rating_evidence.hpp"

#include <gtest/gtest.h>

using chf::ChargingCondition;
using nlohmann::json;
using When = ChargingCondition::When;

namespace {

double part(When when, const json& price, const chf::FactHistory& history, int from, int to) {
    return chf::charged_part(chf::parse_condition(when, price).value(), history, from, to);
}

} // namespace

TEST(ChargingCondition, AValueAListOrARangeFits) {
    EXPECT_TRUE(chf::fits(true, true));
    EXPECT_FALSE(chf::fits(true, json()));
    EXPECT_TRUE(chf::fits(json::array({false, nullptr}), json()));
    EXPECT_TRUE(chf::fits({{"min", 5}}, 5));
    EXPECT_FALSE(chf::fits({{"min", 5}}, 4.9));
    EXPECT_TRUE(chf::fits({{"min", 1}, {"max", 30}}, 30));
    EXPECT_FALSE(chf::fits({{"max", 30}}, 31));
    EXPECT_FALSE(chf::fits({{"max", 30}}, json())) << "nobody told how busy it is";
    EXPECT_FALSE(chf::fits({{"max", 30}}, "10"));
    EXPECT_TRUE(chf::fits(json::array({{{"max", 3}}, {{"min", 9}}}), 9));
    EXPECT_TRUE(chf::fits({{"sst", 1}}, {{"sst", 1}})) << "an object that is no range";
}

TEST(ChargingCondition, ATestAsksForMoreThanEquality) { // ADR-1042
    EXPECT_TRUE(chf::fits({{"prefix", "+9714"}}, "+97141234567"));
    EXPECT_FALSE(chf::fits({{"prefix", "+9714"}}, "+97150"));
    EXPECT_FALSE(chf::fits({{"prefix", "5"}}, 5));
    EXPECT_TRUE(chf::fits({{"not", {{"sst", 1}}}}, {{"sst", 2}}));
    EXPECT_FALSE(chf::fits({{"not", json::array({1, 2})}}, 2));
    EXPECT_TRUE(chf::fits({{"not", {{"prefix", "+971"}}}}, "+44"));
    EXPECT_TRUE(chf::fits({{"exists", true}}, 0));
    EXPECT_FALSE(chf::fits({{"exists", true}}, json()));
    EXPECT_TRUE(chf::fits({{"exists", false}}, json()));
    EXPECT_TRUE(chf::fits({{"min", 1}, {"not", 5}}, 4)) << "all of them";
    EXPECT_FALSE(chf::fits({{"min", 1}, {"not", 5}}, 5));
    EXPECT_FALSE(chf::fits({{"min", 1}, {"most", 5}}, 4)) << "not a test: a value of its own";
}

TEST(ChargingCondition, OnlyTheTimeInWhichItFitsIsCharged) {
    const json steers{{"fact", "steers"}, {"is", true}};
    const chf::FactHistory history{{100, true}, {160, false}, {180, true}};
    EXPECT_DOUBLE_EQ(part(When::kWhile, steers, history, 0, 200), 0.4); // 60 and 20 of 200
    EXPECT_DOUBLE_EQ(part(When::kWhile, steers, history, 100, 160), 1.0);
    EXPECT_DOUBLE_EQ(part(When::kWhile, steers, history, 120, 170), 0.8);
    EXPECT_DOUBLE_EQ(part(When::kWhile, steers, history, 160, 180), 0.0);
    EXPECT_DOUBLE_EQ(part(When::kWhile, steers, {}, 0, 200), 0.0);

    const json standby{{"fact", "steers"}, {"is", true}, {"otherwisePercent", 10}};
    EXPECT_DOUBLE_EQ(part(When::kWhile, standby, history, 0, 200), 0.46); // 80 and 0.1 x 120
    const json quality{{"fact", "missed"}, {"isNot", true}};
    EXPECT_DOUBLE_EQ(part(When::kWhile, quality, history, 0, 200), 0.6);
    EXPECT_DOUBLE_EQ(part(When::kWhile, quality, {}, 0, 200), 1.0) << "no complaint, full price";
}

TEST(ChargingCondition, TheResultCountsAtTheEnd) {
    const json arrived{{"fact", "arrived"}, {"is", true}};
    EXPECT_DOUBLE_EQ(part(When::kIf, arrived, {{150, true}}, 0, 200), 1.0);
    EXPECT_DOUBLE_EQ(part(When::kIf, arrived, {{250, true}}, 0, 200), 0.0) << "after the end";
    EXPECT_DOUBLE_EQ(part(When::kIf, arrived, {{50, true}, {150, false}}, 0, 200), 0.0);
    EXPECT_DOUBLE_EQ(part(When::kIf, arrived, {}, 0, 200), 0.0);
}

TEST(ChargingCondition, WhatIsNotUnderstoodIsNoCondition) {
    for (const auto& wrong : {json(true),
                              json::object(),
                              json{{"fact", "x"}},
                              json{{"fact", 1}, {"is", 1}},
                              json{{"fact", "x"}, {"is", 1}, {"isNot", 2}},
                              json{{"fact", "x"}, {"is", 1}, {"otherwisePercent", 101}},
                              json{{"fact", "x"}, {"is", 1}, {"otherwise", 1}}}) {
        EXPECT_FALSE(chf::parse_condition(When::kIf, wrong).has_value()) << wrong;
    }
    auto condition =
        chf::parse_condition(When::kIf, {{"fact", "x"}, {"isNot", 1}, {"otherwisePercent", 5}});
    ASSERT_TRUE(condition.has_value());
    condition->subjects = {"imsi-1", "network"};
    EXPECT_EQ(chf::to_json(chf::condition_from_json(chf::to_json(*condition)).value()),
              chf::to_json(*condition));
}

TEST(ChargingCondition, AShortUseIsFreeAndASharesPartFollowsTheCost) {
    chf::SettlementInputs call{.rating_group = 12,
                               .reserved = 1.0,
                               .granted_time = 60,
                               .used_time = 9,
                               .free_below = 10,
                               .share = 0.3,
                               .share_to = "landlord"};
    EXPECT_DOUBLE_EQ(chf::settlement_amount(call), 0.0);
    EXPECT_TRUE(chf::shares_of({call}).empty());
    call.used_time = 30;
    EXPECT_DOUBLE_EQ(chf::settlement_amount(call), 0.5);
    const auto shares = chf::shares_of({call, call});
    ASSERT_EQ(shares.size(), 1U);
    EXPECT_EQ(shares[0].person, "landlord");
    EXPECT_DOUBLE_EQ(shares[0].amount, 0.3);
}

// ADR-0867: the charge can be calculated again from what was kept.
TEST(ChargingCondition, TheChargeCanBeCalculatedAgain) {
    const std::vector<chf::SettlementInputs> parts{{.rating_group = 7,
                                                    .reserved = 2.0,
                                                    .granted_time = 100,
                                                    .used_time = 50,
                                                    .charged_part = 0.25}};
    EXPECT_DOUBLE_EQ(chf::settlement_amount(parts), 0.25);
    const auto kept = chf::settlement_decision("chg-1", "imsi-1", parts, 0.25, "EUR");
    const auto again = chf::rate_again(
        {{{"input_snapshot",
           {{"reserved", true}, {"unitPrice", 2.0}, {"grantedUnits", 100.0}, {"unitSize", 100.0}}},
          {"ratedAmount", 2.0},
          {"currency", "EUR"}},
         {{"input_snapshot", kept.inputSnapshot},
          {"ruleFiredId", chf::kSettlementRule},
          {"ratedAmount", 0.25}}});
    ASSERT_TRUE(again.has_value());
    EXPECT_TRUE(again->at("agrees").get<bool>()) << *again;
}
