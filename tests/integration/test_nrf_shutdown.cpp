// ADR-0787: the NRF stops and joins its heartbeat-expiry sweeper when main() returns. The sweeper
// must end promptly on that stop request while it waits between sweeps, or SIGTERM would be held up
// by it. Its interval is set to 60 s here (`heartbeat_sweep_interval_seconds`, default 5 s) so that
// a wait that ignores the stop request cannot be mistaken for a slow exit. Real nrf process.

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <sys/wait.h>
#include <thread>

#include "spawn_guard.hpp"

#include <gtest/gtest.h>

TEST(NrfShutdown, SigtermExitsPromptlyWhileTheHeartbeatSweeperWaits) {
    ::setenv("NRF_HEARTBEAT_SWEEP_INTERVAL_SECONDS", "60", 1);
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ::unsetenv("NRF_HEARTBEAT_SWEEP_INTERVAL_SECONDS");
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    // Listening means main() has passed the sweeper's start and is in run_multi_threaded(), so the
    // SIGTERM watcher is installed (ADR-0353).
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777)) << "nrf not listening on 7777";
    std::this_thread::sleep_for(std::chrono::seconds(1));

    ASSERT_EQ(kill(nrf.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(nrf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
            info.si_pid == nrf.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited) << "nrf still running after SIGTERM: its heartbeat sweeper did not end";
    const int status = nrf.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "nrf did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
