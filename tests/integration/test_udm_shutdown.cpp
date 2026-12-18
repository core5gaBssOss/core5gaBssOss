// ADR-0769 (follow-up of ADR-0757): the UDM stops and joins its NRF lifecycle thread when main()
// returns. The thread must end promptly on that stop request wherever it is waiting, or SIGTERM
// would be held up by it: with no NRF listening, the NRF probe loop alone runs for about 30 s.
// Real udm process, no nrf.

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <sys/wait.h>
#include <thread>

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

TEST(UdmShutdown, SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing) {
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0) << "failed to fork udm";

    // Any HTTP answer (401 without a token) means the io_context runs, so the SIGTERM watcher is
    // installed (ADR-0353) and the lifecycle thread has been started.
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientRequest probe;
    probe.method = "GET";
    probe.url = "https://127.0.0.1:7780/nudm-uecm/v1/nonexistent";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto resp = client.send(probe);
            return resp.has_value() && resp->status != 0;
        },
        std::chrono::seconds(10)))
        << "udm did not answer on 7780";

    // No NRF is running, so the lifecycle thread is in its probe loop and will be for ~30 s.
    ASSERT_EQ(kill(udm.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(udm.pid()), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
            info.si_pid == udm.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited) << "udm still running after SIGTERM: its NRF lifecycle thread did not end";
    const int status = udm.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "udm did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

// The MAP listener (map_server_port, off by default) is torn down on SIGTERM too: its destructor
// wakes the accept thread, joins it, and only then closes the socket. Closing first was a data
// race on the listening fd -- the race TSan reported for the CHF's CAP listener in train 3. Under
// TSan a race report makes the process exit 66, so this test fails there without the fix.
TEST(UdmShutdown, SigtermWithTheMapListenerOnExitsCleanly) {
    constexpr std::uint16_t kMapPort = 12907;
    ::setenv("UDM_MAP_SERVER_PORT", std::to_string(kMapPort).c_str(), 1);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ::unsetenv("UDM_MAP_SERVER_PORT");
    ASSERT_GT(udm.pid(), 0) << "failed to fork udm";

    // The MAP listener starts before the SBI server, so an SBI answer means it is accepting.
    ASSERT_TRUE(nf_test::wait_tcp_listening(7780)) << "udm not listening on 7780";
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientRequest probe;
    probe.method = "GET";
    probe.url = "https://127.0.0.1:7780/nudm-uecm/v1/nonexistent";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto resp = client.send(probe);
            return resp.has_value() && resp->status != 0;
        },
        std::chrono::seconds(10)))
        << "udm did not answer on 7780";

    ASSERT_EQ(kill(udm.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        if (waitid(P_PID, static_cast<id_t>(udm.pid()), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
            info.si_pid == udm.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited) << "udm still running after SIGTERM with its MAP listener on";
    const int status = udm.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "udm did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
