// ADR-0937: an AF gets the NWDAF's analytics from the NEF (N33). Real nrf, nef and nwdaf; the
// test is the AF, the UDM that knows the phone number, and the MFAF that delivers the AMF's
// location reports. The NWDAF keeps those in Valkey; without one the test is skipped, not passed.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
namespace http2 = sbi_core::http2;
using namespace std::chrono_literals;

namespace {

std::string config_file(const char* nf, const json& changes) {
    std::ifstream in(std::string(CONFIG_DIR "/") + nf + ".json");
    auto config = json::parse(in);
    config.update(changes);
    const auto file = std::filesystem::temp_directory_path() /
                      ("nef-analytics-" + std::string(nf) + "-" + std::to_string(::getpid()));
    std::ofstream(file) << config.dump();
    return file.string();
}

nf_test::SpawnedProcess spawn(const char* path, const char* variable, const std::string& file) {
    ::setenv(variable, file.c_str(), 1);
    nf_test::SpawnedProcess process(path);
    ::unsetenv(variable);
    return process;
}

} // namespace

TEST(NefAnalyticsE2e, AnAfLearnsWhereItsPhoneWasAndIsToldAgain) {
    const char* set = std::getenv("NWDAF_REDIS_URL");
    try {
        sw::redis::Redis(set != nullptr ? set : "tcp://127.0.0.1:6379").ping();
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey: " << e.what();
    }
    const http2::TlsConfig tls{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                               .key_path = CERTS_DIR "/hello-nf/key.pem",
                               .ca_path = CERTS_DIR "/ca/ca.crt",
                               .verify = {}};
    const auto unique =
        std::to_string(std::chrono::system_clock::now().time_since_epoch() / 1us % 1'000'000'000);
    const auto supi = "imsi-999701" + std::string(9 - unique.size(), '0') + unique;
    const std::string gpsi = "msisdn-999701000001";

    std::mutex mutex;
    json told = json::array();
    boost::asio::io_context ioc;
    http2::Server peers(ioc, "127.0.0.1", 0, tls); // the UDM and the AF
    peers.add_route(
        "GET", "/nudm-sdm/v2/{ueId}/id-translation-result", [&](const http2::Request& req) {
            const auto& ue = req.path_params.at("ueId");
            return ue == gpsi ? http2::Response::json(200, json{{"supi", supi}}.dump())
                   : ue == supi
                       ? http2::Response::json(200, json{{"supi", supi}, {"gpsi", gpsi}}.dump())
                       : http2::problem_response(
                             404, "Not Found", "no such user", "USER_NOT_FOUND");
        });
    peers.add_route("POST", "/af/analytics", [&](const http2::Request& req) {
        const std::lock_guard lock(mutex);
        told.push_back(json::parse(req.body));
        http2::Response resp;
        resp.status = 204;
        return resp;
    });
    peers.start();
    struct Runner {
        boost::asio::io_context& ioc;
        std::thread thread{[this] { ioc.run(); }};
        ~Runner() {
            ioc.stop();
            thread.join();
        }
    } runner{ioc};
    const auto peer = "https://127.0.0.1:" + std::to_string(peers.local_port());

    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    const auto nwdaf = spawn(NWDAF_PATH,
                             "NWDAF_CONFIG_FILE",
                             config_file("nwdaf", {{"notification_interval_seconds", 1}}));
    const auto nef =
        spawn(NEF_PATH, "NEF_CONFIG_FILE", config_file("nef", {{"udm_base_url", peer}}));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7798));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7790));

    http2::Client client(tls);
    nf_test::attach_test_tokens(client);
    const auto send = [&](const char* method, const std::string& url, const json& body) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        auto resp = client.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    };
    const json plmn{{"mcc", "999"}, {"mnc", "70"}};
    const auto report = [&](const char* cell, std::chrono::seconds ago) {
        const json place{{"tai", {{"plmnId", plmn}, {"tac", "000001"}}},
                         {"ncgi", {{"plmnId", plmn}, {"nrCellId", cell}}}};
        const auto at = sbi_core::format_rfc3339(std::chrono::system_clock::now() - ago);
        return json{{"notifyCorrelationId", "amf"},
                    {"reportList",
                     json::array({{{"type", "LOCATION_REPORT"},
                                   {"state", {{"active", true}}},
                                   {"timeStamp", at},
                                   {"supi", supi},
                                   {"location", {{"nrLocation", place}}}}})}};
    };
    const json delivery{
        {"dataAnaNotif",
         {{"dataNotif",
           {{"amfEventNotifs",
             json::array({report("000000010", 20s), report("000000020", 10s)})}}}}}};
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            return send("POST",
                        "https://127.0.0.1:7798/nwdaf-inbound/v1/notifications/amf",
                        delivery)
                       .status == 204;
        },
        30s));

    const std::string api = "https://127.0.0.1:7790/3gpp-analyticsexposure/v1/af-1";
    const json asked{{"analyEvent", "UE_MOBILITY"}, {"suppFeat", "1"}, {"tgtUe", {{"gpsi", gpsi}}}};
    http2::ClientResponse got;
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            got = send("POST", api + "/fetch", asked);
            return got.status == 200;
        },
        30s))
        << got.status << " " << got.body;
    ASSERT_EQ(got.status, 200);
    const auto data = json::parse(got.body);
    ASSERT_GE(data.at("ueMobilityInfos").size(), 2U) << got.body;
    EXPECT_EQ(data.at("suppFeat"), "1");
    EXPECT_EQ(got.body.find("imsi-"), std::string::npos) << got.body;
    EXPECT_EQ(got.body.find("nrCellId"), std::string::npos) << "hidden as shipped: " << got.body;

    auto unknown = asked;
    unknown["tgtUe"] = {{"gpsi", "msisdn-0"}};
    EXPECT_EQ(send("POST", api + "/fetch", unknown).status, 404);
    // An analytic that this NWDAF does not have.
    EXPECT_EQ(send("POST", api + "/fetch", {{"analyEvent", "WLAN_PERFORMANCE"}, {"suppFeat", "0"}})
                  .status,
              500);

    const json wanted{{"analyEventsSubs",
                       json::array({{{"analyEvent", "UE_MOBILITY"}, {"tgtUe", {{"gpsi", gpsi}}}}})},
                      {"notifUri", peer + "/af/analytics"},
                      {"notifId", "n-1"}};
    const auto made = send("POST", api + "/subscriptions", wanted);
    ASSERT_EQ(made.status, 201) << made.body;
    const auto location = made.headers.find("location")->second;
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex);
            return std::ranges::any_of(told, [](const json& one) {
                return one.at("notifId") == "n-1" &&
                       one.at("analyEventNotifs").at(0).contains("ueMobilityInfos");
            });
        },
        30s));
    EXPECT_EQ(send("DELETE", location, nullptr).status, 204);
    EXPECT_EQ(send("GET", location, nullptr).status, 404);
    std::this_thread::sleep_for(1500ms); // one that was under way
    std::size_t before = 0;
    {
        const std::lock_guard lock(mutex);
        before = told.size();
    }
    std::this_thread::sleep_for(3s);
    const std::lock_guard lock(mutex);
    EXPECT_EQ(told.size(), before) << "the subscription is gone at the NWDAF too";
}
