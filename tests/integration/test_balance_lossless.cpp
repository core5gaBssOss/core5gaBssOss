// ADR-0385: TMF654 balance management on the consolidated charging DB (schema balance_mgmt).
//
//   * Lossless: fully populated TopupBalance / AdjustBalance / ReserveBalance come back exactly
//     through GET -- including confirmationDate and partyAccount, which the per-service store
//     silently dropped -- and the bucket a top-up creates carries its full
//     PartyAccountRef/products.
//   * Semantics unchanged: reserve, reserve beyond funds (failed, balance untouched), release,
//     adjust never below zero, top-up credits an existing bucket, accumulated balance sums.
//   * The bucket shape bss/provisioning writes (no reserved amount supplied) can be reserved
//     against -- 40-balance.sql left it NULL, and NULL + x would have silently corrupted it.
//   * Concurrency: parallel reserves on one bucket never overdraw (one conditional UPDATE each).
//
// Real PostgreSQL (TEST_BALANCE_POSTGRES_URL, the charging DB); skipped when none is reachable.

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <pqxx/pqxx>
#include <string>
#include <thread>
#include <vector>

#include "../../bss/balance-management/src/store.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

std::string conninfo() {
    if (const char* env = std::getenv("TEST_BALANCE_POSTGRES_URL")) {
        return env;
    }
    return "postgresql://postgres@127.0.0.1:5434/charging";
}

bool reachable() {
    try {
        pqxx::connection c(conninfo());
        return c.is_open();
    } catch (const std::exception&) {
        return false;
    }
}

constexpr const char* kBase = "https://test/tmf-api/prepayBalanceManagement/v4";
constexpr const char* kT1 = "2026-02-03T04:05:06.007Z";
constexpr const char* kT2 = "2026-12-31T23:59:59.000Z";

bss_sid::PartyAccountRef account() {
    return {"acct-lossless", "https://x/acct/1", "billing account", "Acct One", "active"};
}

template <typename Event> void populate_common(Event& e, const std::string& bucket) {
    e.confirmationDate = kT1;
    e.description = "fully populated";
    e.requestedDate = kT2;
    e.amount = bss_sid::Quantity{2.5, "USD"};
    e.bucket = bss_sid::BucketRef{bucket, std::nullopt, std::nullopt};
    e.channel = bss_sid::ChannelRef{"ch-1", "https://x/ch/1", "Web"};
    e.logicalResource = {{"imsi-999700000000501", "https://x/lr/1", "SIM1"},
                         {"msisdn-9997000501", "https://x/lr/2", "MSISDN1"}};
    e.partyAccount = account();
    e.product = {{"prod-1", "https://x/p/1", "P1"}, {"prod-2", "https://x/p/2", "P2"}};
    e.relatedParty = {{"party-1", "https://x/rp/1", "Owner", "owner"},
                      {"party-2", "https://x/rp/2", "Payer", "payer"}};
    e.requestor = bss_sid::RelatedParty{"agent-7", "https://x/agent/7", "Agent", "requestor"};
    e.usageType = "monetary";
    e.validFor = bss_sid::TimePeriod{kT1, kT2};
}

class BalanceLossless : public ::testing::Test {
protected:
    void SetUp() override {
        if (!reachable()) {
            GTEST_SKIP() << "No reachable charging DB at " << conninfo();
        }
        pqxx::connection c(conninfo());
        pqxx::work t(c);
        t.exec("DELETE FROM balance_mgmt.bucket WHERE id LIKE 'test-bal-%'");
        // ADR-0386: buckets reference subscriber_mgmt.account -- the accounts these tests fund.
        t.exec("INSERT INTO subscriber_mgmt.account (id, account_kind) VALUES "
               "('acct-lossless','CONSUMER'), ('acct-sem','CONSUMER') ON CONFLICT DO NOTHING");
        t.commit();
    }
    void provisioned_bucket(const std::string& id, double remaining) {
        // Exactly the columns bss/provisioning writes -- no reserved amount.
        pqxx::connection c(conninfo());
        pqxx::work t(c);
        t.exec("INSERT INTO balance_mgmt.bucket (id, usage_type, remaining_value_unit, "
               "remaining_value_amount, status) VALUES ($1,'monetary','USD',$2,'active')",
               pqxx::params{id, remaining});
        t.commit();
    }
    balance_management::BalanceStore store{kBase, conninfo(), 8};
};

} // namespace

TEST_F(BalanceLossless, FullyPopulatedBalanceEventsRoundTripAndTopupCreatesAFullBucket) {
    bss_sid::TopupBalance topup;
    populate_common(topup, "test-bal-full");
    topup.isAutoTopup = true;
    topup.numberOfPeriods = 3;
    topup.reason = "promo";
    topup.voucher = "V-123";
    topup.amount = bss_sid::Quantity{10.123456789, "USD"}; // more than 6 decimals, exact
    topup.balanceTopup = bss_sid::RelatedTopupBalance{"tb-0", "https://x/tb/0", "Parent", "parent"};
    topup.paymentMethod = bss_sid::PaymentMethodRef{"pm-1", "https://x/pm/1", "Card"};
    topup.recurringPeriod = "monthly";
    const auto t = store.topup(topup);
    ASSERT_TRUE(t.succeeded);
    EXPECT_EQ(json(*store.get_topup(*t.record.id)), json(t.record));

    const auto bucket = store.get_bucket("test-bal-full");
    ASSERT_TRUE(bucket.has_value());
    EXPECT_EQ(json(*bucket->partyAccount), json(account())) << "PartyAccountRef must be whole";
    EXPECT_EQ(json(bucket->product), json(topup.product));
    EXPECT_DOUBLE_EQ(*bucket->remainingValue->value, 10.123456789);
    EXPECT_DOUBLE_EQ(*bucket->reservedValue->value, 0.0);

    bss_sid::AdjustBalance adjust;
    populate_common(adjust, "test-bal-full");
    adjust.reason = "goodwill";
    adjust.adjustType = "oneTime";
    const auto a = store.adjust(adjust);
    ASSERT_TRUE(a.succeeded);
    EXPECT_EQ(json(*store.get_adjust(*a.record.id)), json(a.record));

    bss_sid::ReserveBalance reserve;
    populate_common(reserve, "test-bal-full");
    reserve.reason = "session";
    const auto r = store.reserve(reserve);
    ASSERT_TRUE(r.succeeded);
    EXPECT_EQ(json(*store.get_reserve(*r.record.id)), json(r.record));
    EXPECT_EQ(store.get_reserve(*r.record.id)->confirmationDate, kT1);
}

TEST_F(BalanceLossless, BalanceSemanticsAreUnchanged) {
    bss_sid::TopupBalance fund;
    fund.bucket = bss_sid::BucketRef{"test-bal-sem", std::nullopt, std::nullopt};
    fund.amount = bss_sid::Quantity{10.0, "USD"};
    fund.partyAccount = bss_sid::PartyAccountRef{"acct-sem"};
    ASSERT_TRUE(store.topup(fund).succeeded);
    ASSERT_TRUE(store.topup(fund).succeeded); // credits the existing bucket: 20
    EXPECT_DOUBLE_EQ(*store.get_bucket("test-bal-sem")->remainingValue->value, 20.0);

    const auto reserve = [&](double amount) {
        bss_sid::ReserveBalance r;
        r.bucket = bss_sid::BucketRef{"test-bal-sem", std::nullopt, std::nullopt};
        r.amount = bss_sid::Quantity{amount, "USD"};
        return store.reserve(r);
    };
    EXPECT_TRUE(reserve(15.0).succeeded);
    const auto over = reserve(6.0); // 5 remain
    EXPECT_FALSE(over.succeeded);
    EXPECT_EQ(over.record.status, "failed");
    EXPECT_TRUE(reserve(-15.0).succeeded); // release
    const auto b = store.get_bucket("test-bal-sem");
    EXPECT_DOUBLE_EQ(*b->remainingValue->value, 20.0);
    EXPECT_DOUBLE_EQ(*b->reservedValue->value, 0.0);

    bss_sid::AdjustBalance below;
    below.bucket = bss_sid::BucketRef{"test-bal-sem", std::nullopt, std::nullopt};
    below.amount = bss_sid::Quantity{-21.0, "USD"};
    EXPECT_FALSE(store.adjust(below).succeeded) << "adjust must never take a bucket below zero";

    EXPECT_DOUBLE_EQ(*store.get_accumulated_balance("acct-sem").totalBalance->value, 20.0);
}

TEST_F(BalanceLossless, AProvisionedBucketCanBeReservedAgainst) {
    provisioned_bucket("test-bal-prov", 5.0);
    bss_sid::ReserveBalance r;
    r.bucket = bss_sid::BucketRef{"test-bal-prov", std::nullopt, std::nullopt};
    r.amount = bss_sid::Quantity{2.0, "USD"};
    ASSERT_TRUE(store.reserve(r).succeeded);
    const auto b = store.get_bucket("test-bal-prov");
    EXPECT_DOUBLE_EQ(*b->remainingValue->value, 3.0);
    EXPECT_DOUBLE_EQ(*b->reservedValue->value, 2.0) << "reserved must not be NULL-poisoned";
}

// ADR-0445/0446 increment 2: `charging_data_ref` has existed in `reserve_balance` (with its own
// index) since the original 40-balance.sql, never populated by any code until this change -- found
// while building this increment, not assumed. This test proves the gap is actually closed: the
// column is queryable and SUMs correctly per session, which is exactly what a reconciliation sweep
// (not yet built) needs to recover "how much has this session reserved" from PostgreSQL alone,
// without trusting Valkey's HINCRBYFLOAT as the only record.
TEST_F(BalanceLossless, ChargingDataRefIsStoredAndSumsPerSession) {
    provisioned_bucket("test-bal-cdr", 100.0);
    // SetUp only clears `bucket` rows (`WHERE id LIKE 'test-bal-%'`), not the reserve_balance
    // ledger rows a prior run of this same test left behind -- without this, repeated local runs
    // accumulate and the SUMs below silently multiply. Found by running this test twice.
    {
        pqxx::connection c(conninfo());
        pqxx::work t(c);
        t.exec("DELETE FROM balance_mgmt.reserve_balance WHERE bucket_id = 'test-bal-cdr'");
        t.commit();
    }
    const auto reserve = [&](double amount, std::optional<std::string> ref) {
        bss_sid::ReserveBalance r;
        r.bucket = bss_sid::BucketRef{"test-bal-cdr", std::nullopt, std::nullopt};
        r.amount = bss_sid::Quantity{amount, "USD"};
        r.usageType = "monetary";
        return store.reserve(r, ref);
    };
    ASSERT_TRUE(reserve(10.0, "ref-session-A").succeeded);
    ASSERT_TRUE(reserve(5.0, "ref-session-A").succeeded); // same session, a second Update grant
    ASSERT_TRUE(reserve(7.0, "ref-session-B").succeeded); // a different, concurrent session
    ASSERT_TRUE(reserve(20.0, std::nullopt).succeeded);   // no session -- a real, valid state

    // ADR-1071: for a bill, who paid. A refused reservation and a session it does not know pay
    // nothing.
    EXPECT_FALSE(reserve(1000.0, "ref-session-refused").succeeded);
    const std::map<std::string, std::string> payers{{"ref-session-A", "test-bal-cdr"},
                                                    {"ref-session-B", "test-bal-cdr"}};
    EXPECT_EQ(store.payers_of({"ref-session-A", "ref-session-B", "ref-session-refused", "other"}),
              payers);
    EXPECT_TRUE(store.payers_of({}).empty());

    pqxx::connection c(conninfo());
    pqxx::work t(c);
    const auto sum_a =
        t.exec("SELECT COALESCE(SUM(amount_value), 0) FROM balance_mgmt.reserve_balance "
               "WHERE charging_data_ref = $1",
               pqxx::params{"ref-session-A"})[0][0]
            .as<double>();
    const auto sum_b =
        t.exec("SELECT COALESCE(SUM(amount_value), 0) FROM balance_mgmt.reserve_balance "
               "WHERE charging_data_ref = $1",
               pqxx::params{"ref-session-B"})[0][0]
            .as<double>();
    const auto null_count = t.exec("SELECT COUNT(*) FROM balance_mgmt.reserve_balance WHERE "
                                   "bucket_id = 'test-bal-cdr' AND charging_data_ref IS NULL")[0][0]
                                .as<long long>();
    EXPECT_DOUBLE_EQ(sum_a, 15.0) << "two reserves under the same session ref must sum correctly";
    EXPECT_DOUBLE_EQ(sum_b, 7.0);
    EXPECT_EQ(null_count, 1) << "a reserve with no charging_data_ref must store NULL, not corrupt "
                                "or default to an empty string that would collide with a real ref";
}

// ADR-1041: 0.1 + 0.1 + 0.1 is 0.30000000000000004 as binary numbers, and the balance holds 0.3.
TEST_F(BalanceLossless, ASessionGivesBackAllItHoldsAlthoughItsSumIsAHairOff) {
    const auto of = [](double amount) {
        bss_sid::ReserveBalance r;
        r.bucket = bss_sid::BucketRef{"test-bal-hair", std::nullopt, std::nullopt};
        r.amount = bss_sid::Quantity{amount, "USD"};
        return r;
    };
    const auto has = [this](const char* remaining, const char* reserved) {
        pqxx::connection c(conninfo());
        pqxx::work t(c);
        EXPECT_TRUE(t.exec("SELECT remaining_value_amount = $1 AND reserved_value_amount = $2 FROM "
                           "balance_mgmt.bucket WHERE id = 'test-bal-hair'",
                           pqxx::params{remaining, reserved})
                        .one_field()
                        .as<bool>())
            << remaining << " and " << reserved;
    };
    provisioned_bucket("test-bal-hair", 10.0);
    ASSERT_GT(0.1 + 0.1 + 0.1, 0.3);
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(store.reserve(of(0.1), "hair-above").succeeded);
    }
    ASSERT_TRUE(store.reserve(of(1.0), "another session").succeeded);
    const auto above =
        store.reserve(of(-(0.1 + 0.1 + 0.1)), "hair-above", std::nullopt, /*debit=*/0.2);
    EXPECT_TRUE(above.succeeded);
    has("8.8", "1.0"); // and nothing of the other session

    ASSERT_TRUE(store.reserve(of(0.3), "hair-below").succeeded);
    EXPECT_TRUE(store.reserve(of(-0.29999999999999993), "hair-below").succeeded);
    has("8.8", "1.0"); // no dust stays

    ASSERT_TRUE(store.reserve(of(0.3), "more").succeeded);
    EXPECT_TRUE(store.reserve(of(-0.2), "more").succeeded);
    has("8.7", "1.1"); // a part is a part
}

TEST_F(BalanceLossless, ParallelReservesNeverOverdraw) {
    provisioned_bucket("test-bal-race", 100.0);
    std::atomic<int> ok{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 16; ++i) {
        threads.emplace_back([&] {
            for (int j = 0; j < 2; ++j) {
                bss_sid::ReserveBalance r;
                r.bucket = bss_sid::BucketRef{"test-bal-race", std::nullopt, std::nullopt};
                r.amount = bss_sid::Quantity{5.0, "USD"};
                if (store.reserve(r).succeeded) {
                    ++ok;
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(ok.load(), 20) << "32 reserves of 5 against 100: exactly 20 may succeed";
    const auto b = store.get_bucket("test-bal-race");
    EXPECT_DOUBLE_EQ(*b->remainingValue->value, 0.0);
    EXPECT_DOUBLE_EQ(*b->reservedValue->value, 100.0);
}

// ADR-1000: the settlement of one member gave the money back and took it again in two steps.
// Another member could spend it in between, and the first one's use was for nothing.
TEST_F(BalanceLossless, WhatWasUsedIsPaidThoughOthersWantTheSameMoney) {
    provisioned_bucket("test-bal-rush", 3.0);
    const auto request = [](double amount) {
        bss_sid::ReserveBalance r;
        r.bucket = bss_sid::BucketRef{"test-bal-rush", std::nullopt, std::nullopt};
        r.amount = bss_sid::Quantity{amount, "USD"};
        r.description = "use (unreserve before commit)";
        return r;
    };
    std::atomic<int> served{0};
    std::atomic<int> unpaid{0};
    {
        std::vector<std::jthread> people;
        for (int i = 0; i < 16; ++i) {
            people.emplace_back([&] {
                for (int j = 0; j < 4; ++j) {
                    if (store.reserve(request(0.5)).succeeded) {
                        ++served;
                        const auto settled =
                            store.reserve(request(-0.5), std::nullopt, std::nullopt, /*debit=*/0.5);
                        unpaid += settled.debited == "completed" ? 0 : 1;
                    }
                }
            });
        }
    }
    EXPECT_EQ(served, 6) << "3 pays for six uses of 0.5";
    EXPECT_EQ(unpaid, 0);
    const auto left = store.get_bucket("test-bal-rush");
    EXPECT_DOUBLE_EQ(*left->remainingValue->value, 0.0);
    EXPECT_DOUBLE_EQ(*left->reservedValue->value, 0.0);
}

TEST_F(BalanceLossless, ASettlementGivesBackTheRestAndIsDoneOnce) {
    provisioned_bucket("test-bal-settle", 10.0);
    const std::string key =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ":settle";
    bss_sid::ReserveBalance r;
    r.bucket = bss_sid::BucketRef{"test-bal-settle", std::nullopt, std::nullopt};
    r.amount = bss_sid::Quantity{4.0, "USD"};
    ASSERT_TRUE(store.reserve(r).succeeded);
    r.amount = bss_sid::Quantity{-4.0, "USD"};
    for (const bool again : {false, true}) {
        const auto settled = store.reserve(r, "chg-1", key, 1.5);
        EXPECT_TRUE(settled.succeeded);
        EXPECT_EQ(settled.replayed, again);
        EXPECT_EQ(settled.debited, "completed");
        const auto left = store.get_bucket("test-bal-settle");
        EXPECT_DOUBLE_EQ(*left->remainingValue->value, 8.5);
        EXPECT_DOUBLE_EQ(*left->reservedValue->value, 0.0);
    }
}

TEST_F(BalanceLossless, ToppingUpForAnUnknownAccountIsA400) {
    bss_sid::TopupBalance t;
    t.bucket = bss_sid::BucketRef{"test-bal-noacct", std::nullopt, std::nullopt};
    t.amount = bss_sid::Quantity{1.0, "USD"};
    t.partyAccount = bss_sid::PartyAccountRef{"acct-does-not-exist"};
    EXPECT_THROW(store.topup(t), balance_management::InvalidRequest);
    EXPECT_FALSE(store.get_bucket("test-bal-noacct").has_value());
}

TEST_F(BalanceLossless, MalformedDateTimeIsRejectedWithoutMovingBalance) {
    provisioned_bucket("test-bal-date", 5.0);
    bss_sid::ReserveBalance r;
    r.bucket = bss_sid::BucketRef{"test-bal-date", std::nullopt, std::nullopt};
    r.amount = bss_sid::Quantity{1.0, "USD"};
    r.requestedDate = "not-a-date";
    EXPECT_THROW(store.reserve(r), balance_management::InvalidRequest);
    EXPECT_DOUBLE_EQ(*store.get_bucket("test-bal-date")->remainingValue->value, 5.0)
        << "a rejected request must roll back the balance movement";
}

// ADR-0862: the CHF repeats a settlement whose answer was lost. Money moves once, also when both
// arrive together.
TEST_F(BalanceLossless, ARequestWithTheSameIdempotencyKeyMovesMoneyOnce) {
    provisioned_bucket("test-bal-idem", 10.0);
    const auto amount_of = [&](bool reserved) {
        const auto bucket = store.get_bucket("test-bal-idem");
        return reserved ? bucket->reservedValue->value : bucket->remainingValue->value;
    };
    const std::string run =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    bss_sid::ReserveBalance hold;
    hold.bucket = bss_sid::BucketRef{"test-bal-idem", std::nullopt, std::nullopt};
    hold.amount = bss_sid::Quantity{4.0, "USD"};
    ASSERT_TRUE(store.reserve(hold).succeeded);

    hold.amount = bss_sid::Quantity{-4.0, "USD"};
    const auto first = store.reserve(hold, "chg-1", run + ":unreserve");
    const auto again = store.reserve(hold, "chg-1", run + ":unreserve");
    EXPECT_FALSE(first.replayed);
    EXPECT_TRUE(again.replayed);
    EXPECT_TRUE(again.succeeded);
    EXPECT_EQ(again.record.id, first.record.id);
    EXPECT_DOUBLE_EQ(*amount_of(true), 0.0);

    bss_sid::AdjustBalance debit;
    debit.bucket = hold.bucket;
    debit.amount = bss_sid::Quantity{-1.0, "USD"};
    std::atomic<int> moved{0};
    std::vector<std::jthread> requests;
    for (int i = 0; i < 8; ++i) {
        requests.emplace_back(
            [&] { moved += store.adjust(debit, run + ":debit").replayed ? 0 : 1; });
    }
    requests.clear();
    EXPECT_EQ(moved, 1);
    EXPECT_DOUBLE_EQ(*amount_of(false), 9.0);
}
