// ADR-0792: the LI MDF2 (li-mdf) and MDF3 (li-mdf3) exit promptly on SIGTERM. Each runs the
// TS 103 221-1 clause 6.6.2 keepalive timers on a thread that ticks every 10 s and is joined at the
// end of main(); its wait between ticks must end on the shutdown request, or SIGTERM is held up by
// up to 10 s (CI run 49101580397: LiMdf.ProvisionsOverX1AndDeliversAMediatedIriToTheLemf failed at
// the test teardown's bound, ADR-0779). Real li-mdf / li-mdf3 processes; they need Valkey (their
// warrant store), so these tests skip without it, as test_li_mdf.cpp does.

#include <arpa/inet.h>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

// The Valkey port the MDF will use: its config's 6379, or the one `env_name` overrides it with (CI
// maps the service to 16379, ADR-0363).
std::uint16_t valkey_port(const char* env_name) {
    const char* url = std::getenv(env_name);
    if (url == nullptr) {
        return 6379;
    }
    const std::string text(url);
    const auto colon = text.rfind(':');
    if (colon == std::string::npos) {
        return 6379;
    }
    const auto port = std::strtoul(text.c_str() + colon + 1, nullptr, 10);
    return port > 0 && port <= 65535 ? static_cast<std::uint16_t>(port) : 6379;
}

bool tcp_open(std::uint16_t port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    const bool up = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
    ::close(fd);
    return up;
}

// Starts `path`, waits for its LI_X1 listener (opened after the keepalive thread has started and
// the shutdown handler is installed), lets the keepalive thread settle into its 10 s wait, sends
// SIGTERM and requires a normal exit with status 0 within 5 s (scaled for sanitizer builds,
// ADR-0617).
void expect_prompt_clean_exit_on_sigterm(const char* path,
                                         const char* name,
                                         unsigned short x1_port) {
    nf_test::SpawnedProcess mdf(path);
    ASSERT_GT(mdf.pid(), 0) << "failed to fork " << name;
    ASSERT_TRUE(nf_test::wait_tcp_listening(x1_port, 200))
        << name << " did not open its LI_X1 listener on " << x1_port;
    std::this_thread::sleep_for(std::chrono::seconds(1));

    ASSERT_EQ(kill(mdf.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(mdf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
            info.si_pid == mdf.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited) << name << " still running after SIGTERM: its keepalive thread did not end";
    const int status = mdf.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << name << " did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

} // namespace

TEST(LiMdfShutdown, Mdf2SigtermExitsPromptlyWhileTheKeepaliveThreadWaits) {
    if (!tcp_open(valkey_port("LI_MDF_REDIS_URL"))) {
        GTEST_SKIP() << "Valkey is not running -- the MDF2's warrant store";
    }
    expect_prompt_clean_exit_on_sigterm(LI_MDF_PATH, "li-mdf", 7805);
}

TEST(LiMdfShutdown, Mdf3SigtermExitsPromptlyWhileTheKeepaliveThreadWaits) {
    if (!tcp_open(valkey_port("LI_MDF3_REDIS_URL"))) {
        GTEST_SKIP() << "Valkey is not running -- the MDF3's warrant store";
    }
    expect_prompt_clean_exit_on_sigterm(LI_MDF3_PATH, "li-mdf3", 7811);
}
