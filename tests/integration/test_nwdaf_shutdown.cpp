// ADR-0782 (follow-up of ADR-0757): the NWDAF stops and joins its NRF lifecycle thread when main()
// returns. The thread must end promptly on that stop request wherever it is waiting, or SIGTERM
// would be held up by it: with no NRF listening, the NRF probe loop alone runs for about 30 s.
// Real nwdaf process, no nrf.

#include <chrono>
#include <csignal>
#include <sys/wait.h>
#include <thread>

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

TEST(NwdafShutdown, SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing) {
    nf_test::SpawnedProcess nwdaf(NWDAF_PATH);
    ASSERT_GT(nwdaf.pid(), 0) << "failed to fork nwdaf";

    // Any HTTP answer (401 without a token) means the io_context runs, so the SIGTERM watcher is
    // installed (ADR-0353) and the lifecycle thread has been started.
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientRequest probe;
    probe.method = "GET";
    probe.url = "https://127.0.0.1:7798/nnwdaf-analyticsinfo/v1/analytics";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto resp = client.send(probe);
            return resp.has_value() && resp->status != 0;
        },
        std::chrono::seconds(10)))
        << "nwdaf did not answer on 7798";

    // No NRF is running, so the lifecycle thread is in its probe loop and will be for ~30 s.
    ASSERT_EQ(kill(nwdaf.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(nwdaf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) ==
                0 &&
            info.si_pid == nwdaf.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited)
        << "nwdaf still running after SIGTERM: its NRF lifecycle thread did not end";
    const int status = nwdaf.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "nwdaf did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
