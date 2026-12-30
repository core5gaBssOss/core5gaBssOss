// ADR-1023: an NF finds the primary of the shared Valkey through its watchers (Sentinel), again
// after another server took over. The second test needs the real thing:
// scripts/test/valkey-failover.sh starts it, kills the primary meanwhile, and gives the address in
// VALKEY_WATCHERS_URL.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "nf_config/redis.hpp"

#include <gtest/gtest.h>

TEST(ValkeyFailover, TheAddressNamesTheWatchers) {
    const auto url =
        nf_config::sentinel_url("tcp://a:1,b:2,c/3?pool_size=8&sentinel=core&socket_timeout=1s");
    ASSERT_TRUE(url);
    EXPECT_EQ(url->primary, "core");
    using Nodes = std::vector<std::pair<std::string, int>>;
    EXPECT_EQ(url->nodes, (Nodes{{"a", 1}, {"b", 2}, {"c", 26379}}));
    EXPECT_EQ(url->rest, "tcp://a:1/3?pool_size=8&socket_timeout=1s");
    EXPECT_EQ(nf_config::sentinel_url("tcp://a:1?sentinel=core")->rest, "tcp://a:1");
    EXPECT_FALSE(nf_config::sentinel_url("tcp://a:1/3?pool_size=8"));
    EXPECT_THROW((void)nf_config::sentinel_url("tcp://a:1?sentinel="), std::invalid_argument);
}

TEST(ValkeyFailover, WritesGoOnAtTheServerThatTookOver) {
    const char* url = std::getenv("VALKEY_WATCHERS_URL");
    if (url == nullptr) {
        GTEST_SKIP() << "VALKEY_WATCHERS_URL is not set: run scripts/test/valkey-failover.sh";
    }
    const auto redis =
        nf_config::connect_redis_or_die(url, "chf", {"chf", std::getenv("VALKEY_PASSWORD_FILE")});
    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + std::chrono::seconds(60);
    auto last = Clock::now();
    std::chrono::duration<double> gap{0};
    int after = 0;
    for (int i = 0; Clock::now() < end && after < 20; ++i) {
        try {
            redis->set("chf:failover", std::to_string(i));
            gap = std::max(gap, std::chrono::duration<double>(Clock::now() - last));
            last = Clock::now();
            after += gap.count() > 2 ? 1 : 0;
        } catch (const sw::redis::Error&) { // between the two primaries
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::printf("nothing could be written for %.1f s\n", gap.count());
    EXPECT_EQ(after, 20) << "no primary took over, or the client did not find it";
}
