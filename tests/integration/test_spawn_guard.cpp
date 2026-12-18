// ADR-0779: nf_test::SpawnedProcess's teardown is SIGTERM, a wait bounded by
// nf_test::teardown_timeout(), then SIGKILL and a test failure. Before ADR-0779 the wait was an
// unbounded waitpid(), so a child that ignored SIGTERM hung the test binary; the first test below
// hung until ctest's timeout then.

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>
#include <utility>

#include "spawn_guard.hpp"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

namespace {

// Waits until the child has written "ready" to its log: its SIGTERM disposition is set by then.
bool wait_for_ready(const std::string& log_path) {
    return nf_test::wait_until_ready(
        [&] {
            std::ifstream in(log_path);
            std::string line;
            return static_cast<bool>(std::getline(in, line)) && line == "ready";
        },
        std::chrono::seconds(10),
        std::chrono::milliseconds(20));
}

std::string log_path_for(const char* name) {
    return ::testing::TempDir() + "spawn_guard_" + name + "_" + std::to_string(getpid()) + ".log";
}

struct Teardown {
    ::testing::TestPartResultArray failures;
    std::chrono::steady_clock::duration took{};
};

// Destroys `child` under an intercepting reporter, so the failure the teardown reports is captured
// for the test to inspect. Only the teardown is intercepted: the caller's ASSERTs before this run
// normally and still fail the test.
void tear_down(nf_test::SpawnedProcess child, Teardown& out) {
    const ::testing::ScopedFakeTestPartResultReporter reporter(
        ::testing::ScopedFakeTestPartResultReporter::INTERCEPT_ONLY_CURRENT_THREAD, &out.failures);
    const auto start = std::chrono::steady_clock::now();
    { const nf_test::SpawnedProcess owner(std::move(child)); } // teardown runs here
    out.took = std::chrono::steady_clock::now() - start;
}

} // namespace

TEST(SpawnGuardTeardown, AChildThatIgnoresSigtermIsKilledWithinTheBoundAndFailsTheTest) {
    ASSERT_EQ(setenv("SPAWN_GUARD_TEST_IGNORE_SIGTERM", "1", 1), 0);
    const std::string log = log_path_for("ignores");
    nf_test::SpawnedProcess child(SPAWN_GUARD_TEST_CHILD_PATH, log.c_str());
    unsetenv("SPAWN_GUARD_TEST_IGNORE_SIGTERM");
    const pid_t pid = child.pid();
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(wait_for_ready(log));

    Teardown result;
    tear_down(std::move(child), result);

    // The teardown gave up at its bound, not before and not much after.
    const auto bound = nf_test::teardown_timeout();
    EXPECT_GE(result.took, bound);
    EXPECT_LT(result.took, bound + std::chrono::seconds(2));
    // It failed the test, once, saying why.
    ASSERT_EQ(result.failures.size(), 1);
    EXPECT_TRUE(result.failures.GetTestPartResult(0).nonfatally_failed());
    EXPECT_NE(
        std::string(result.failures.GetTestPartResult(0).message()).find("did not exit within"),
        std::string::npos)
        << result.failures.GetTestPartResult(0).message();
    // And the child is gone: killed and reaped, not even a zombie left.
    EXPECT_EQ(kill(pid, 0), -1);
    EXPECT_EQ(errno, ESRCH);
}

TEST(SpawnGuardTeardown, AChildThatHonoursSigtermIsReapedPromptlyWithoutAFailure) {
    unsetenv("SPAWN_GUARD_TEST_IGNORE_SIGTERM");
    const std::string log = log_path_for("honours");
    nf_test::SpawnedProcess child(SPAWN_GUARD_TEST_CHILD_PATH, log.c_str());
    const pid_t pid = child.pid();
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(wait_for_ready(log));

    Teardown result;
    tear_down(std::move(child), result);

    EXPECT_EQ(result.failures.size(), 0);
    EXPECT_LT(result.took, std::chrono::seconds(1));
    EXPECT_EQ(kill(pid, 0), -1);
    EXPECT_EQ(errno, ESRCH);
}
