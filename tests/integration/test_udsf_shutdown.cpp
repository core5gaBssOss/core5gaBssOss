// ADR-0773 (follow-up of ADR-0757): the UDSF stops and joins its NRF lifecycle thread when main()
// returns. The thread must end promptly on that stop request wherever it is waiting, or SIGTERM
// would be held up by it: with no NRF listening, the NRF probe loop alone runs for about 30 s.
// Real udsf process, no nrf.

#include <chrono>
#include <csignal>
#include <sys/wait.h>
#include <thread>

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

TEST(UdsfShutdown, SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing) {
    nf_test::SpawnedProcess udsf(UDSF_PATH);
    ASSERT_GT(udsf.pid(), 0) << "failed to fork udsf";

    // Any HTTP answer (401 without a token) means the io_context runs, so the SIGTERM watcher is
    // installed (ADR-0353) and the lifecycle thread has been started.
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientRequest probe;
    probe.method = "GET";
    probe.url = "https://127.0.0.1:7830/nudsf-dr/v1/unknown";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto resp = client.send(probe);
            return resp.has_value() && resp->status != 0;
        },
        std::chrono::seconds(10)))
        << "udsf did not answer on 7830";

    // No NRF is running, so the lifecycle thread is in its probe loop and will be for ~30 s.
    ASSERT_EQ(kill(udsf.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(udsf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
            info.si_pid == udsf.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited) << "udsf still running after SIGTERM: its NRF lifecycle thread did not end";
    const int status = udsf.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "udsf did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
