// ADR-0898: a slice event subscription ends at its expiry (TS 29.536 SACEventSubscription).

#include "../../nfs/nsacf/src/stores.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

TEST(NsacfSubscriptionExpiry, AnExpiredSubscriptionIsNotReportedToAndIsGone) {
    nsacf::SacSubscriptionStore store;
    const auto add = [&](std::optional<std::chrono::system_clock::time_point> expires_at) {
        nsacf::SacSubscriptionRecord record;
        record.raw = "{}";
        record.expires_at = expires_at;
        return store.create(record);
    };
    const auto now = std::chrono::system_clock::now();
    const auto expired = add(now - 1s);
    const auto later = add(now + 1h);
    const auto endless = add(std::nullopt);
    EXPECT_EQ(store.active_snapshot().size(), 2U);
    EXPECT_FALSE(store.get_raw(expired).has_value());
    EXPECT_TRUE(store.get_raw(later).has_value());
    EXPECT_TRUE(store.get_raw(endless).has_value());
}

} // namespace
