// ADR-0668: the SMF's per-ChargingDataRef charging work queue. A session's Updates must run one at
// a time in arrival order, so their invocationSequenceNumbers follow send order and a late reply
// cannot re-arm the URR behind a newer one; different sessions must still run in parallel.

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "charging_update_queue.hpp"

#include <gtest/gtest.h>

using namespace std::chrono_literals;

TEST(SmfChargingUpdateQueue, OneSessionRunsInOrderAndNeverConcurrently) {
    smf::ChargingUpdateQueue queue(8, 1000);
    std::mutex mutex;
    std::vector<int> order;
    std::atomic<int> running{0};
    std::atomic<int> max_running{0};
    for (int i = 0; i < 200; ++i) {
        ASSERT_TRUE(queue.enqueue("chg-1", [&, i] {
            const int now = ++running;
            int seen = max_running.load();
            while (now > seen && !max_running.compare_exchange_weak(seen, now)) {
            }
            std::this_thread::sleep_for(100us);
            {
                std::lock_guard<std::mutex> lock(mutex);
                order.push_back(i);
            }
            --running;
        }));
    }
    ASSERT_TRUE(queue.wait_idle("chg-1", 10s));
    ASSERT_EQ(order.size(), 200u);
    for (int i = 0; i < 200; ++i) {
        EXPECT_EQ(order[static_cast<std::size_t>(i)], i);
    }
    EXPECT_EQ(max_running.load(), 1) << "two Updates of one session ran at the same time";
}

TEST(SmfChargingUpdateQueue, DifferentSessionsRunInParallel) {
    smf::ChargingUpdateQueue queue(8, 1000);
    std::atomic<int> running{0};
    std::atomic<int> max_running{0};
    const auto start = std::chrono::steady_clock::now();
    for (int s = 0; s < 64; ++s) {
        ASSERT_TRUE(queue.enqueue("chg-" + std::to_string(s), [&] {
            const int now = ++running;
            int seen = max_running.load();
            while (now > seen && !max_running.compare_exchange_weak(seen, now)) {
            }
            std::this_thread::sleep_for(20ms);
            --running;
        }));
    }
    for (int s = 0; s < 64; ++s) {
        ASSERT_TRUE(queue.wait_idle("chg-" + std::to_string(s), 10s));
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_GT(max_running.load(), 1) << "sessions were serialized behind each other";
    // 64 tasks of 20 ms on one thread would take 1.28 s.
    EXPECT_LT(elapsed, 1s);
}

TEST(SmfChargingUpdateQueue, WaitIdleWaitsForQueuedWorkOfThatSession) {
    smf::ChargingUpdateQueue queue(2, 1000);
    std::atomic<bool> done{false};
    ASSERT_TRUE(queue.enqueue("chg-7", [&] {
        std::this_thread::sleep_for(50ms);
        done = true;
    }));
    // The Release path: it must not go before the session's queued Update.
    EXPECT_TRUE(queue.wait_idle("chg-7", 5s));
    EXPECT_TRUE(done.load());
    // A session with nothing queued is idle at once.
    EXPECT_TRUE(queue.wait_idle("chg-none", 0ms));
}

TEST(SmfChargingUpdateQueue, RefusesBeyondItsBoundAndSurvivesAThrowingTask) {
    smf::ChargingUpdateQueue queue(1, 2);
    std::atomic<bool> release{false};
    ASSERT_TRUE(queue.enqueue("a", [&] {
        while (!release) {
            std::this_thread::sleep_for(1ms);
        }
        throw std::runtime_error("a task's own failure");
    }));
    // The first task is running; two more fit, the fourth does not.
    std::this_thread::sleep_for(20ms);
    EXPECT_TRUE(queue.enqueue("a", [] {}));
    EXPECT_TRUE(queue.enqueue("b", [] {}));
    EXPECT_FALSE(queue.enqueue("c", [] {}));
    release = true;
    EXPECT_TRUE(queue.wait_idle("a", 5s));
    std::atomic<bool> ran{false};
    ASSERT_TRUE(queue.enqueue("a", [&] { ran = true; }));
    EXPECT_TRUE(queue.wait_idle("a", 5s));
    EXPECT_TRUE(ran.load()) << "the worker stopped after a task threw";
}
