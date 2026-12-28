// ADR-0954: a store that restarts closes its connections, and the next command on each of them
// throws. In a background thread that ended the whole process (found in the v0.4.0 pilot: the ADRF
// at a restart of Valkey).

#include "sbi_core/background.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <cstdlib>
#include <netinet/in.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#include "nf_config/redis.hpp"
#include "spawn_guard.hpp"
#include "tcp_relay.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

using namespace std::chrono_literals;

TEST(KeepRunning, ALoopThatThrowsStartsAgainAndKeepsWhatIsOutsideOfIt) {
    int started = 0;
    int waited = 0;
    sbi_core::keep_running(
        "test",
        [&](int seconds) {
            waited += seconds;
            return true;
        },
        [&] {
            if (++started < 3) {
                throw std::runtime_error("the store restarts");
            }
        });
    EXPECT_EQ(started, 3);
    EXPECT_EQ(waited, 2) << "one pause after each failure, none after the end";
}

TEST(KeepRunning, AStopEndsItAlsoAfterAFailure) {
    int started = 0;
    sbi_core::keep_running(
        "test",
        [](int) { return false; },
        [&] {
            ++started;
            throw std::runtime_error("the store is away");
        });
    EXPECT_EQ(started, 1);
}

namespace {

bool reachable(std::uint16_t port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool ok = fd >= 0 && ::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
    if (fd >= 0) {
        ::close(fd);
    }
    return ok;
}

// CI has its Valkey on another port than a developer.
std::uint16_t valkey_port() {
    const char* url = std::getenv("ADRF_REDIS_URL");
    return static_cast<std::uint16_t>(url != nullptr ? sw::redis::Uri(url).connection_options().port
                                                     : 6379);
}

// Sets a variable for the processes started in its scope and puts back what was there.
class Env {
public:
    Env(std::string name, const std::string& value) : name_(std::move(name)) {
        if (const char* old = std::getenv(name_.c_str())) {
            old_ = old;
        }
        ::setenv(name_.c_str(), value.c_str(), 1);
    }
    ~Env() {
        if (old_) {
            ::setenv(name_.c_str(), old_->c_str(), 1);
        } else {
            ::unsetenv(name_.c_str());
        }
    }
    Env(const Env&) = delete;
    Env& operator=(const Env&) = delete;

private:
    std::string name_;
    std::optional<std::string> old_;
};

bool runs(pid_t pid) {
    siginfo_t info{};
    // WNOWAIT: only look; the guard of the process reaps it.
    return waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
           info.si_pid == 0;
}

} // namespace

TEST(StoreRestart, TheAdrfSurvivesARestartOfValkey) {
    const char* ds_port = std::getenv("ADRF_DATA_STORE_PORT");
    const auto store = valkey_port();
    if (!reachable(static_cast<std::uint16_t>(ds_port != nullptr ? std::stoi(ds_port) : 9030)) ||
        !reachable(store)) {
        GTEST_SKIP() << "no Doris or no Valkey here -- skipped, not passed";
    }
    nf_test::TcpRelay valkey("127.0.0.1", store);
    ASSERT_NE(valkey.port(), 0);
    const nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    std::optional<nf_test::SpawnedProcess> adrf;
    {
        const Env url("ADRF_REDIS_URL", "tcp://127.0.0.1:" + std::to_string(valkey.port()));
        const Env reaper("ADRF_REAPER_INTERVAL_SECONDS", "1");
        const Env sweeper("ADRF_RETRIEVAL_SWEEP_INTERVAL_SECONDS", "1");
        adrf.emplace(ADRF_PATH);
    }
    ASSERT_TRUE(nf_test::wait_tcp_listening(7804));
    // Several restarts, so that each of the two threads has a connection that is gone.
    for (int i = 0; i < 6; ++i) {
        std::this_thread::sleep_for(1200ms);
        ASSERT_TRUE(runs(adrf->pid())) << "the ADRF ended after restart " << i;
        valkey.drop_connections();
    }
    std::this_thread::sleep_for(2500ms);
    ASSERT_TRUE(runs(adrf->pid()));
    EXPECT_TRUE(reachable(7804));
}

// ADR-0956: the pilot's login 36 minutes after a restart of Valkey failed on such a connection.
TEST(StoreRestart, AConnectionThatDiedWhileIdleDoesNotFailTheNextCommand) {
    const auto store = valkey_port();
    if (!reachable(store)) {
        GTEST_SKIP() << "no Valkey here -- skipped, not passed";
    }
    nf_test::TcpRelay relay("127.0.0.1", store);
    ASSERT_NE(relay.port(), 0);
    const auto valkey = nf_config::connect_redis_or_die(
        "tcp://127.0.0.1:" + std::to_string(relay.port()) + "?pool_size=2", "test");
    valkey->ping();
    valkey->ping(); // both connections of the pool
    relay.drop_connections();
    std::this_thread::sleep_for(nf_config::kRedisIdleLimit + 1s);
    for (int i = 0; i < 4; ++i) {
        EXPECT_NO_THROW(valkey->ping()) << "command " << i;
    }
}
