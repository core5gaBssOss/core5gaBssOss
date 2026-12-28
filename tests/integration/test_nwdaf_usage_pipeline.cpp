// ADR-0885: from charging records to a policy, with the real NRF, ADRF, NWDAF and PCF and Doris.
//
//   1. Half an hour of charging records of 20 subscribers is in chf_cdr.cdr. The NWDAF computes the
//      usage per window itself (running totals become amounts), trains a model on it with the real
//      sidecar, stores it at the ADRF and takes it into use.
//   2. The PCF has subscribed to ABNORMAL_BEHAVIOUR. One subscriber uses a thousand times more than
//      usual, another as much as always: the PCF limits the session of the first at its SMF (this
//      test) and leaves the other alone.
//   3. The burst is over: the first session gets its own rules back.
//   4. A new model that is worse on the newest data does not replace the one in use.
//
// And: a day that the feature tables cannot take is not mistaken for a lack of memory, and the
// NWDAF stops at once. It does so too while a query runs that does not end (ADR-0948).
//
// Skips (not passes) without Doris, Valkey or the sidecar's interpreter.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <mysql.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sw/redis++/redis++.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "location_path.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;

constexpr int kSmfPort = 19994;
constexpr int kWindow = 10;
constexpr int kSubscribers = 20;
constexpr const char* kNwdaf = "https://127.0.0.1:7798";
constexpr const char* kPcf = "https://127.0.0.1:7783";

sbi_core::http2::TlsConfig tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt"};
}

std::string env_or(const char* name, const std::string& otherwise) {
    const char* value = std::getenv(name);
    return value != nullptr ? value : otherwise;
}

// As the NWDAF is told, where the ports are not the shipped ones.
int doris_port() {
    return std::stoi(env_or("NWDAF_FEATURE_STORE_PORT", "9030"));
}

class Doris {
public:
    Doris() : conn_(mysql_init(nullptr)) {
        my_bool off = 0;
        mysql_options(conn_, MYSQL_OPT_SSL_ENFORCE, &off);
        mysql_options(conn_, MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &off);
        up_ = mysql_real_connect(
                  conn_, "127.0.0.1", "root", "", "chf_features", doris_port(), nullptr, 0) !=
              nullptr;
    }
    ~Doris() { mysql_close(conn_); }
    bool up() const { return up_; }
    void run(const std::string& sql) {
        ASSERT_EQ(mysql_query(conn_, sql.c_str()), 0) << mysql_error(conn_);
    }
    double number(const std::string& sql) {
        if (mysql_query(conn_, sql.c_str()) != 0) {
            ADD_FAILURE() << mysql_error(conn_);
            return -1;
        }
        MYSQL_RES* res = mysql_store_result(conn_);
        const MYSQL_ROW row = res != nullptr ? mysql_fetch_row(res) : nullptr;
        const double out = row != nullptr && row[0] != nullptr ? std::strtod(row[0], nullptr) : -1;
        mysql_free_result(res);
        return out;
    }

private:
    MYSQL* conn_;
    bool up_ = false;
};

std::string supi(int i) {
    return "imsi-99970088500" + std::to_string(1000 + i);
}

std::string row(const std::string& run, int i, int n, double total, std::int64_t at) {
    const auto when = "FROM_UNIXTIME(" + std::to_string(at) + ")";
    return "(DATE(" + when + "),'" + supi(i) + "','adv01-" + run + "-" + std::to_string(i) + "'," +
           std::to_string(n) + ",'PDU','Update',1," +
           std::to_string(static_cast<std::int64_t>(total)) + "," + when +
           R"(,'PDUSession','{"PDUSession":{"pduSessionInformation":{"dnnId":"internet"}}}'))";
}
constexpr const char* kInsert =
    "INSERT INTO chf_cdr.cdr (recorded_date, subscriber_identifier, charging_data_ref, "
    "invocation_sequence_number, service_type, operation, rating_group, used_total_volume, "
    "recorded_at, charging_information_type, service_charging_information) VALUES ";

// The N7 side of an SMF.
class Smf {
public:
    Smf() : server_(ioc_, "127.0.0.1", kSmfPort, tls()) {
        server_.add_route("POST", "/n7/{supi}/update", [this](const sbi_core::http2::Request& req) {
            {
                const std::lock_guard lock(mutex_);
                const auto rules = json::parse(req.body).at("smPolicyDecision").at("sessRules");
                uplinks_.emplace_back(
                    req.path_params.at("supi"),
                    rules.begin().value().at("authSessAmbr").at("uplink").get<std::string>());
            }
            changed_.notify_all();
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Smf() {
        ioc_.stop();
        thread_.join();
    }
    bool until(std::size_t count, std::chrono::seconds limit) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, limit, [&] { return uplinks_.size() >= count; });
    }
    std::vector<std::pair<std::string, std::string>> uplinks() {
        const std::lock_guard lock(mutex_);
        return uplinks_;
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::pair<std::string, std::string>> uplinks_;
};

bool wait_up(sbi_core::http2::Client& c, const std::string& url) {
    for (int i = 0; i < 150; ++i) {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = url;
        if (auto r = c.send(req); r && r->status != 0) {
            return true;
        }
        std::this_thread::sleep_for(200ms);
    }
    return false;
}

json read_json(const std::string& path) {
    std::ifstream in(path);
    return json::parse(in);
}

} // namespace

TEST(NwdafUsagePipeline, ChargingRecordsBecomeAModelAndAModelAPolicy) {
    const auto python =
        env_or("NWDAF_TRAINING_PYTHON", std::string(NWDAF_TRAINING_DIR) + "/.venv/bin/python3");
    if (!std::filesystem::exists(python)) {
        GTEST_SKIP() << "no training sidecar interpreter at " << python
                     << " -- skipped, not passed";
    }
    Doris doris;
    if (!doris.up()) {
        GTEST_SKIP() << "no Apache Doris -- skipped, not passed";
    }
    std::optional<sw::redis::Redis> redis;
    try {
        redis.emplace(env_or("NWDAF_REDIS_URL", "tcp://127.0.0.1:6379"));
        for (const char* key : {"nwdaf:mlmodel:ABNORMAL_BEHAVIOUR",
                                "nwdaf:mltrain:ABNORMAL_BEHAVIOUR",
                                "nwdaf:mldegraded:ABNORMAL_BEHAVIOUR",
                                "nwdaf:anlf:model:ABNORMAL_BEHAVIOUR",
                                "nwdaf:anlf:mlsub:NF_LOAD",
                                "nwdaf:anlf:mlsub:NF_LOAD:alive",
                                "nwdaf:anlf:mlsub:ABNORMAL_BEHAVIOUR",
                                "nwdaf:anlf:mlsub:ABNORMAL_BEHAVIOUR:alive",
                                "nwdaf:usage:refresh",
                                "nwdaf:usage:refreshed:10",
                                "nwdaf:mlprov:subs"}) {
            redis->del(key);
        }
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey (" << e.what() << ") -- skipped, not passed";
    }

    // 1. Half an hour of records, one per window: running totals.
    const auto now = static_cast<std::int64_t>(doris.number("SELECT UNIX_TIMESTAMP(NOW())"));
    const auto run = std::to_string(now);
    const auto remove_rows = [&doris] {
        doris.run("DELETE FROM chf_cdr.cdr WHERE subscriber_identifier LIKE 'imsi-99970088500%' "
                  "AND recorded_date >= DATE_SUB(CURDATE(), INTERVAL 1 DAY)");
        doris.run("DELETE FROM chf_features.subscriber_usage WHERE window_seconds = " +
                  std::to_string(kWindow) +
                  " AND window_start >= DATE_SUB(CURDATE(), INTERVAL 2 DAY)");
    };
    remove_rows();
    std::vector<double> totals(kSubscribers, 0);
    constexpr int kWindows = 180;
    std::string rows;
    for (int w = 0; w < kWindows; ++w) {
        for (int i = 0; i < kSubscribers; ++i) {
            totals[i] += 1.5e6 + 1e6 * ((w * 7 + i * 3) % 10) / 10.0;
            rows += (rows.empty() ? "" : ",") +
                    row(run, i, w + 1, totals[i], now - (kWindows - w) * kWindow);
        }
    }
    doris.run(kInsert + rows);
    // ADR-0949: a session that ended with two services, one final record for each. The first had
    // 1,000,000 of its octets in an Update.
    const auto ended = [&](int n, int rating_group, double used, const char* operation) {
        auto out = row(run, kSubscribers, n, used, now - (10 - n) * kWindow);
        const std::string as_update = "'Update',1,";
        return out.replace(out.find(as_update),
                           as_update.size(),
                           "'" + std::string(operation) + "'," + std::to_string(rating_group) +
                               ",");
    };
    doris.run(kInsert + ended(2, 1, 1'000'000, "Update") + "," + ended(3, 1, 1'200'000, "Release") +
              "," + ended(3, 2, 500'000, "Release"));

    const auto dir = std::filesystem::temp_directory_path() / ("adv01-" + run);
    std::filesystem::create_directories(dir);
    auto config = read_json(CONFIG_DIR "/nwdaf.json");
    auto& usage = config["usage_model"];
    usage["window_seconds"] = kWindow;
    usage["refresh_seconds"] = 2;
    usage["lookback_seconds"] = 60;
    usage["history_days"] = 1;
    usage["training_max_rows"] = 5000000;
    usage["floor_octets"] = 1000000;
    usage["min_inferences"] = 1000000; // the accuracy in use has its own test
    config["notification_interval_seconds"] = 2;
    config["ml_model_provision"]["retry_seconds"] = 2;
    config["mtlf"]["events"] = {"ABNORMAL_BEHAVIOUR"};
    config["mtlf"]["check_interval_seconds"] = 2;
    usage["retrain_seconds"] = 20;
    config["ml_model_provision"]["events"] = {"ABNORMAL_BEHAVIOUR"};
    config["training"]["python"] = python;
    config["training"]["workdir"] = (dir / "work").string();
    // The real trainer; a second model is made out to be worse than the one in use.
    config["training"]["script"] = (dir / "train.py").string();
    std::ofstream(dir / "train.py")
        << "import json, runpy, sys\n"
           "sys.path.insert(0, '" NWDAF_TRAINING_DIR "')\n"
           "try:\n"
           "    runpy.run_path('" NWDAF_TRAINING_DIR "/train_nf_load.py', run_name='__main__')\n"
           "except SystemExit as end:\n"
           "    if end.code:\n"
           "        raise\n"
           "path = sys.argv[sys.argv.index('--report') + 1]\n"
           "report = json.load(open(path))\n"
           "if 'previous_accuracy_pct' in report:\n"
           "    report['previous_accuracy_pct'] = report['accuracy_pct'] + 1\n"
           "    json.dump(report, open(path, 'w'))\n";
    config["role"] = "anlf";
    config["data_collection_via_dccf"] = false;
    std::ofstream(dir / "nwdaf.json") << config.dump();
    config["role"] = "mtlf";
    config["port"] = 7797;
    config["metrics_bind_address"] = "0.0.0.0:9486";
    config["self_base_url"] = "https://127.0.0.1:7797";
    std::ofstream(dir / "mtlf.json") << config.dump();
    auto pcf_config = read_json(CONFIG_DIR "/pcf.json");
    pcf_config["nwdaf_base_url"] = kNwdaf;
    pcf_config["analytics_actions"] = {
        {{"excepId", "UNEXPECTED_LARGE_RATE_FLOW"},
         {"minLevel", 5},
         {"minConfidence", 60},
         {"dnns", {"internet"}},
         {"holdSeconds", 6},
         {"maxSessionAmbr", {{"uplink", "5 Mbps"}, {"downlink", "5 Mbps"}}}}};
    std::ofstream(dir / "pcf.json") << pcf_config.dump();

    Smf smf;
    sbi_core::http2::Client c(tls());
    nf_test::attach_test_tokens(c);
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(wait_up(c, "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances"));
    nf_test::SpawnedProcess adrf(ADRF_PATH);
    ASSERT_TRUE(wait_up(c, "https://127.0.0.1:7804/nadrf-datamanagement/v1/data-store-records"));
    setenv("NWDAF_CONFIG_FILE", (dir / "nwdaf.json").c_str(), 1);
    setenv("PCF_CONFIG_FILE", (dir / "pcf.json").c_str(), 1);
    nf_test::SpawnedProcess nwdaf(NWDAF_PATH);
    setenv("NWDAF_CONFIG_FILE", (dir / "mtlf.json").c_str(), 1);
    nf_test::SpawnedProcess mtlf(NWDAF_PATH);
    ASSERT_TRUE(wait_up(c, std::string(kNwdaf) + "/nnwdaf-analyticsinfo/v1/analytics"));
    nf_test::SpawnedProcess pcf(PCF_PATH);
    unsetenv("NWDAF_CONFIG_FILE");
    unsetenv("PCF_CONFIG_FILE");
    ASSERT_TRUE(wait_up(c, std::string(kPcf) + "/npcf-smpolicycontrol/v1/sm-policies/x"));

    for (const int i : {0, 1}) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(kPcf) + "/npcf-smpolicycontrol/v1/sm-policies";
        req.headers.emplace("content-type", "application/json");
        req.body = json{{"supi", supi(i)},
                        {"pduSessionId", 1},
                        {"pduSessionType", "IPV4"},
                        {"dnn", "internet"},
                        {"notificationUri",
                         "https://127.0.0.1:" + std::to_string(kSmfPort) + "/n7/" + supi(i)},
                        {"sliceInfo", {{"sst", 1}}},
                        {"subsSessAmbr", {{"uplink", "200 Mbps"}, {"downlink", "200 Mbps"}}}}
                       .dump();
        const auto resp = c.send(req);
        ASSERT_TRUE(resp.has_value()) << resp.error();
        ASSERT_EQ(resp->status, 201) << resp->body;
    }

    std::optional<std::string> in_use;
    for (int i = 0; i < 240 && !in_use; ++i) {
        std::this_thread::sleep_for(500ms);
        if (const auto value = redis->get("nwdaf:anlf:model:ABNORMAL_BEHAVIOUR")) {
            in_use = *value;
        }
    }
    ASSERT_TRUE(in_use) << "no model came into use";
    const auto model = json::parse(*redis->get("nwdaf:mlmodel:ABNORMAL_BEHAVIOUR"));
    EXPECT_GE(model.value("accuracyPct", 0), 70) << model;
    EXPECT_EQ(model.value("dataSetId", ""), "chf_features.subscriber_usage") << model;
    // Amounts, not running totals: what was used is the last total.
    EXPECT_NEAR(doris.number("SELECT SUM(used_octets) FROM chf_features.subscriber_usage WHERE "
                             "window_seconds = 10 AND subscriber_identifier = '" +
                             supi(5) + "'"),
                totals[5],
                1);
    EXPECT_NEAR(doris.number("SELECT SUM(used_octets) FROM chf_features.subscriber_usage WHERE "
                             "window_seconds = 10 AND subscriber_identifier = '" +
                             supi(kSubscribers) + "'"),
                1'700'000,
                1);
    EXPECT_TRUE(smf.uplinks().empty());

    // 2. One burst, one as always. (The session was idle while the model was trained.)
    const auto burst = static_cast<std::int64_t>(doris.number("SELECT UNIX_TIMESTAMP(NOW())"));
    doris.run(kInsert + row(run, 0, kWindows + 1, totals[0] + 2e9, burst) + "," +
              row(run, 1, kWindows + 1, totals[1] + 2e6, burst));
    ASSERT_TRUE(smf.until(1, 30s)) << "the PCF did not limit the session";
    EXPECT_EQ(smf.uplinks()[0], std::pair(supi(0), std::string("5 Mbps")));

    // 3. The end.
    ASSERT_TRUE(smf.until(2, 60s)) << "the session did not get its rules back";
    EXPECT_EQ(smf.uplinks()[1], std::pair(supi(0), std::string("200 Mbps")));
    EXPECT_EQ(smf.uplinks().size(), 2U);

    // 4. Trained again, and the worse model is not taken.
    const auto before = json::parse(*redis->get("nwdaf:mlmodel:ABNORMAL_BEHAVIOUR"));
    json after = before;
    for (int i = 0; i < 120 && after.at("trainedAt") == before.at("trainedAt"); ++i) {
        std::this_thread::sleep_for(500ms);
        after = json::parse(*redis->get("nwdaf:mlmodel:ABNORMAL_BEHAVIOUR"));
    }
    EXPECT_NE(after.at("trainedAt"), before.at("trainedAt")) << "not trained again";
    EXPECT_EQ(after.at("modelUniqueId"), model.at("modelUniqueId"));

    remove_rows();
    redis->del("nwdaf:mlmodel:ABNORMAL_BEHAVIOUR");
    redis->del("nwdaf:anlf:model:ABNORMAL_BEHAVIOUR");
    std::filesystem::remove_all(dir);
}

// Found by CI on 2026-12-25: records from before the feature tables' first partition. The NWDAF
// read them in 2, 4 ... 256 parts, as if Doris had too little memory, and did not stop for SIGTERM.
TEST(NwdafUsagePipeline, ADayWithoutPartitionIsNoLackOfMemoryAndDoesNotDelayTheStop) {
    Doris doris;
    if (!doris.up()) {
        GTEST_SKIP() << "no Apache Doris -- skipped, not passed";
    }
    std::optional<sw::redis::Redis> redis;
    try {
        redis.emplace(env_or("NWDAF_REDIS_URL", "tcp://127.0.0.1:6379"));
        redis->del({"nwdaf:usage:refresh", "nwdaf:usage:refreshed:10"});
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey (" << e.what() << ") -- skipped, not passed";
    }
    // The feature tables go back 30 days, the charging records 400.
    const auto remove_row = [&doris] {
        doris.run("DELETE FROM chf_cdr.cdr WHERE subscriber_identifier = '" + supi(99) +
                  "' AND recorded_date >= DATE_SUB(CURDATE(), INTERVAL 40 DAY)");
    };
    remove_row();
    const auto now = static_cast<std::int64_t>(doris.number("SELECT UNIX_TIMESTAMP(NOW())"));
    doris.run(kInsert + row(std::to_string(now), 99, 1, 1e6, now - 35 * 86400));

    const auto dir = std::filesystem::temp_directory_path() / ("adv01-stop-" + std::to_string(now));
    std::filesystem::create_directories(dir);
    auto config = read_json(CONFIG_DIR "/nwdaf.json");
    config["role"] = "anlf";
    config["data_collection_via_dccf"] = false;
    config["usage_model"]["window_seconds"] = kWindow;
    config["usage_model"]["refresh_seconds"] = 1;
    config["usage_model"]["history_days"] = 40;
    std::ofstream(dir / "nwdaf.json") << config.dump();

    sbi_core::http2::Client c(tls());
    nf_test::attach_test_tokens(c);
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(wait_up(c, "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances"));
    setenv("NWDAF_CONFIG_FILE", (dir / "nwdaf.json").c_str(), 1);
    testing::internal::CaptureStdout();
    std::chrono::steady_clock::time_point stop;
    bool up = false;
    {
        nf_test::SpawnedProcess nwdaf(NWDAF_PATH);
        unsetenv("NWDAF_CONFIG_FILE");
        up = wait_up(c, std::string(kNwdaf) + "/nnwdaf-analyticsinfo/v1/analytics");
        std::this_thread::sleep_for(8s); // several refreshes
        stop = std::chrono::steady_clock::now();
    }
    const auto took = std::chrono::steady_clock::now() - stop;
    const auto log = testing::internal::GetCapturedStdout();
    remove_row();
    redis->del("nwdaf:usage:refresh");
    std::filesystem::remove_all(dir);
    EXPECT_TRUE(up);
    EXPECT_NE(log.find("no partition for this tuple"), std::string::npos) << log;
    EXPECT_EQ(log.find("parts from now on"), std::string::npos) << log;
    EXPECT_LT(took, nf_test::readiness_timeout(5s)) << log;
}

namespace {

// Stands between the NWDAF and Doris. The query that fills a feature table is kept back, so to the
// NWDAF it runs without an end.
class EndlessQuery {
public:
    EndlessQuery() {
        listener_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        auto at = loopback(0);
        socklen_t size = sizeof(at);
        if (::bind(listener_, reinterpret_cast<sockaddr*>(&at), size) == 0 &&
            ::listen(listener_, 8) == 0 &&
            ::getsockname(listener_, reinterpret_cast<sockaddr*>(&at), &size) == 0) {
            port_ = ntohs(at.sin_port);
        }
        accepts_ = std::jthread([this](const std::stop_token& stop) {
            while (!stop.stop_requested()) {
                pollfd wait{.fd = listener_, .events = POLLIN, .revents = 0};
                if (::poll(&wait, 1, 100) > 0) {
                    const int nwdaf = ::accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC);
                    relays_.emplace_back(
                        [this, nwdaf](const std::stop_token& s) { relay(nwdaf, s); });
                }
            }
        });
    }
    EndlessQuery(const EndlessQuery&) = delete;
    EndlessQuery& operator=(const EndlessQuery&) = delete;
    ~EndlessQuery() {
        accepts_.request_stop();
        accepts_.join();
        relays_.clear();
        ::close(listener_);
    }
    int port() const { return port_; }
    bool running() const { return running_; }

private:
    static sockaddr_in loopback(int port) {
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_port = htons(static_cast<std::uint16_t>(port));
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        return at;
    }
    void relay(int nwdaf, const std::stop_token& stop) {
        const int doris = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        auto at = loopback(doris_);
        bool open = ::connect(doris, reinterpret_cast<sockaddr*>(&at), sizeof(at)) == 0;
        std::array<char, 65536> buffer{};
        while (open && !stop.stop_requested()) {
            std::array<pollfd, 2> wait{{{nwdaf, POLLIN, 0}, {doris, POLLIN, 0}}};
            if (::poll(wait.data(), wait.size(), 100) <= 0) {
                continue;
            }
            for (int from = 0; from < 2 && open; ++from) {
                if (wait[from].revents == 0) {
                    continue;
                }
                const auto n = ::recv(wait[from].fd, buffer.data(), buffer.size(), 0);
                if (n <= 0) {
                    open = false;
                } else if (from == 0 &&
                           std::string_view(buffer.data(), n).contains("INSERT INTO")) {
                    running_ = true;
                } else {
                    open = ::send(wait[1 - from].fd, buffer.data(), n, MSG_NOSIGNAL) == n;
                }
            }
        }
        ::close(doris);
        ::close(nwdaf);
    }

    const int doris_ = doris_port();
    int listener_ = -1;
    int port_ = 0;
    std::atomic<bool> running_{false};
    std::vector<std::jthread> relays_; // only accepts_, and the destructor after it
    std::jthread accepts_;
};

} // namespace

TEST(NwdafUsagePipeline, AQueryWithoutAnEndDoesNotHoldUpTheStop) {
    if (Doris doris; !doris.up()) {
        GTEST_SKIP() << "no Apache Doris -- skipped, not passed";
    }
    try {
        sw::redis::Redis redis(env_or("NWDAF_REDIS_URL", "tcp://127.0.0.1:6379"));
        redis.del("nwdaf:usage:refresh");
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey (" << e.what() << ") -- skipped, not passed";
    }
    const auto own_port = std::to_string(doris_port());
    EndlessQuery between;
    ASSERT_NE(between.port(), 0);
    ::setenv("NWDAF_FEATURE_STORE_HOST", "127.0.0.1", 1);
    ::setenv("NWDAF_FEATURE_STORE_PORT", std::to_string(between.port()).c_str(), 1);
    nf_test::SpawnedProcess nwdaf{NWDAF_PATH};
    ::setenv("NWDAF_FEATURE_STORE_PORT", own_port.c_str(), 1);
    sbi_core::http2::Client client(tls());
    ASSERT_TRUE(wait_up(client, std::string(kNwdaf) + "/nnwdaf-analyticsinfo/v1/analytics"));
    const auto until = std::chrono::steady_clock::now() + nf_test::readiness_timeout(20s);
    while (!between.running() && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(50ms);
    }
    ASSERT_TRUE(between.running()) << "the nwdaf did not compute the features";
    const auto before = std::chrono::steady_clock::now();
    ASSERT_EQ(::kill(nwdaf.pid(), SIGTERM), 0);
    std::jthread last([&, pid = nwdaf.pid()](const std::stop_token& stop) {
        // Without the change it would never end.
        const auto limit = before + nf_test::readiness_timeout(15s);
        while (!stop.stop_requested() && std::chrono::steady_clock::now() < limit) {
            std::this_thread::sleep_for(50ms);
        }
        if (!stop.stop_requested()) {
            ::kill(pid, SIGKILL);
        }
    });
    const int status = nwdaf.wait_for_exit();
    last.request_stop();
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "the nwdaf waited for the query";
}
