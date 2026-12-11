// ADR-0741: the NWDAF's OAM data collection (TS 23.288 6.2.3.2) -- nfs/nwdaf/src/oam_collect.cpp.
// Pure parts with files the simulator's own generator builds; then the collector against the
// real simulators/oam-pm binary (ADR-0740) and Valkey (NWDAF_REDIS_URL, default
// tcp://127.0.0.1:16379 as in CI), on ports 28781-28782.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sw/redis++/redis++.h>
#include <thread>

#include "collection_store.hpp"
#include "oam_collect.hpp"
#include "pm_generator.hpp"
#include "sim_config.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

const std::string kOam = "https://127.0.0.1:28781";

json read_json(const char* path) {
    std::ifstream in(path);
    return json::parse(in);
}

sa5_gen::FileInfo file_info(const std::string& location) {
    sa5_gen::FileInfo f;
    f.fileLocation = location;
    f.fileDataType = sa5_gen::FileDataType{sa5_gen::FileDataType::Performance};
    f.fileFormat = std::string(nwdaf::kSimulatedPmFileFormat);
    return f;
}

TEST(NwdafOamCollect, ConfigComesFromNwdafJsonAndIsOffWithoutABaseUrl) {
    const auto config = read_json(NWDAF_CONFIG);
    const auto off = nwdaf::parse_oam_collect_config(config, std::nullopt);
    ASSERT_TRUE(off.has_value());
    EXPECT_FALSE(off->has_value());
    const auto on = nwdaf::parse_oam_collect_config(config, std::string(kOam + "/"));
    ASSERT_TRUE(on.has_value()) << on.error();
    ASSERT_TRUE(on->has_value());
    EXPECT_EQ((*on)->base_url, kOam);
    ASSERT_EQ((*on)->jobs.size(), 2U);
    EXPECT_EQ(*(*on)->jobs[0].iOCName, "NRCellDU");
    EXPECT_EQ((*on)->jobs[1].reportingMethod->value, "file");
}

TEST(NwdafOamCollect, OnlyFilesFromTheConfiguredOamInTheKnownFormatAreFetched) {
    EXPECT_FALSE(nwdaf::refusal_reason(file_info(kOam + "/oam-pm/files/a.json"), kOam));
    // Another host, or a prefix trick on the same one.
    EXPECT_TRUE(nwdaf::refusal_reason(file_info("https://10.0.0.9:28781/x.json"), kOam));
    EXPECT_TRUE(nwdaf::refusal_reason(file_info(kOam + "0/x.json"), kOam));
    auto wrong_format = file_info(kOam + "/f.json");
    wrong_format.fileFormat = "XML";
    EXPECT_TRUE(nwdaf::refusal_reason(wrong_format, kOam));
    auto trace = file_info(kOam + "/f.json");
    trace.fileDataType = sa5_gen::FileDataType{sa5_gen::FileDataType::Trace};
    EXPECT_TRUE(nwdaf::refusal_reason(trace, kOam));
}

TEST(NwdafOamCollect, APmFileBecomesOneRecordPerObjectMeasurementAndPeriod) {
    auto sim = oam_pm::parse_sim_config(read_json(OAM_PM_CONFIG));
    ASSERT_TRUE(sim.has_value());
    oam_pm::JobSpec job{.job_id = "job-1",
                        .objects = {0, 1},
                        .measurements = {"DRB.UEThpDl", "DRB.AirIfDelayDl"},
                        .granularity_seconds = 300};
    const auto begin = *sbi_core::parse_rfc3339("2026-12-03T10:00:00Z");
    const auto file = oam_pm::build_pm_file(*sim, job, begin, begin + std::chrono::seconds(900));
    const auto records = nwdaf::records_from_pm_file(file);
    ASSERT_TRUE(records.has_value()) << records.error();
    ASSERT_EQ(records->size(), 3U * 2U * 2U); // periods x objects x measurements
    const auto& r = records->front();
    EXPECT_TRUE(r["simulated"].get<bool>());
    EXPECT_EQ(r["jobId"], "job-1");
    EXPECT_EQ(r["iOCName"], "NRCellDU");
    EXPECT_EQ(r["name"], "DRB.UEThpDl");
    EXPECT_EQ(r["unit"], "kbit/s");
    EXPECT_TRUE(r.contains("value"));
    EXPECT_EQ(r["perSnssai"].size(), 2U);
    EXPECT_TRUE(r.contains("beginTime") && r.contains("endTime"));

    auto other = file;
    other["format"] = "TS 28.550 XML";
    EXPECT_FALSE(nwdaf::records_from_pm_file(other).has_value());
    EXPECT_FALSE(nwdaf::records_from_pm_file(json{{"format", "x"}}).has_value());
}

// --- against the real simulator and Valkey -------------------------------------------------

sbi_core::http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt"};
}

std::string redis_url() {
    const char* env = std::getenv("NWDAF_REDIS_URL");
    return env != nullptr ? env : "tcp://127.0.0.1:16379";
}

TEST(NwdafOamCollect, CollectsFromTheRealSimulatorIntoTheOamPmTimeline) {
    // The simulator: config/oam-pm.json on this test's ports, one-second periods.
    auto sim_cfg = read_json(OAM_PM_CONFIG);
    sim_cfg["port"] = 28781;
    sim_cfg["metrics_bind_address"] = "127.0.0.1:28782";
    sim_cfg["advertised_base_url"] = kOam;
    sim_cfg["min_granularity_seconds"] = 1;
    sim_cfg["tick_interval_ms"] = 100;
    const auto path = (std::filesystem::temp_directory_path() / "nwdaf_oam_collect.json").string();
    std::ofstream(path) << sim_cfg.dump();
    ::setenv("OAM-PM_CONFIG_FILE", path.c_str(), 1);
    nf_test::SpawnedProcess sim(OAM_PM_PATH);
    ::unsetenv("OAM-PM_CONFIG_FILE");

    // The NWDAF side: its own collection timeline in Valkey, under a unique source name.
    auto redis = std::make_shared<sw::redis::Redis>(redis_url());
    redis->del(std::string("nwdaf:collected:") + nwdaf::kOamPmSource);
    nwdaf::CollectionStore store(redis, std::chrono::hours(1), 10000);
    sbi_core::http2::Client client(test_tls());
    std::mutex client_mutex;
    std::mutex outcomes_mutex;
    std::map<std::string, int> outcomes;
    auto nwdaf_cfg = nwdaf::parse_oam_collect_config(read_json(NWDAF_CONFIG), kOam);
    ASSERT_TRUE(nwdaf_cfg.has_value() && nwdaf_cfg->has_value());
    for (auto& job : (*nwdaf_cfg)->jobs) {
        job.granularityPeriod = 1;
        job.reportingPeriod = 1;
    }
    nwdaf::OamCollector collector(std::move(**nwdaf_cfg),
                                  store,
                                  redis,
                                  client,
                                  client_mutex,
                                  [&](std::string_view outcome, const std::string&) {
                                      const std::lock_guard lock(outcomes_mutex);
                                      ++outcomes[std::string(outcome)];
                                  });

    // The NWDAF's consumerReference route, on an in-process server.
    boost::asio::io_context ioc;
    auto guard = boost::asio::make_work_guard(ioc);
    sbi_core::http2::Server server(ioc, "127.0.0.1", 0, test_tls());
    server.add_route(
        "POST",
        "/nwdaf-inbound/v1/oam-file-ready",
        [&](const sbi_core::http2::Request& req) { return collector.on_notification(req); },
        sbi_core::http2::RouteAuth::None);
    server.start();
    std::thread io([&ioc] { ioc.run(); });
    const auto consumer = "https://127.0.0.1:" + std::to_string(server.local_port()) +
                          "/nwdaf-inbound/v1/oam-file-ready";

    bool ready = false;
    for (int i = 0; i < 100 && !ready; ++i) {
        ready = collector.setup(consumer);
        if (!ready) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    ASSERT_TRUE(ready) << "subscription and jobs not created at the simulator";

    // Both jobs report every second: wait for records of both object classes, and for the second
    // delivery's outcome, which is counted after its records reach the store (ADR-0756: the CI run
    // of PR #162 read the count 6 ms too early).
    bool cells = false;
    bool n3 = false;
    const auto collected_twice = [&] {
        const std::lock_guard lock(outcomes_mutex);
        return outcomes["collected"] >= 2;
    };
    for (int i = 0; i < 100 && !(cells && n3 && collected_twice()); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto now = std::chrono::system_clock::now();
        for (const auto& e :
             store.events(nwdaf::kOamPmSource, now - std::chrono::minutes(1), now)) {
            cells = cells || e.event["iOCName"] == "NRCellDU";
            n3 = n3 || e.event["iOCName"] == "EP_N3";
            EXPECT_TRUE(e.event["simulated"].get<bool>());
        }
    }
    EXPECT_TRUE(cells);
    EXPECT_TRUE(n3);
    {
        const std::lock_guard lock(outcomes_mutex);
        EXPECT_GE(outcomes["collected"], 2);
        EXPECT_EQ(outcomes["refused"], 0);
        EXPECT_EQ(outcomes["fetch_failed"], 0);
    }

    // A repeated notification of an already-collected file is dropped before the fetch (the
    // "duplicate" outcome), so its records are not stored twice.
    sbi_core::http2::Request again;
    sa5_gen::NotifyFileReady n;
    n.href = kOam;
    n.notificationId = 1;
    n.notificationType = "notifyFileReady";
    n.eventTime = sbi_core::format_rfc3339(std::chrono::system_clock::now());
    n.systemDN = "SubNetwork=5gc-r19-lab";
    // Every collected file's location is in Valkey's dedupe set; take one.
    const auto keys = [&] {
        std::vector<std::string> out;
        redis->keys("nwdaf:oam:file:*", std::back_inserter(out));
        return out;
    }();
    ASSERT_FALSE(keys.empty());
    n.fileInfoList =
        std::vector{file_info(keys.front().substr(std::string("nwdaf:oam:file:").size()))};
    again.body = json(n).dump();
    EXPECT_EQ(collector.on_notification(again).status, 204);
    {
        const std::lock_guard lock(outcomes_mutex);
        EXPECT_GE(outcomes["duplicate"], 1);
    }

    // A malformed notification is a 400 with the TS 28.623 ErrorResponse body.
    sbi_core::http2::Request bad;
    bad.body = R"({"notificationType":"notifyFileReady"})";
    const auto resp = collector.on_notification(bad);
    EXPECT_EQ(resp.status, 400);
    EXPECT_TRUE(json::parse(resp.body)["error"].contains("errorInfo"));

    ioc.stop();
    io.join();
    for (const auto& k : keys) {
        redis->del(k);
    }
    redis->del(std::string("nwdaf:collected:") + nwdaf::kOamPmSource);
}

} // namespace
