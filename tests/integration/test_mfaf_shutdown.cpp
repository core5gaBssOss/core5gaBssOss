// ADR-0781 (follow-up of ADR-0757): the MFAF stops and joins its NRF lifecycle thread when main()
// returns. The thread must end promptly on that stop request wherever it is waiting, or SIGTERM
// would be held up by it: with no NRF listening, the NRF probe loop alone runs for about 30 s.
// Real mfaf process, no nrf.

#include <chrono>
#include <csignal>
#include <sys/wait.h>
#include <thread>

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

#if defined(__SANITIZE_THREAD__)
#define MFAF_SHUTDOWN_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define MFAF_SHUTDOWN_TSAN 1
#endif
#endif

TEST(MfafShutdown, SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing) {
#ifdef MFAF_SHUTDOWN_TSAN
    // Train 3: under TSan the mfaf stopped after creating its event bus producer and never
    // listened (50 s, "did not answer on 7800"). librdkafka's broker threads are C11 thrd_create
    // threads, invisible to ThreadSanitizer, and the MFAF cannot run without its bus
    // (event_bus_brokers is required). Skipped, not passed, as every other MFAF test (ADR-0781).
    GTEST_SKIP() << "librdkafka's C11-thread broker threads are invisible to ThreadSanitizer -- "
                    "MFAF test skipped, not passed (as test_mfaf.cpp)";
#endif
    nf_test::SpawnedProcess mfaf(MFAF_PATH);
    ASSERT_GT(mfaf.pid(), 0) << "failed to fork mfaf";

    // Any HTTP answer (401 without a token) means the io_context runs, so the SIGTERM watcher is
    // installed (ADR-0353) and the lifecycle thread has been started.
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientRequest probe;
    probe.method = "GET";
    probe.url = "https://127.0.0.1:7800/nmfaf-3dadatamanagement/v1/unknown";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto resp = client.send(probe);
            return resp.has_value() && resp->status != 0;
        },
        std::chrono::seconds(10)))
        << "mfaf did not answer on 7800";

    // No NRF is running, so the lifecycle thread is in its probe loop and will be for ~30 s.
    ASSERT_EQ(kill(mfaf.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(mfaf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
            info.si_pid == mfaf.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited) << "mfaf still running after SIGTERM: its NRF lifecycle thread did not end";
    const int status = mfaf.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "mfaf did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
