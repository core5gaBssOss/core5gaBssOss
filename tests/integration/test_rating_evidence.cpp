// ADR-0867: one amount for a session, and the same amount again from what was stored with it.
#include "../../nfs/chf/src/charging_engine.hpp"
#include "../../nfs/chf/src/rating_evidence.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json reservation(double price, double unit_size, double granted, double amount) {
    return {{"ruleFiredId", "price-1"},
            {"ratedAmount", amount},
            {"currency", "EUR"},
            {"input_snapshot",
             {{"reserved", true},
              {"unitPrice", price},
              {"unitSize", unit_size},
              {"grantedUnits", granted}}}};
}

json stored(const chf::RatingDecisionRecord& r) {
    return {{"ruleFiredId", r.ruleFiredId},
            {"ratedAmount", *r.ratedAmount},
            {"currency", r.currency.value_or("")},
            {"input_snapshot", r.inputSnapshot}};
}

TEST(RatingEvidence, TheAmountHasSixDecimalsAndIsNeverMoreThanWasHeld) {
    // 2 EUR for 10 MB, 1,234,567 octets used: 0.2469134.
    EXPECT_DOUBLE_EQ(chf::proportional_debit(2.0, 1e7, 1'234'567.0, 0.0, 0.0), 0.246913);
    EXPECT_DOUBLE_EQ(chf::proportional_debit(0.0000019, 1.0, 1.0, 0.0, 0.0), 0.000001);
    EXPECT_DOUBLE_EQ(chf::proportional_debit(0.0000019, 0.0, 0.0, 0.0, 0.0), 0.000001);
}

TEST(RatingEvidence, ASessionIsCalculatedAgainFromItsOwnRecords) {
    // Two grants, the second made smaller by quota sizing.
    const chf::SettlementInputs in{
        .reserved = 3.0, .granted_volume = 1.5e7, .used_volume = 12'345'678.0};
    const auto amount = chf::settlement_amount(in);
    const auto again =
        chf::rate_again({stored(chf::settlement_decision("chg-1", "imsi-1", {in}, amount, "EUR")),
                         reservation(2.0, 1e7, 5e6, 1.0),
                         reservation(2.0, 1e7, 1e7, 2.0)});
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->at("agrees"), true) << again->dump();
    EXPECT_DOUBLE_EQ(again->at("amountAgain").get<double>(), 2.469136);
    EXPECT_DOUBLE_EQ(again->at("reservedAmountAgain").get<double>(), 3.0);
    EXPECT_EQ(again->at("currency"), "EUR");
}

TEST(RatingEvidence, AnAmountThatDoesNotFollowFromItsInputsIsReported) {
    const chf::SettlementInputs in{.reserved = 2.0, .granted_volume = 1e7, .used_volume = 5e6};
    const auto wrong = chf::settlement_decision("chg-1", "imsi-1", {in}, 1.5, "EUR");
    EXPECT_EQ(chf::rate_again({stored(wrong), reservation(2.0, 1e7, 1e7, 2.0)})->at("agrees"),
              false);
    const auto right = chf::settlement_decision("chg-1", "imsi-1", {in}, 1.0, "EUR");
    EXPECT_EQ(chf::rate_again({stored(right), reservation(3.0, 1e7, 1e7, 2.0)})->at("agrees"),
              false);
}

TEST(RatingEvidence, PooledMinutesAreDrawnFromTheVolumeAllowance) {
    const chf::SettlementInputs in{.reserved = 10.0,
                                   .granted_volume = 1e6,
                                   .used_volume = 1e5,
                                   .used_time = 40.0,
                                   .pool_octets_per_second = 1e4};
    EXPECT_DOUBLE_EQ(chf::settlement_amount(in), 5.0);
}

// ADR-0890: 100 MB of data for 1 EUR and speech at 0.10 EUR per MB, in one session.
chf::SessionGrants data_and_speech() {
    return {.total = {.reserved = 1.2, .granted_volume = 1.02e8},
            .groups = {{.rating_group = 1, .reserved = 1.0, .granted_volume = 1e8},
                       {.rating_group = 2, .reserved = 0.2, .granted_volume = 2e6}}};
}

chf::UsedUnits used(std::int64_t data, std::int64_t speech) {
    chf::UsedUnits out;
    out.volume = data + speech;
    out.groups[1].volume = data;
    out.groups[2].volume = speech;
    return out;
}

TEST(RatingEvidence, EachRatingGroupIsPaidAtItsOwnPrice) {
    // The mean price of the session would be 0.00512 EUR.
    const auto speech = chf::settlement_parts(data_and_speech(), used(24'336, 410'824));
    ASSERT_EQ(speech.size(), 2U);
    EXPECT_DOUBLE_EQ(chf::settlement_amount(speech), 0.000243 + 0.041082);
    // ... and 0.588235 EUR here, where 0.5 is right.
    const auto data = chf::settlement_parts(data_and_speech(), used(50'000'000, 0));
    EXPECT_DOUBLE_EQ(chf::settlement_amount(data), 0.5);

    const auto amount = chf::settlement_amount(speech);
    const auto again =
        chf::rate_again({stored(chf::settlement_decision("chg-1", "imsi-1", speech, amount, "EUR")),
                         reservation(1.0, 1e8, 1e8, 1.0),
                         reservation(0.1, 1e6, 2e6, 0.2)});
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->at("agrees"), true) << again->dump();
    EXPECT_DOUBLE_EQ(again->at("amountAgain").get<double>(), amount);
}

TEST(RatingEvidence, AGroupWithoutAGrantCostsNothingUnlessAnotherPoolsIt) {
    auto grants = data_and_speech();
    auto usage = used(50'000'000, 0);
    usage.volume += 1000;
    usage.time = 100;
    usage.groups[3] = {.volume = 1000, .time = 100};
    EXPECT_DOUBLE_EQ(chf::settlement_amount(chf::settlement_parts(grants, usage)), 0.5);
    grants.groups[0].pool_octets_per_second = 1e5; // 100 s are 10 MB of the data
    EXPECT_NEAR(
        chf::settlement_amount(chf::settlement_parts(grants, usage)), 0.5 + 0.1 + 0.00001, 1e-9);
}

TEST(RatingEvidence, ASessionFromBeforeIsSettledAsAWhole) {
    auto grants = data_and_speech();
    grants.groups.erase(grants.groups.begin()); // granted by a CHF that kept only the sum
    EXPECT_EQ(chf::settlement_parts(grants, used(1000, 1000)).size(), 1U);
    auto old_usage = used(1000, 1000);
    old_usage.groups.clear();
    EXPECT_EQ(chf::settlement_parts(data_and_speech(), old_usage).size(), 1U);
}

TEST(RatingEvidence, OpenSessionsAndOlderRecords) {
    const auto open = chf::rate_again({reservation(2.0, 1e7, 1e7, 2.0)});
    ASSERT_TRUE(open.has_value());
    EXPECT_FALSE(open->contains("amount"));
    EXPECT_EQ(open->at("agrees"), true);
    EXPECT_FALSE(chf::rate_again({}).has_value());
    auto old = reservation(2.0, 1e7, 1e7, 2.0);
    old["input_snapshot"].erase("unitPrice");
    EXPECT_FALSE(chf::rate_again({old}).has_value());
}

} // namespace
