// ADR-0804 (ADR-0793 option B, stage 2): the CHF settles a converged-charging session on the sum
// of every Update's interval plus the Release's, per ChargingDataRef, when usage_settlement_mode is
// "sum_of_intervals"; on the Release's figure alone (ADR-0297) when it is "release_figure".
//
// Real Redis (CHF_REDIS_URL, default tcp://127.0.0.1:6379), the same store the CHF keeps the
// running sum in, so the retransmission check exercises the real Lua claim rather than a fake.

#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <sw/redis++/redis++.h>
#include <unistd.h>

#include "charging_engine.hpp"
#include "reference_numbers.hpp"
#include "usage_settlement.hpp"

#include <gtest/gtest.h>

namespace {

using Request = sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging;

std::string redis_url() {
    const char* env = std::getenv("CHF_REDIS_URL");
    return env != nullptr ? env : "tcp://127.0.0.1:6379";
}

nf_config::RedisRouter router() {
    return nf_config::RedisRouter(std::make_shared<sw::redis::Redis>(redis_url()));
}

std::string fresh_ref(const char* label) {
    return std::string("chg-it-") + label + "-" + std::to_string(::getpid()) + "-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

// One request reporting `octets` on rating group 10, as the SMF's Update/Release builds it
// (nfs/smf/src/main.cpp: one usedUnitContainer per usage report).
Request request(std::int64_t sequence, std::int64_t octets, bool retransmission = false) {
    Request r{};
    r.invocationSequenceNumber = sequence;
    if (retransmission) {
        r.retransmissionIndicator = true;
    }
    sbi_gen::UsedUnitContainer_Nchf_ConvergedCharging used{};
    used.totalVolume = octets;
    used.localSequenceNumber = sequence;
    sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging usage{};
    usage.ratingGroup = 10;
    usage.usedUnitContainer = std::vector{used};
    r.multipleUnitUsage = std::vector{usage};
    return r;
}

// The Update handler's own call, in the order it makes it.
void update(chf::UsageSettlementMode mode,
            chf::UsageIntervalLedger& ledger,
            const std::string& ref,
            const Request& r) {
    if (mode == chf::UsageSettlementMode::kSumOfIntervals) {
        ledger.add_interval(ref, r.invocationSequenceNumber, chf::sum_used_units(r));
    }
}

// Reserved 10.00 for a 1,000,000-octet grant: the debit is 10.00 * used / granted.
constexpr double kReserved = 10.0;
constexpr double kGranted = 1'000'000.0;

double release_debit(chf::UsageSettlementMode mode,
                     chf::UsageIntervalLedger& ledger,
                     const std::string& ref,
                     const Request& release) {
    const auto settled = chf::settlement_units(mode, ledger, ref, release);
    return chf::proportional_debit(
        kReserved, kGranted, static_cast<double>(settled.volume), 0.0, 0.0);
}

TEST(ChfUsageSettlement, ParsesOnlyTheTwoModes) {
    EXPECT_EQ(chf::parse_usage_settlement_mode("release_figure"),
              chf::UsageSettlementMode::kReleaseFigure);
    EXPECT_EQ(chf::parse_usage_settlement_mode("sum_of_intervals"),
              chf::UsageSettlementMode::kSumOfIntervals);
    EXPECT_FALSE(chf::parse_usage_settlement_mode("cumulative").has_value());
    EXPECT_FALSE(chf::parse_usage_settlement_mode("").has_value());
}

// The ADR-0793 finding: with counts reset at every report, the Release carries only the remainder.
// Three intervals of 100,000 + 200,000 + 50,000 octets are 350,000 used: 3.50 of the 10.00.
TEST(ChfUsageSettlement, SumModeReleaseDebitsTheSumOfEveryInterval) {
    chf::UsageIntervalLedger ledger(router());
    const auto ref = fresh_ref("sum");
    const auto mode = chf::UsageSettlementMode::kSumOfIntervals;
    update(mode, ledger, ref, request(1, 100'000));
    update(mode, ledger, ref, request(2, 200'000));
    const auto settled = chf::settlement_units(mode, ledger, ref, request(3, 50'000));

    EXPECT_EQ(settled.volume, 350'000);
    EXPECT_DOUBLE_EQ(
        chf::proportional_debit(kReserved, kGranted, static_cast<double>(settled.volume), 0.0, 0.0),
        3.5);
    ledger.erase(ref);
}

// v0.3.2 saw 1,526 timed-out Updates resent with the same invocationSequenceNumber and
// retransmissionIndicator=true. Each must count once: 100,000 + 200,000 + 50,000, not + 200,000
// again.
TEST(ChfUsageSettlement, ARetransmittedUpdateIsCountedOnce) {
    chf::UsageIntervalLedger ledger(router());
    const auto ref = fresh_ref("retx");
    const auto mode = chf::UsageSettlementMode::kSumOfIntervals;
    update(mode, ledger, ref, request(1, 100'000));
    update(mode, ledger, ref, request(2, 200'000));
    EXPECT_FALSE(ledger.add_interval(ref, 2, chf::sum_used_units(request(2, 200'000, true))));
    update(mode, ledger, ref, request(2, 200'000, /*retransmission=*/true));

    EXPECT_DOUBLE_EQ(release_debit(mode, ledger, ref, request(3, 50'000)), 3.5);
    // A retransmitted Release (the handler's own 404 stops a second settlement, but the ledger
    // must not double-count it either).
    EXPECT_EQ(chf::settlement_units(mode, ledger, ref, request(3, 50'000, true)).volume, 350'000);
    ledger.erase(ref);
}

// ADR-0890: the sums are kept per rating group too, for each has its own price.
TEST(ChfUsageSettlement, TheLedgerKeepsRatingGroupsApart) {
    chf::UsageIntervalLedger ledger(router());
    const auto ref = fresh_ref("groups");
    const auto mode = chf::UsageSettlementMode::kSumOfIntervals;
    auto both = request(1, 100'000);
    auto speech = both.multipleUnitUsage->front();
    speech.ratingGroup = 2;
    speech.usedUnitContainer->front().totalVolume = 7'000;
    both.multipleUnitUsage->push_back(speech);
    update(mode, ledger, ref, both);
    const auto settled = chf::settlement_units(mode, ledger, ref, request(2, 50'000));
    EXPECT_EQ(settled.volume, 157'000);
    ASSERT_EQ(settled.groups.size(), 2U);
    EXPECT_EQ(settled.groups.at(10).volume, 150'000);
    EXPECT_EQ(settled.groups.at(2).volume, 7'000);
    ledger.erase(ref);
}

// The default is the ADR-0297 behaviour, byte for byte: the Release's figure, and the ledger is
// never written, so a CHF left on release_figure costs no extra Redis traffic.
TEST(ChfUsageSettlement, ReleaseFigureModeIsUnchanged) {
    chf::UsageIntervalLedger ledger(router());
    const auto ref = fresh_ref("fig");
    const auto mode = chf::UsageSettlementMode::kReleaseFigure;
    update(mode, ledger, ref, request(1, 100'000));
    update(mode, ledger, ref, request(2, 200'000));
    // Cumulative counts from the SMF: the Release already carries the session total.
    EXPECT_DOUBLE_EQ(release_debit(mode, ledger, ref, request(3, 350'000)), 3.5);
    EXPECT_EQ(ledger.total(ref).volume, 0);
    sw::redis::Redis raw(redis_url());
    EXPECT_EQ(raw.exists("chf:cdr:intervals:" + ref), 0);
}

// The sum is kept in Redis, not in the CHF process: a second ledger over the same store (a
// restarted CHF) carries on from where the first left off.
TEST(ChfUsageSettlement, TheRunningSumSurvivesANewLedgerInstance) {
    const auto ref = fresh_ref("restart");
    const auto mode = chf::UsageSettlementMode::kSumOfIntervals;
    {
        chf::UsageIntervalLedger before_restart(router());
        update(mode, before_restart, ref, request(1, 100'000));
        update(mode, before_restart, ref, request(2, 200'000));
    }
    chf::UsageIntervalLedger after_restart(router());
    update(mode, after_restart, ref, request(2, 200'000, /*retransmission=*/true));
    EXPECT_DOUBLE_EQ(release_debit(mode, after_restart, ref, request(3, 50'000)), 3.5);
    after_restart.erase(ref);
    EXPECT_EQ(after_restart.total(ref).volume, 0);
}

} // namespace

// ADR-0874: a Valkey that lost its data does not make the CHF give out old references again.
TEST(ChfReferenceNumbers, AreNotUsedTwiceWhenTheCounterIsLost) {
    auto redis = router();
    const auto key = "chf:it:next_id:" + fresh_ref("numbers");
    const auto first = chf::next_reference_number(redis, key);
    EXPECT_EQ(chf::next_reference_number(redis, key), first + 1);
    redis.with([&](auto& r) { return r.del(key); });
    EXPECT_GT(chf::next_reference_number(redis, key), first + 1);

    // A counter that is there goes on, also one of an earlier version.
    redis.with([&](auto& r) { return r.set(key, "41"); });
    EXPECT_EQ(chf::next_reference_number(redis, key), 42);
    redis.with([&](auto& r) { return r.del(key); });
}
