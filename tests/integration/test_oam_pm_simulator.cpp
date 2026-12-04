// ADR-0740: the SIMULATED OAM performance-data source (simulators/oam-pm). Service-level tests
// drive OamPmService directly with a fake clock; the HTTP/2 tests run its routes on an in-process
// server and a notification receiver on ephemeral ports; the last test runs the real binary.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include "catalogue.hpp"
#include "oam_pm_service.hpp"
#include "pm_generator.hpp"
#include "sim_config.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using oam_pm::OamPmService;
using oam_pm::TimePoint;
using sbi_core::http2::Request;

const std::string kCell1 = "SubNetwork=5gc-r19-lab,ManagedElement=gnb-1,GNBDUFunction=1,NRCellDU=1";
const std::string kN3 = "SubNetwork=5gc-r19-lab,ManagedElement=upf-1,UPFFunction=1,EP_N3=1";

json lab_config() {
    std::ifstream in(OAM_PM_CONFIG);
    return json::parse(in);
}

oam_pm::SimConfig sim_config(json cfg = lab_config()) {
    auto parsed = oam_pm::parse_sim_config(cfg);
    EXPECT_TRUE(parsed.has_value()) << (parsed.has_value() ? "" : parsed.error());
    return *parsed;
}

TimePoint at(const char* rfc3339) {
    return *sbi_core::parse_rfc3339(rfc3339);
}

Request post(const std::string& path, const json& body) {
    Request r;
    r.method = "POST";
    r.path = path;
    r.body = body.dump();
    return r;
}

json job_body(std::vector<std::string> measurements, const std::string& ioc = "NRCellDU") {
    return json{{"iOCName", ioc},
                {"measurementCategoryList", std::move(measurements)},
                {"reportingMethod", "file"},
                {"granularityPeriod", 900}};
}

class FakeClockService : public ::testing::Test {
protected:
    TimePoint now = at("2026-12-03T10:07:00Z");
    OamPmService service{sim_config(), [this] { return now; }};

    std::string create_job(const json& body) {
        const auto resp = service.create_job(post(service.job_base() + "/measJobs", body));
        EXPECT_EQ(resp.status, 201) << resp.body;
        const auto loc = resp.headers.find("location")->second;
        return loc.substr(loc.rfind('/') + 1);
    }
    void subscribe(const std::string& sink = "https://127.0.0.1:1/nwdaf-oam/notify") {
        const auto resp = service.create_subscription(
            post(service.file_base() + "/subscriptions", json{{"consumerReference", sink}}));
        ASSERT_EQ(resp.status, 201) << resp.body;
    }
};

TEST(OamPmCatalogue, NamesUnitsAndObjectClassesAreTs28552s) {
    const auto* thp = oam_pm::find_measurement("DRB.UEThpDl");
    ASSERT_NE(thp, nullptr);
    EXPECT_EQ(thp->unit, "kbit/s");
    EXPECT_TRUE(oam_pm::measured_by(*thp, "NRCellDU"));
    EXPECT_FALSE(oam_pm::measured_by(*thp, "EP_N3"));
    const auto* gtp = oam_pm::find_measurement("GTP.DelayDlPsaUpfNgranMean");
    ASSERT_NE(gtp, nullptr);
    EXPECT_EQ(gtp->unit, "us");
    EXPECT_FALSE(gtp->has_total); // only the .5QI / .SNSSAI forms exist
    EXPECT_TRUE(oam_pm::measured_by(*gtp, "EP_N9"));
    EXPECT_EQ(oam_pm::find_measurement("DRB.Invented"), nullptr);
}

TEST(OamPmConfig, TheLabConfigParsesAndBadOnesAreRejected) {
    EXPECT_EQ(sim_config().objects.size(), 3U);
    auto cfg = lab_config();
    cfg["measurements"]["DRB.Invented"] = {{"baseline", 1.0}};
    EXPECT_FALSE(oam_pm::parse_sim_config(cfg).has_value());
    cfg = lab_config();
    cfg["daily_profile"] = json::array({1.0});
    EXPECT_FALSE(oam_pm::parse_sim_config(cfg).has_value());
    cfg = lab_config();
    cfg["measured_objects"][0]["ioc"] = "AMFFunction";
    EXPECT_FALSE(oam_pm::parse_sim_config(cfg).has_value());
}

TEST_F(FakeClockService, AJobOfSupportedMeasurementsIsCreated) {
    const auto id = create_job(job_body({"DRB.UEThpDl", "DRB.AirIfDelayDl"}));
    Request get;
    get.path_params["jobId"] = id;
    const auto body = json::parse(service.get_job(get).body);
    ASSERT_EQ(body["jobInfoList"].size(), 1U);
    EXPECT_EQ(body["jobInfoList"][0]["granularityPeriod"], 900);
    EXPECT_EQ(body["jobInfoList"][0]["reportingPeriod"], 900);
}

TEST_F(FakeClockService, UnsupportedMeasurementsComeBackInThe202UnsupportedList) {
    const auto resp = service.create_job(
        post(service.job_base() + "/measJobs",
             job_body({"DRB.UEThpDl", "DRB.Invented", "GTP.DelayDlPsaUpfUeMean"})));
    ASSERT_EQ(resp.status, 202);
    const auto body = json::parse(resp.body);
    ASSERT_EQ(body["unsupportedList"].size(), 2U);
    EXPECT_EQ(body["unsupportedList"][0]["measurementTypeName"], "DRB.Invented");
    EXPECT_EQ(body["unsupportedList"][1]["measurementTypeName"], "GTP.DelayDlPsaUpfUeMean");
}

TEST_F(FakeClockService, JobsTheSimulatorCannotServeAreRejected) {
    const auto path = service.job_base() + "/measJobs";
    EXPECT_EQ(service.create_job(post(path, job_body({"DRB.Invented"}))).status, 400);
    auto streaming = job_body({"DRB.UEThpDl"});
    streaming["reportingMethod"] = "streaming";
    EXPECT_EQ(service.create_job(post(path, streaming)).status, 400);
    auto fast = job_body({"DRB.UEThpDl"});
    fast["granularityPeriod"] = 1;
    EXPECT_EQ(service.create_job(post(path, fast)).status, 400);
    auto odd = job_body({"DRB.UEThpDl"});
    odd["reportingPeriod"] = 1000;
    EXPECT_EQ(service.create_job(post(path, odd)).status, 400);
    EXPECT_EQ(service.create_job(post(path, json{{"iOCName", 5}})).status, 400);
}

TEST_F(FakeClockService, AClosedPeriodProducesAFileAndANotifyFileReady) {
    subscribe();
    const auto id = create_job(job_body({"DRB.UEThpDl"}));
    EXPECT_TRUE(service.tick(at("2026-12-03T10:14:59Z")).empty()); // period not closed yet

    const auto out = service.tick(at("2026-12-03T10:15:00Z"));
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].url, "https://127.0.0.1:1/nwdaf-oam/notify");
    const auto n = json::parse(out[0].body);
    // YAML shape: the generated NotifyFileReady (all its required header fields) reads it back.
    EXPECT_NO_THROW((void)n.get<sa5_gen::NotifyFileReady>());
    EXPECT_EQ(n["notificationType"], "notifyFileReady");
    EXPECT_EQ(n["systemDN"], "SubNetwork=5gc-r19-lab");
    EXPECT_NE(n["additionalText"].get<std::string>().find("SIMULATED"), std::string::npos);
    const auto& info = n["fileInfoList"][0];
    EXPECT_EQ(info["fileDataType"], "Performance");
    EXPECT_EQ(info["fileFormat"], std::string(oam_pm::kFileFormat));
    EXPECT_EQ(info["jobId"], id);

    Request dl;
    const auto loc = info["fileLocation"].get<std::string>();
    dl.path_params["fileName"] = loc.substr(loc.rfind('/') + 1);
    const auto file_resp = service.download_file(dl);
    ASSERT_EQ(file_resp.status, 200);
    EXPECT_EQ(static_cast<std::size_t>(info["fileSize"].get<std::int64_t>()),
              file_resp.body.size());
    const auto file = json::parse(file_resp.body);
    EXPECT_TRUE(file["simulated"].get<bool>());
    EXPECT_EQ(*sbi_core::parse_rfc3339(file["beginTime"].get<std::string>()),
              at("2026-12-03T10:00:00Z"));
    const auto& objects = file["granularityPeriods"][0]["measObjects"];
    ASSERT_EQ(objects.size(), 2U); // both simulated cells
    const auto& m = objects[0]["measurements"][0];
    EXPECT_EQ(m["name"], "DRB.UEThpDl");
    EXPECT_GT(m["value"].get<double>(), 0.0);
    EXPECT_EQ(m["perFiveQi"].size(), 2U);
    EXPECT_EQ(m["perSnssai"][1]["snssai"], (json{{"sst", 2}, {"sd", "000001"}}));

    EXPECT_TRUE(service.tick(at("2026-12-03T10:15:01Z")).empty()); // never twice
}

TEST_F(FakeClockService, ListFilesNeedsFileDataTypeAndFiltersOnIt) {
    create_job(job_body({"DRB.UEThpDl"}));
    service.tick(at("2026-12-03T10:15:00Z"));
    Request list;
    EXPECT_EQ(service.list_files(list).status, 400);
    list.query_params.emplace("fileDataType", "Performance");
    EXPECT_EQ(json::parse(service.list_files(list).body).size(), 1U);
    list.query_params.clear();
    list.query_params.emplace("fileDataType", "Trace");
    EXPECT_TRUE(json::parse(service.list_files(list).body).empty());
}

TEST_F(FakeClockService, ReportingPeriodsCarryEveryGranularityPeriod) {
    auto body = job_body({"GTP.DelayUlPsaUpfNgranMean"}, "EP_N3");
    body["granularityPeriod"] = 300;
    body["reportingPeriod"] = 900;
    body["iOCInstanceList"] = json::array({kN3});
    subscribe();
    create_job(body);
    const auto out = service.tick(at("2026-12-03T10:15:00Z"));
    ASSERT_EQ(out.size(), 1U);
    const auto info = json::parse(out[0].body)["fileInfoList"][0];
    Request dl;
    const auto loc = info["fileLocation"].get<std::string>();
    dl.path_params["fileName"] = loc.substr(loc.rfind('/') + 1);
    const auto file = json::parse(service.download_file(dl).body);
    ASSERT_EQ(file["granularityPeriods"].size(), 3U);
    const auto& m = file["granularityPeriods"][0]["measObjects"][0]["measurements"][0];
    EXPECT_FALSE(m.contains("value"));
    EXPECT_EQ(m["perFiveQi"].size(), 2U);
}

TEST(OamPmGenerator, ValuesAreDeterministicAndFollowTheScenario) {
    const auto cfg = sim_config();
    const auto& cell1 = cfg.objects.at(0);
    const auto quiet = at("2026-12-03T18:45:00Z");
    const auto congested = at("2026-12-03T19:00:00Z"); // scenario cell-1-evening-congestion
    const auto a = oam_pm::sample(cfg, cell1, "DRB.UEThpDl", "", 1.0, quiet);
    EXPECT_EQ(a, oam_pm::sample(cfg, cell1, "DRB.UEThpDl", "", 1.0, quiet));
    // Baseline 85000 x profile(18h)=1.1, +/-10% noise; congestion multiplies by 0.3.
    EXPECT_NEAR(a, 85000.0 * 1.1, 85000.0 * 1.1 * 0.1 + 0.1);
    const auto b = oam_pm::sample(cfg, cell1, "DRB.UEThpDl", "", 1.0, congested);
    EXPECT_NEAR(b, 85000.0 * 1.15 * 0.3, 85000.0 * 1.15 * 0.3 * 0.1 + 0.1);
    // Cell 2 is outside the scenario's dn_contains.
    const auto& cell2 = cfg.objects.at(1);
    EXPECT_NEAR(oam_pm::sample(cfg, cell2, "DRB.UEThpDl", "", 1.0, congested),
                85000.0 * 0.6 * 1.15,
                85000.0 * 0.6 * 1.15 * 0.1 + 0.1);
    auto other_seed = cfg;
    other_seed.seed = cfg.seed + 1;
    EXPECT_NE(a, oam_pm::sample(other_seed, cell1, "DRB.UEThpDl", "", 1.0, quiet));
}

TEST(OamPmPreparationError, AnErrorScenarioSendsNotifyFilePreparationError) {
    auto cfg = lab_config();
    cfg["scenarios"].push_back({{"name", "broken-file"},
                                {"start", "10:00"},
                                {"end", "10:15"},
                                {"preparation_error", true}});
    auto now = at("2026-12-03T10:07:00Z");
    OamPmService service(sim_config(cfg), [&now] { return now; });
    ASSERT_EQ(service
                  .create_subscription(post(service.file_base() + "/subscriptions",
                                            json{{"consumerReference", "https://sink/n"}}))
                  .status,
              201);
    ASSERT_EQ(service.create_job(post(service.job_base() + "/measJobs", job_body({"DRB.UEThpDl"})))
                  .status,
              201);
    const auto out = service.tick(at("2026-12-03T10:15:00Z"));
    ASSERT_EQ(out.size(), 1U);
    const auto n = json::parse(out[0].body);
    EXPECT_NO_THROW((void)n.get<sa5_gen::NotifyFilePreparationError>());
    EXPECT_EQ(n["notificationType"], "notifyFilePreparationError");
    EXPECT_NE(n["reason"].get<std::string>().find("broken-file"), std::string::npos);
    Request list;
    list.query_params.emplace("fileDataType", "Performance");
    EXPECT_TRUE(json::parse(service.list_files(list).body).empty());
}

TEST_F(FakeClockService, DeletedAndExpiredSubscriptionsAreNotNotified) {
    const auto resp = service.create_subscription(
        post(service.file_base() + "/subscriptions",
             json{{"consumerReference", "https://sink/a"}, {"timeTick", 5}})); // expires 10:12
    ASSERT_EQ(resp.status, 201);
    EXPECT_EQ(resp.headers.count("location"), 1U);
    create_job(job_body({"DRB.UEThpDl"}));
    EXPECT_TRUE(service.tick(at("2026-12-03T10:15:00Z")).empty());

    subscribe("https://sink/b");
    const auto loc = service
                         .create_subscription(post(service.file_base() + "/subscriptions",
                                                   json{{"consumerReference", "https://sink/c"}}))
                         .headers.find("location")
                         ->second;
    Request del;
    del.path_params["subscriptionId"] = loc.substr(loc.rfind('/') + 1);
    EXPECT_EQ(service.delete_subscription(del).status, 204);
    EXPECT_EQ(service.delete_subscription(del).status, 404);
    const auto out = service.tick(at("2026-12-03T10:30:00Z"));
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].url, "https://sink/b");
}

TEST(OamPmLimits, JobAndSubscriptionStoresAreBounded) {
    auto cfg = lab_config();
    cfg["max_jobs"] = 1;
    cfg["max_subscriptions"] = 1;
    OamPmService service(sim_config(cfg));
    const auto job = post(service.job_base() + "/measJobs", job_body({"DRB.UEThpDl"}));
    EXPECT_EQ(service.create_job(job).status, 201);
    EXPECT_EQ(service.create_job(job).status, 429);
    const auto sub =
        post(service.file_base() + "/subscriptions", json{{"consumerReference", "https://s/n"}});
    EXPECT_EQ(service.create_subscription(sub).status, 201);
    EXPECT_EQ(service.create_subscription(sub).status, 429);
}

TEST_F(FakeClockService, AStoppedJobProducesNothingAfterStopTime) {
    auto body = job_body({"DRB.UEThpDl"});
    body["stopTime"] = "2026-12-03T10:15:00Z";
    subscribe();
    create_job(body);
    EXPECT_EQ(service.tick(at("2026-12-03T10:45:00Z")).size(), 1U); // only 10:00-10:15
}

// --- HTTP/2: the routes on a real server, notifications to a real receiver ---------------------

sbi_core::http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt"};
}

// Stands in for the NWDAF's notification endpoint (TS 23.288 6.2.3.2 step 4).
class Receiver {
public:
    Receiver() : server_(ioc_, "127.0.0.1", 0, test_tls()) {
        server_.add_route(
            "POST",
            "/nwdaf-oam/notify",
            [this](const Request& req) {
                {
                    const std::lock_guard lock(mutex_);
                    bodies_.push_back(json::parse(req.body));
                }
                cv_.notify_all();
                sbi_core::http2::Response r;
                r.status = 204;
                return r;
            },
            sbi_core::http2::RouteAuth::None);
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Receiver() {
        ioc_.stop();
        thread_.join();
    }
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;

    std::string url() const {
        return "https://127.0.0.1:" + std::to_string(server_.local_port()) + "/nwdaf-oam/notify";
    }
    std::optional<json> wait(std::chrono::seconds timeout) {
        std::unique_lock lock(mutex_);
        if (!cv_.wait_for(lock, timeout, [this] { return !bodies_.empty(); })) {
            return std::nullopt;
        }
        return std::optional<json>(std::in_place, bodies_.front());
    }

private:
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    sbi_core::http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<json> bodies_;
};

sbi_core::http2::ClientResponse send(sbi_core::http2::Client& client,
                                     const std::string& method,
                                     const std::string& url,
                                     const std::string& body = "") {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.body = body;
    if (!body.empty()) {
        req.headers.emplace("content-type", "application/json");
    }
    auto resp = client.send(req);
    EXPECT_TRUE(resp.has_value()) << (resp.has_value() ? "" : resp.error());
    return resp.value_or(sbi_core::http2::ClientResponse{});
}

TEST(OamPmHttp, Ts23288OamCollectionOverHttp2) {
    Receiver nwdaf;
    auto now = at("2026-12-03T10:07:00Z");
    boost::asio::io_context ioc;
    auto guard = boost::asio::make_work_guard(ioc);
    sbi_core::http2::Server server(ioc, "127.0.0.1", 0, test_tls());
    auto cfg = sim_config();
    OamPmService service(cfg, [&now] { return now; });
    service.register_routes(server);
    server.start();
    std::thread io([&ioc] { ioc.run(); });
    const auto base = "https://127.0.0.1:" + std::to_string(server.local_port());
    sbi_core::http2::Client client(test_tls());

    // Steps 1-2: subscribe to file data reporting, create the measurement job.
    auto resp = send(client,
                     "POST",
                     base + service.file_base() + "/subscriptions",
                     json{{"consumerReference", nwdaf.url()}}.dump());
    EXPECT_EQ(resp.status, 201);
    resp = send(client,
                "POST",
                base + service.job_base() + "/measJobs",
                job_body({"DRB.UEThpDl", "DRB.AirIfDelayUl"}).dump());
    EXPECT_EQ(resp.status, 201);
    const auto jobs = json::parse(send(client, "GET", base + service.job_base() + "/measJobs").body)
                          .get<sa5_gen::measJobsRetrieval_ResponseType>();
    ASSERT_TRUE(jobs.jobInfoList.has_value());
    EXPECT_EQ(jobs.jobInfoList->size(), 1U);

    // Step 4: the period closes, notifyFileReady reaches the consumer.
    for (const auto& n : service.tick(at("2026-12-03T10:15:00Z"))) {
        EXPECT_EQ(send(client, "POST", n.url, n.body).status, 204);
    }
    const auto notification = nwdaf.wait(std::chrono::seconds(5));
    ASSERT_TRUE(notification.has_value());
    EXPECT_EQ((*notification)["notificationType"], "notifyFileReady");

    // The file transfer (TS 28.532 11.6.2, HTTPS): fileLocation names this server's own address
    // in the lab config, so fetch the same path from the test server.
    const auto loc = (*notification)["fileInfoList"][0]["fileLocation"].get<std::string>();
    const auto path = loc.substr(loc.find(OamPmService::kDownloadPath));
    const auto file = send(client, "GET", base + path);
    ASSERT_EQ(file.status, 200);
    EXPECT_EQ(json::parse(file.body)["granularityPeriods"][0]["measObjects"][0]["measObjDn"],
              kCell1);

    ioc.stop();
    io.join();
}

// The real binary: config/oam-pm.json on this test's own ports, one-second periods.
TEST(OamPmBinary, TheBinaryServesAJobAndNotifies) {
    Receiver nwdaf;
    auto cfg = lab_config();
    cfg["port"] = 28771;
    cfg["metrics_bind_address"] = "127.0.0.1:28772";
    cfg["advertised_base_url"] = "https://127.0.0.1:28771";
    cfg["min_granularity_seconds"] = 1;
    cfg["tick_interval_ms"] = 100;
    const auto path = (std::filesystem::temp_directory_path() / "oam_pm_binary_test.json").string();
    std::ofstream(path) << cfg.dump();
    ::setenv("OAM-PM_CONFIG_FILE", path.c_str(), 1);
    nf_test::SpawnedProcess sim(OAM_PM_PATH);
    ::unsetenv("OAM-PM_CONFIG_FILE");

    sbi_core::http2::Client client(test_tls());
    const std::string base = "https://127.0.0.1:28771/3GPPManagement";
    bool up = false;
    for (int i = 0; i < 100 && !up; ++i) {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = base + "/PerfMeasJobCtrlMnS/XXX/measJobs";
        up = client.send(probe).has_value();
        if (!up) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    ASSERT_TRUE(up) << "oam-pm did not start";
    EXPECT_EQ(send(client,
                   "POST",
                   base + "/fileDataReportingMnS/XXX/subscriptions",
                   json{{"consumerReference", nwdaf.url()}}.dump())
                  .status,
              201);
    auto body = job_body({"DRB.UEThpDl"});
    body["granularityPeriod"] = 1;
    EXPECT_EQ(send(client, "POST", base + "/PerfMeasJobCtrlMnS/XXX/measJobs", body.dump()).status,
              201);
    const auto notification = nwdaf.wait(std::chrono::seconds(10));
    ASSERT_TRUE(notification.has_value());
    EXPECT_EQ((*notification)["notificationType"], "notifyFileReady");
    const auto loc = (*notification)["fileInfoList"][0]["fileLocation"].get<std::string>();
    EXPECT_EQ(send(client, "GET", loc).status, 200);
}

} // namespace
