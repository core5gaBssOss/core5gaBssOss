// ADR-0778 (follow-up of ADR-0757): the TSCTSF stops and joins its NRF lifecycle thread when main()
// returns. The thread must end promptly on that stop request wherever it is waiting, or SIGTERM
// would be held up by it. The TSCTSF has no NRF probe loop, so with no NRF it only waits 5 s
// between NFRegister retries -- too close to any bound to tell a stop-aware wait from one that is
// not. With an NRF running it registers at once and then waits 15 s between heartbeats, which a
// join that ignores the stop request would hold SIGTERM up for. Real nrf + tsctsf processes.

#include <chrono>
#include <csignal>
#include <sys/wait.h>
#include <thread>

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

TEST(TsctsfShutdown, SigtermExitsPromptlyWhileTheNrfLifecycleThreadWaitsBetweenHeartbeats) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777)) << "nrf did not listen on 7777";

    nf_test::SpawnedProcess tsctsf(TSCTSF_PATH);
    ASSERT_GT(tsctsf.pid(), 0) << "failed to fork tsctsf";

    // Any HTTP answer (401 without a token) means the io_context runs, so the SIGTERM watcher is
    // installed (ADR-0353) and the lifecycle thread has been started.
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientRequest probe;
    probe.method = "GET";
    probe.url = "https://127.0.0.1:7825/ntsctsf-qos-tscai/v1/tsc-app-sessions";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto resp = client.send(probe);
            return resp.has_value() && resp->status != 0;
        },
        std::chrono::seconds(10)))
        << "tsctsf did not answer on 7825";

    // NFRegister is the thread's first request; give it time to complete, after which the thread
    // waits 15 s for its first heartbeat.
    std::this_thread::sleep_for(std::chrono::seconds(1));
    ASSERT_EQ(kill(tsctsf.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(tsctsf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) ==
                0 &&
            info.si_pid == tsctsf.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited)
        << "tsctsf still running after SIGTERM: its NRF lifecycle thread did not end";
    const int status = tsctsf.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "tsctsf did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
