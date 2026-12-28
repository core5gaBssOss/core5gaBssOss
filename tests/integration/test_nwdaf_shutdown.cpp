// ADR-0782 (follow-up of ADR-0757): the NWDAF stops and joins its NRF lifecycle thread when main()
// returns. The thread must end promptly on that stop request wherever it is waiting, or SIGTERM
// would be held up by it: with no NRF listening, the NRF probe loop alone runs for about 30 s.
// Real nwdaf process, no nrf. ADR-0948: nor may a peer hold it up that takes the request and never
// answers, as one does that stops at the same time.

#include "sbi_core/http2_server.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>

#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <mutex>
#include <string>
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

TEST(NwdafShutdown, SigtermDoesNotWaitForAPeerThatNeverAnswers) {
    std::mutex mutex;
    std::condition_variable changed;
    bool asked = false;
    bool released = false;
    boost::asio::io_context ioc;
    sbi_core::http2::Server nrf(ioc,
                                "127.0.0.1",
                                0,
                                {.cert_path = CERTS_DIR "/nrf/cert.pem",
                                 .key_path = CERTS_DIR "/nrf/key.pem",
                                 .ca_path = CERTS_DIR "/ca/ca.crt"});
    nrf.add_route("GET", "/nnrf-nfm/v1/nf-instances/{id}", [&](const sbi_core::http2::Request&) {
        std::unique_lock lock(mutex);
        asked = true;
        changed.notify_all();
        changed.wait(lock, [&] { return released; });
        return sbi_core::http2::Response{.status = 404, .headers = {}, .body = {}};
    });
    nrf.start();
    auto guard = boost::asio::make_work_guard(ioc);
    std::jthread server([&] { ioc.run(); });

    ::setenv(
        "NWDAF_NRF_BASE_URL", ("https://127.0.0.1:" + std::to_string(nrf.local_port())).c_str(), 1);
    nf_test::SpawnedProcess nwdaf(NWDAF_PATH);
    ::unsetenv("NWDAF_NRF_BASE_URL");
    bool waiting = false;
    {
        std::unique_lock lock(mutex);
        waiting = changed.wait_for(
            lock, nf_test::readiness_timeout(std::chrono::seconds(20)), [&] { return asked; });
    }
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientRequest probe;
    probe.method = "GET";
    probe.url = "https://127.0.0.1:7798/nnwdaf-analyticsinfo/v1/analytics";
    const bool up = nf_test::wait_until_ready([&] { return client.send(probe).has_value(); },
                                              std::chrono::seconds(10));
    const auto before = std::chrono::steady_clock::now();
    kill(nwdaf.pid(), SIGTERM);
    const int status = nwdaf.wait_for_exit(); // 30 s without the limit: the client's own
    const auto took = std::chrono::steady_clock::now() - before;
    {
        const std::lock_guard lock(mutex);
        released = true;
    }
    changed.notify_all();
    guard.reset();
    ioc.stop();
    EXPECT_TRUE(waiting) << "the nwdaf did not ask the NRF";
    EXPECT_TRUE(up) << "nwdaf did not answer on 7798";
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << status;
    EXPECT_LT(took, nf_test::readiness_timeout(std::chrono::seconds(8)));
}
