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
        chf::rate_again({stored(chf::settlement_decision("chg-1", "imsi-1", in, amount, "EUR")),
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
    const auto wrong = chf::settlement_decision("chg-1", "imsi-1", in, 1.5, "EUR");
    EXPECT_EQ(chf::rate_again({stored(wrong), reservation(2.0, 1e7, 1e7, 2.0)})->at("agrees"),
              false);
    const auto right = chf::settlement_decision("chg-1", "imsi-1", in, 1.0, "EUR");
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
