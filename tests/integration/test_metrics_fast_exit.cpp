// ADR-0822: an NF stops promptly on SIGTERM. Before, its metrics endpoint (civetweb) noticed the
// stop only when a 2 s poll() returned, which held every NF, and every test that spawns one.
#include <chrono>
#include <csignal>
#include <sys/wait.h>
#include <thread>

#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

TEST(MetricsFastExit, AnNfStopsWithoutWaitingForItsMetricsEndpoint) {
    nf_test::SpawnedProcess nrf{NRF_PATH};
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777)) << "nrf not listening";
    // Let the metrics thread enter a fresh poll(), which then has most of its 2 s left.
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    const auto start = std::chrono::steady_clock::now();
    ASSERT_EQ(kill(nrf.pid(), SIGTERM), 0);
    const int status = nrf.wait_for_exit();
    const auto took = std::chrono::steady_clock::now() - start;

    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "wait status " << status;
    // Sanitizer builds get the usual longer bound.
    EXPECT_LT(took, nf_test::readiness_timeout(std::chrono::seconds(1)));
}

} // namespace
