// ADR-0786 (follow-up of ADR-0757): the CHF stops and joins its NRF lifecycle, catalog snapshot
// refresh and CDR retention threads when main() returns. Each must end promptly on that stop
// request wherever it is waiting, or SIGTERM would be held up by it:
// - with no NRF listening, the NRF probe loop runs for about 30 s;
// - the catalog snapshot refresh waits 30 s between refreshes (config/chf.json);
// - the CDR retention sweep, when on, waits an hour between sweeps.
// Real chf process, no nrf. The CHF's CDRs go to an event bus with an unreachable broker, as in
// test_li_chf_e2e.cpp, so no Doris is needed.

#include <nlohmann/json.hpp>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <thread>

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

using json = nlohmann::json;

// A copy of config/chf.json with an event-bus CDR sink in place of Doris, plus `extra`.
std::string write_config(const std::string& name, const json& extra) {
    std::ifstream in(CHF_CONFIG_TEMPLATE);
    json cfg = json::parse(in);
    // The CI TSan leg sets CHF_CDR_EVENT_BUS_BROKERS empty (librdkafka cannot run under TSan), and
    // that overrides this file; there the CHF keeps its default direct-insert sink (CI's Doris).
    const char* brokers_env = std::getenv("CHF_CDR_EVENT_BUS_BROKERS");
    const bool bus_forced_off = brokers_env != nullptr && *brokers_env == '\0';
    cfg["cdr_direct_insert"] = bus_forced_off;
    if (!bus_forced_off) {
        cfg["cdr_event_bus_brokers"] = "127.0.0.1:9";
    }
    cfg.update(extra);
    const auto path =
        (std::filesystem::path(::testing::TempDir()) / ("chf-shutdown-" + name + ".json")).string();
    std::ofstream(path) << cfg.dump(2);
    return path;
}

// Starts the CHF with `config`, waits until it answers, sends SIGTERM and requires a normal exit
// with status 0 within 5 s (scaled for sanitizer builds, ADR-0617).
void expect_prompt_clean_exit_on_sigterm(const std::string& config) {
    ::setenv("CHF_CONFIG_FILE", config.c_str(), 1);
    nf_test::SpawnedProcess chf(CHF_PATH);
    ::unsetenv("CHF_CONFIG_FILE");
    ASSERT_GT(chf.pid(), 0) << "failed to fork chf";

    // Any HTTP answer (401 without a token) means the io_context runs, so the SIGTERM watcher is
    // installed (ADR-0353) and every thread above has been started.
    auto client = nf_test::oauth2_test_client();
    sbi_core::http2::ClientRequest probe;
    probe.method = "GET";
    probe.url = "https://127.0.0.1:7784/nchf-convergedcharging/v3/chargingdata/unknown";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto resp = client.send(probe);
            return resp.has_value() && resp->status != 0;
        },
        std::chrono::seconds(10)))
        << "chf did not answer on 7784";

    // Let the catalog snapshot refresh make its first attempt and start its 30 s wait.
    std::this_thread::sleep_for(std::chrono::seconds(1));
    ASSERT_EQ(kill(chf.pid(), SIGTERM), 0);
    const auto deadline =
        std::chrono::steady_clock::now() + nf_test::readiness_timeout(std::chrono::seconds(5));
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(chf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
            info.si_pid == chf.pid()) {
            exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(exited) << "chf still running after SIGTERM: one of its threads did not end";
    const int status = chf.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "chf did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

} // namespace

TEST(ChfShutdown, SigtermExitsPromptlyWhileTheNrfProbeAndTheCatalogRefreshWait) {
    expect_prompt_clean_exit_on_sigterm(write_config("default", json::object()));
}

TEST(ChfShutdown, SigtermExitsPromptlyWhileTheCdrRetentionSweepWaits) {
    const auto archive = std::filesystem::path(::testing::TempDir()) / "chf-shutdown-archive";
    std::filesystem::create_directories(archive);
    expect_prompt_clean_exit_on_sigterm(write_config(
        "retention", json{{"cdr_retention_days", 1}, {"cdr_archive_dir", archive.string()}}));
}
