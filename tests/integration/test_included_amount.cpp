// ADR-1006: amounts that a product includes: what a price says, how a session divides into the
// included part and the paid one, and many who take from one amount on the real charging database.

#include <atomic>
#include <cstdlib>
#include <future>
#include <pqxx/pqxx>
#include <unistd.h>
#include <vector>

#include "../../bss/balance-management/src/store.hpp"
#include "../../nfs/chf/src/rating_evidence.hpp"
#include "bss_sid/included_amount.hpp"
#include "included_amounts.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {

json amount(const char* name, double n, const char* unit) {
    return {{"name", name}, {"amount", n}, {"unit", unit}};
}

chf::SettlementInputs session(double included, double used) {
    chf::SettlementInputs in;
    in.rating_group = 1;
    in.included = included;
    in.included_unit = "octets";
    in.holds = {{"first", included / 2}, {"second", included / 2}};
    in.reserved = 2.0; // for 1000 octets
    in.granted_volume = 1000;
    in.used_volume = used;
    return in;
}

class IncludedAmount : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<int> count{0};
        bucket_ = "inc-test-" + std::to_string(::getpid()) + "-" + std::to_string(count++);
        sql("INSERT INTO balance_mgmt.bucket (id, usage_type, remaining_value_unit, "
            "remaining_value_amount, reserved_value_amount, status) VALUES ('" +
            bucket_ + "', 'included', 'octets', 1000, 0, 'active')");
    }
    void sql(const std::string& statement) const {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec(statement);
        t.commit();
    }
    // What was taken of `units`.
    double take(const std::string& who, double units, const std::string& key = "") {
        bss_sid::ReserveBalance out{};
        out.bucket.emplace().id = bucket_;
        out.amount.emplace().amount = units;
        out.relatedParty.push_back({.id = who, .href = {}, .name = {}, .role = "user"});
        const auto done =
            balance_.reserve(out,
                             bucket_ + who + key,
                             key.empty() ? std::nullopt : std::optional(bucket_ + key),
                             std::nullopt,
                             /*up_to=*/true);
        return done.succeeded ? done.record.amount->amount.value() : 0.0;
    }

    std::string charging_ = [] {
        const char* v = std::getenv("TEST_BALANCE_POSTGRES_URL");
        return std::string(v != nullptr ? v : "postgresql://postgres@127.0.0.1:5434/charging");
    }();
    std::string bucket_;
    balance_management::BalanceStore balance_{"https://127.0.0.1", charging_, 8};
};

} // namespace

TEST(IncludedAmountOfAPrice, IsWholeUnitsAndNothingElse) {
    const auto data = bss_sid::parse_included_amount(amount("data", 20, "GB"));
    ASSERT_TRUE(data.has_value());
    EXPECT_EQ(data->amount, 20e9);
    EXPECT_FALSE(data->stop);
    EXPECT_EQ(bss_sid::parse_included_amount(amount("calls", 1.5, "MIN"))->amount, 90.0);
    auto stops = amount("sms", 100, "unit");
    stops["then"] = "stop";
    EXPECT_TRUE(bss_sid::parse_included_amount(stops)->stop);

    auto unknown = amount("data", 1, "GB");
    unknown["rollover"] = true;
    for (const auto& bad : {unknown,
                            amount("data", 0, "GB"),
                            amount("data", -1, "GB"),
                            amount("data", 1, "TB"),
                            amount("a b", 1, "GB"),
                            amount("", 1, "GB"),
                            json("20 GB")}) {
        EXPECT_FALSE(bss_sid::parse_included_amount(bad).has_value()) << bad;
    }
}

TEST(IncludedAmountOfASession, OnlyWhatGoesBeyondIsPaid) {
    EXPECT_EQ(chf::settlement_amount(session(600, 599)), 0.0);
    EXPECT_EQ(chf::settlement_amount(session(600, 600)), 0.0);
    EXPECT_DOUBLE_EQ(chf::settlement_amount(session(600, 1100)), 1.0); // 500 of 1000 for EUR 2
    EXPECT_DOUBLE_EQ(chf::settlement_amount(session(600, 9999)), 2.0); // never more than granted

    const auto debits = chf::included_debits({session(600, 400)}); // the first balance first
    ASSERT_EQ(debits.size(), 2U);
    EXPECT_EQ(debits[0].units, 300.0);
    EXPECT_EQ(debits[1].units, 100.0);
}

TEST(IncludedAmountOfASession, WhatIsFreeDoesNotUseItUp) {
    auto half = session(600, 400);
    half.charged_part = 0.5;
    EXPECT_EQ(chf::included_used(half), 200.0);
    auto brief = session(600, 400);
    brief.free_below = 10;
    brief.used_time = 9;
    EXPECT_EQ(chf::included_used(brief), 0.0);
}

TEST(IncludedAmountOfASession, ItsChargeCanBeCalculatedAgain) {
    const std::vector<chf::SettlementInputs> parts{session(600, 1100)};
    const auto end =
        chf::settlement_decision("ref", "imsi-1", parts, chf::settlement_amount(parts), "EUR");
    const json grant{
        {"ruleFiredId", "price"},
        {"ratedAmount", 2.0},
        {"currency", "EUR"},
        {"input_snapshot",
         {{"reserved", true}, {"unitPrice", 2.0}, {"grantedUnits", 1000}, {"unitSize", 1000}}}};
    const auto again = chf::rate_again({grant,
                                        {{"ruleFiredId", end.ruleFiredId},
                                         {"ratedAmount", *end.ratedAmount},
                                         {"input_snapshot", end.inputSnapshot}}});
    ASSERT_TRUE(again.has_value());
    EXPECT_TRUE(again->at("agrees").get<bool>()) << *again;
}

TEST(IncludedAmountOfAnOrder, MembersAndLimitsAreChecked) {
    const json members{"imsi-999700000000002", "imsi-999700000000003"};
    EXPECT_EQ(provisioning::check_sharing(json::object()), "");
    EXPECT_EQ(
        provisioning::check_sharing({{"members", members},
                                     {"memberLimits", {{"data", {{"amount", 5}, {"unit", "GB"}}}}},
                                     {"renew", true}}),
        "");
    for (const json& bad : {json{{"renew", "yes"}},
                            json{{"members", json::array()}},
                            json{{"members", {"imsi-999700000000002", "imsi-999700000000002"}}},
                            json{{"supi", "imsi-999700000000002"}, {"members", members}},
                            json{{"members", {"somebody"}}},
                            json{{"memberLimits", {{"data", {{"amount", 5}, {"unit", "GB"}}}}}},
                            json{{"members", members}, {"memberLimits", {{"data", 5}}}}}) {
        EXPECT_NE(provisioning::check_sharing(bad), "") << bad;
    }
}

TEST_F(IncludedAmount, TheLastOneGetsWhatIsLeft) {
    EXPECT_EQ(take("a", 700, "1"), 700.0);
    EXPECT_EQ(take("b", 700, "2"), 300.0);
    EXPECT_EQ(take("a", 700, "3"), 0.0);
    EXPECT_EQ(take("b", 700, "2"), 300.0) << "a repeated request gets the first answer";
}

TEST_F(IncludedAmount, InARushNobodyGetsMoreThanThereIs) {
    std::vector<std::future<double>> all;
    for (int i = 0; i < 60; ++i) {
        all.push_back(std::async(std::launch::async,
                                 [this, i] { return take("member-" + std::to_string(i), 37); }));
    }
    double sum = 0.0;
    for (auto& one : all) {
        sum += one.get();
    }
    EXPECT_EQ(sum, 1000.0);
}

// ADR-0862, ADR-1007
TEST_F(IncludedAmount, ARequestThatComesManyTimesAtOnceTakesOnce) {
    std::vector<std::future<double>> all;
    for (int i = 0; i < 30; ++i) {
        all.push_back(std::async(std::launch::async, [this] { return take("a", 700, "same"); }));
    }
    for (auto& one : all) {
        EXPECT_EQ(one.get(), 700.0) << "each gets the answer of the first";
    }
    EXPECT_EQ(take("b", 1000, "other"), 300.0);
}

TEST_F(IncludedAmount, AMemberStopsAtTheLimitAndTheOthersGoOn) {
    sql("INSERT INTO balance_mgmt.spending_limit (bucket_id, party_id, amount, period) VALUES ('" +
        bucket_ + "', 'child', 250, 'none')");
    EXPECT_EQ(take("child", 200, "1"), 200.0);
    EXPECT_EQ(take("child", 200, "2"), 50.0);
    EXPECT_EQ(take("child", 200, "3"), 0.0);
    EXPECT_EQ(take("parent", 2000, "4"), 750.0);
}
