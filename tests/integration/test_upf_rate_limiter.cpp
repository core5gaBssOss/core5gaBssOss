// ADR-0846: the Session-AMBR in the UPF's userspace packet paths (nfs/upf/src/rate_limiter.hpp).
// TS 23.501 5.7.1.8, 5.7.2.6; TS 29.244 8.2.8. Pure logic with a clock of its own, no ports.
#include <cstdint>

#include "rate_limiter.hpp"

#include <gtest/gtest.h>

namespace {

using upf::RateLimiter;
using Direction = RateLimiter::Direction;

constexpr std::uint32_t kTeid = 0x100;
constexpr std::uint64_t kPacket = 1250; // 10 kbit
constexpr std::uint64_t kSecond = 1'000'000'000;

// What passes in `seconds` when `offered_kbps` is offered in even steps, in kbit/s. `now` goes on.
double passed_kbps(RateLimiter& limiter,
                   Direction direction,
                   std::uint64_t offered_kbps,
                   std::uint64_t seconds,
                   std::uint64_t& now) {
    const std::uint64_t packets = offered_kbps * seconds / 10;
    const std::uint64_t step = seconds * kSecond / packets;
    std::uint64_t passed = 0;
    for (std::uint64_t i = 0; i < packets; ++i) {
        now += step;
        passed += limiter.allow(kTeid, direction, kPacket, now) ? 1 : 0;
    }
    return static_cast<double>(passed * 10) / static_cast<double>(seconds);
}

// Uses up the one second a full bucket holds, so that what follows is the rate itself.
void drain(RateLimiter& limiter, Direction direction, std::uint64_t& now) {
    while (limiter.allow(kTeid, direction, kPacket, now)) {
    }
}

} // namespace

TEST(UpfRateLimiter, HoldsEachThrottlingLevelInBothDirectionsAndChangesInTheSession) {
    RateLimiter limiter;
    std::uint64_t now = kSecond;
    limiter.set(kTeid, 100'000, 100'000);
    for (const auto direction : {Direction::Downlink, Direction::Uplink}) {
        drain(limiter, direction, now);
    }
    // 100, 10 and 1 Mbps, then back: twice the rate is offered each time.
    for (const std::uint64_t kbps : {100'000U, 10'000U, 1'000U, 100'000U}) {
        limiter.update(kTeid, kbps, kbps);
        for (const auto direction : {Direction::Downlink, Direction::Uplink}) {
            const double got = passed_kbps(limiter, direction, 2 * kbps, 10, now);
            EXPECT_GE(got, 0.97 * static_cast<double>(kbps));
            // The other direction's measurement let up to one second's worth build up: 10%.
            EXPECT_LE(got, 1.12 * static_cast<double>(kbps));
        }
    }
}

TEST(UpfRateLimiter, TheDirectionsAreIndependent) {
    RateLimiter limiter;
    std::uint64_t now = kSecond;
    limiter.set(kTeid, 0, 1'000); // no uplink limit
    drain(limiter, Direction::Downlink, now);
    EXPECT_DOUBLE_EQ(passed_kbps(limiter, Direction::Uplink, 50'000, 1, now), 50'000);
    EXPECT_LE(passed_kbps(limiter, Direction::Downlink, 50'000, 10, now), 1'120);
}

TEST(UpfRateLimiter, SlowingDownTakesEffectAtOnce) {
    RateLimiter limiter;
    std::uint64_t now = kSecond;
    limiter.set(kTeid, 100'000, 100'000); // full: 12.5 MB may pass at once
    ASSERT_TRUE(limiter.allow(kTeid, Direction::Downlink, kPacket, now));
    limiter.update(kTeid, 1'000, 1'000);
    std::uint64_t octets = 0;
    while (limiter.allow(kTeid, Direction::Downlink, kPacket, now)) {
        octets += kPacket;
    }
    EXPECT_LE(octets, 125'000U); // one second at 1 Mbps, not what the old rate had left
}

TEST(UpfRateLimiter, NoQerNoLimitAndAVeryLowRateStillPassesAPacket) {
    RateLimiter limiter;
    std::uint64_t now = kSecond;
    EXPECT_TRUE(limiter.allow(kTeid, Direction::Downlink, 60'000, now));
    limiter.set(kTeid, 1, 1); // 1 kbit/s, 125 octets a second
    EXPECT_TRUE(limiter.allow(kTeid, Direction::Downlink, 1'500, now));
    EXPECT_FALSE(limiter.allow(kTeid, Direction::Downlink, 1'500, now + kSecond));
    EXPECT_TRUE(limiter.allow(kTeid, Direction::Downlink, 1'500, now + 13 * kSecond));
    limiter.remove(kTeid);
    EXPECT_TRUE(limiter.allow(kTeid, Direction::Downlink, 60'000, now + 13 * kSecond));
}
