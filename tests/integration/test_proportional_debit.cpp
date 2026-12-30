// ADR-0297: the arithmetic that decides how much of a reservation a subscriber actually pays.
//
// This is the highest-consequence pure function in the charging path -- it converts "we held 5 GB
// worth of money" into "you owe for the 1 GB you used". Before ADR-0297 the two were forced equal
// and a subscriber who used a fifth of a grant was billed the whole thing, on every Release, on
// both the HTTP and Diameter Gy paths. So the cases below are the money cases, stated as money.

#include <cmath>
#include <cstdint>

#include "charging_engine.hpp"

#include <gtest/gtest.h>

namespace {
constexpr double kReserved = 10.0;
} // namespace

TEST(ProportionalDebit, ChargesOnlyTheFractionConsumed) {
    // 1 GB used of a 5 GB grant -> a fifth of the money. The whole point of the change.
    const double debit = chf::proportional_debit(kReserved,
                                                 /*granted_volume=*/5'000'000'000.0,
                                                 /*used_volume=*/1'000'000'000.0,
                                                 /*granted_service_units=*/0.0,
                                                 /*used_service_units=*/0.0);
    EXPECT_DOUBLE_EQ(debit, 2.0);
}

TEST(ProportionalDebit, FullyConsumedGrantChargesTheFullReservation) {
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 1'000.0, 1'000.0, 0.0, 0.0), kReserved);
}

TEST(ProportionalDebit, UsageBeyondTheGrantNeverChargesMoreThanWasReserved) {
    // Over-usage must not overdraw: the subscriber's balance never held more than the reservation,
    // so debiting more would take money that was never authorised.
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 1'000.0, 9'999'999.0, 0.0, 0.0), kReserved);
}

TEST(ProportionalDebit, NothingUsedChargesNothing) {
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 1'000.0, 0.0, 0.0, 0.0), 0.0);
}

TEST(ProportionalDebit, NoGrantRecordedFallsBackToTheFullReservation) {
    // Failing toward charging what was reserved, not toward giving usage away. A session whose
    // grant was never recorded is unmeasurable, not free -- and silently zero-rating it would turn
    // a data gap into lost revenue that nothing would ever surface.
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 0.0, 500.0, 0.0, 0.0), kReserved);
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 0.0, 0.0, 0.0, 0.0), kReserved);
}

TEST(ProportionalDebit, ServiceSpecificUnitsProportionTheSameWay) {
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 0.0, 0.0, 100.0, 25.0), 2.5);
}

TEST(ProportionalDebit, MixedDimensionsAreWeightedByEachGrantRatherThanSummedBlindly) {
    // Volume and service units are not commensurable, so each is proportioned against its own
    // grant. Half of each here -> half the money, which a naive sum of raw numbers would not give.
    const double debit = chf::proportional_debit(kReserved, 1'000.0, 500.0, 1'000.0, 500.0);
    EXPECT_DOUBLE_EQ(debit, 5.0);
}

TEST(ProportionalDebit, ZeroOrNegativeReservationChargesNothing) {
    EXPECT_DOUBLE_EQ(chf::proportional_debit(0.0, 1'000.0, 500.0, 0.0, 0.0), 0.0);
    EXPECT_DOUBLE_EQ(chf::proportional_debit(-1.0, 1'000.0, 500.0, 0.0, 0.0), 0.0);
}

// --- the time dimension (ADR-0304, C2) ---
//
// Duration grants are what make CAP's ApplyChargingReport proportionable at all: it reports
// elapsed seconds, and before C2 the rating engine never produced a `GrantedUnit.time` for those
// seconds to be measured against.

TEST(ProportionalDebit, ATimeGrantIsProportionedByElapsedSeconds) {
    // A 60-second grant, 15 seconds used -> a quarter of the money. The per-minute voice case.
    const double debit = chf::proportional_debit(kReserved,
                                                 /*granted_volume=*/0.0,
                                                 /*used_volume=*/0.0,
                                                 /*granted_service_units=*/0.0,
                                                 /*used_service_units=*/0.0,
                                                 /*granted_time=*/60.0,
                                                 /*used_time=*/15.0);
    EXPECT_DOUBLE_EQ(debit, 2.5);
}

TEST(ProportionalDebit, ACallLongerThanItsGrantNeverChargesMoreThanWasReserved) {
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 0.0, 0.0, 0.0, 0.0, 60.0, 600.0),
                     kReserved);
}

TEST(ProportionalDebit, AZeroLengthCallChargesNothing) {
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 0.0, 0.0, 0.0, 0.0, 60.0, 0.0), 0.0);
}

TEST(ProportionalDebit, TimeAndVolumeAreProportionedIndependentlyNotSummed) {
    // Seconds and octets are not commensurable; each is measured against its own grant. Half of
    // each here -> half the money.
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 1'000.0, 500.0, 0.0, 0.0, 60.0, 30.0), 5.0);
}

TEST(ProportionalDebit, ExistingCallersWithNoTimeGrantAreUnaffected) {
    // The backward-compatibility guarantee: the two-dimension call still behaves exactly as it did
    // before the time dimension existed.
    EXPECT_DOUBLE_EQ(chf::proportional_debit(kReserved, 5'000.0, 1'000.0, 0.0, 0.0), 2.0);
}

// ADR-0528 (REVIEW-5ae0ef1 CHG-01, done-when): with the AI on and the model pushing the grant to
// its upper bound (multiplier 2.0), the same usage is debited exactly what it is with the AI off --
// the reservation follows the grant, so the price per octet is the catalog's.
TEST(ProportionalDebit, TheAiGrantMultiplierNeverChangesThePricePerOctet) {
    constexpr std::uint64_t kBase = 1'000'000; // the price's own grant, octets
    constexpr double kPrice = 10.0;            // what the ProductOfferingPrice charges for it
    constexpr double kUsed = 600'000.0;

    const double ai_off = chf::proportional_debit(kPrice, kBase, kUsed, 0.0, 0.0);

    const auto up = chf::ai_scaled_grant(kBase, kPrice, /*predicted=*/5'000'000.0, 0.5, 2.0);
    EXPECT_EQ(up.volume, 2'000'000U) << "clamped to the 2.0 upper bound";
    EXPECT_DOUBLE_EQ(up.cost, 20.0) << "the reservation doubles with the grant";
    EXPECT_DOUBLE_EQ(chf::proportional_debit(up.cost, up.volume, kUsed, 0.0, 0.0), ai_off);

    const auto down = chf::ai_scaled_grant(kBase, kPrice, /*predicted=*/100.0, 0.5, 2.0);
    EXPECT_EQ(down.volume, 500'000U) << "clamped to the 0.5 lower bound";
    EXPECT_DOUBLE_EQ(down.cost, 5.0);
    EXPECT_DOUBLE_EQ(chf::proportional_debit(down.cost, down.volume, 400'000.0, 0.0, 0.0),
                     chf::proportional_debit(kPrice, kBase, 400'000.0, 0.0, 0.0));
}

TEST(ProportionalDebit, OperatorBoundsLimitTheMultiplier) {
    const auto g = chf::ai_scaled_grant(1'000, 1.0, /*predicted=*/10'000.0, 0.8, 1.25);
    EXPECT_EQ(g.volume, 1'250U);
    EXPECT_DOUBLE_EQ(g.cost, 1.25);
}

// ADR-0970: a 10 GB bundle is granted in parts of at most 512 MB, at the price per octet it has.
TEST(LimitedGrant, ALargeBundleIsGrantedInParts) {
    const auto part = chf::limited_grant(10'000'000'000U, 10.0, 512'000'000U);
    EXPECT_EQ(part.volume, 512'000'000U);
    EXPECT_DOUBLE_EQ(part.cost, 0.512);
}

TEST(LimitedGrant, ASmallGrantAndNoLimitChangeNothing) {
    const auto small = chf::limited_grant(100'000'000U, 1.0, 512'000'000U);
    EXPECT_EQ(small.volume, 100'000'000U);
    EXPECT_DOUBLE_EQ(small.cost, 1.0);
    const auto unlimited = chf::limited_grant(10'000'000'000U, 10.0, 0);
    EXPECT_EQ(unlimited.volume, 10'000'000'000U);
    EXPECT_DOUBLE_EQ(unlimited.cost, 10.0);
}

TEST(LimitedGrant, APartCostsWholeMicrosAndNeverExceedsTheLimit) {
    for (const double price : {7.0, 0.8, 4.0, 15.0, 19.99, 0.01}) {
        for (const std::uint64_t size : {600'000'000U, 1'000'000'000U, 3'000'000'000U}) {
            const auto part = chf::limited_grant(size, price, 512'000'000U);
            ASSERT_LE(part.volume, 512'000'000U);
            ASSERT_GT(part.volume, 0U);
            const double micros = part.cost * 1e6;
            EXPECT_NEAR(micros, std::round(micros), 1e-6) << price << " for " << size;
            // The price per octet is the catalogue's, to less than one octet's worth.
            EXPECT_NEAR(part.cost / static_cast<double>(part.volume),
                        price / static_cast<double>(size),
                        price / static_cast<double>(size) / static_cast<double>(part.volume));
        }
    }
}

TEST(LimitedGrant, AFreeBundleStaysFree) {
    const auto part = chf::limited_grant(10'000'000'000U, 0.0, 512'000'000U);
    EXPECT_EQ(part.volume, 512'000'000U);
    EXPECT_DOUBLE_EQ(part.cost, 0.0);
}

// Less than one micro-unit for a part: it is not made free, and the price per octet stays.
TEST(LimitedGrant, APartCheaperThanMoneyCanSayKeepsThePricePerOctet) {
    const auto part = chf::limited_grant(3'000'000'000U, 0.000003, 512'000'000U);
    EXPECT_EQ(part.volume, 512'000'000U);
    EXPECT_DOUBLE_EQ(part.cost, 0.000000512);
}
