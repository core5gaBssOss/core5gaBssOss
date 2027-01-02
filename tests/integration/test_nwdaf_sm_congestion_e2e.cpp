// ADR-0939, ADR-0940: the SMF refuses a session of a congested DNN and says how long to wait, and
// tells the NWDAF, which then says who had to wait much. Real nrf, smf and nwdaf; the test plays
// the AMF. The NWDAF keeps the events in Valkey; without one the test is skipped, not passed.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <sw/redis++/redis++.h>

#include "no_charging.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
namespace http2 = sbi_core::http2;
using namespace std::chrono_literals;

namespace {

nf_test::SpawnedProcess
spawn(const char* path, const char* nf, const char* variable, const json& changes) {
    std::ifstream in(std::string(CONFIG_DIR "/") + nf + ".json");
    auto config = json::parse(in);
    config.update(changes);
    const auto file = std::filesystem::temp_directory_path() /
                      ("sm-congestion-" + std::string(nf) + "-" + std::to_string(::getpid()));
    std::ofstream(file) << config.dump();
    ::setenv(variable, file.c_str(), 1);
    nf_test::SpawnedProcess process(path);
    ::unsetenv(variable);
    return process;
}

} // namespace

TEST(NwdafSmCongestionE2e, WhoHadToWaitForACongestedDnnIsKnown) {
    const char* set = std::getenv("NWDAF_REDIS_URL");
    try {
        // Left by an earlier NWDAF whose SMF is gone.
        sw::redis::Redis(set != nullptr ? set : "tcp://127.0.0.1:6379").del("nwdaf:coll:smf_smcc");
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey: " << e.what();
    }
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    const json limit{{"dnn", "ims"},
                     {"sessions_per_minute", 0},
                     {"back_off_seconds", {{"from", 90}, {"to", 90}}}};
    const auto smf =
        spawn(SMF_PATH, "smf", "SMF_CONFIG_FILE", {{"congestion_control", json::array({limit})}});
    ASSERT_TRUE(nf_test::wait_tcp_listening(7779));
    const auto nwdaf = spawn(NWDAF_PATH, "nwdaf", "NWDAF_CONFIG_FILE", json::object());
    ASSERT_TRUE(nf_test::wait_tcp_listening(7798));

    http2::Client client({.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                          .key_path = CERTS_DIR "/hello-nf/key.pem",
                          .ca_path = CERTS_DIR "/ca/ca.crt",
                          .verify = {}});
    nf_test::attach_test_tokens(client);
    const auto unique =
        std::to_string(std::chrono::system_clock::now().time_since_epoch() / 1us % 1'000'000'000);
    const auto supi = "imsi-999702" + std::string(9 - unique.size(), '0') + unique;

    const auto ask_for_session = [&] {
        sbi_core::multipart::Part data;
        data.content_type = "application/json";
        data.body = json{{"servingNfId", "00000000-0000-4000-8000-0000000000aa"},
                         {"servingNetwork", {{"mcc", "999"}, {"mnc", "70"}}},
                         {"anType", "3GPP_ACCESS"},
                         {"ratType", "NR"},
                         {"smContextStatusUri", "https://example.com/sm-status"},
                         {"supi", supi},
                         {"pduSessionId", 5},
                         {"dnn", "ims"},
                         {"sNssai", {{"sst", 1}}},
                         {"n1SmMsg", {{"contentId", "n1SmMsg"}}}}
                        .dump();
        sbi_core::multipart::Part n1;
        n1.content_type = "application/vnd.3gpp.5gnas";
        n1.content_id = "n1SmMsg";
        n1.body = "\x2E\x05\x01\xC1";
        const auto encoded = sbi_core::multipart::encode({data, n1});
        http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";
        req.headers.emplace("content-type", encoded.content_type_header);
        req.body = encoded.body;
        const auto resp = client.send(req);
        return resp ? resp->status : 0;
    };
    const auto experience = [&](const json& target) {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7798/nnwdaf-analyticsinfo/v1/analytics?event-id=SM_CONGESTION"
                  "&event-filter=" +
                  sbi_core::uri::encode_query_value(json{{"dnns", json::array({"ims"})}}.dump()) +
                  "&tgt-ue=" + sbi_core::uri::encode_query_value(target.dump());
        const auto resp = client.send(req);
        return resp ? *resp : http2::ClientResponse{};
    };
    // The NWDAF subscribes at the SMF on its own; requests before that are not told.
    json infos;
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            EXPECT_EQ(ask_for_session(), 503);
            const auto got = experience({{"supis", json::array({supi})}});
            infos = json::parse(got.body, nullptr, false);
            return got.status == 200 && infos.contains("smccExps");
        },
        40s))
        << infos;
    ASSERT_TRUE(infos.contains("smccExps")) << infos;
    const auto& one = infos.at("smccExps").at(0);
    EXPECT_EQ(one.at("dnn"), "ims");
    EXPECT_EQ(one.at("snssai"), json({{"sst", 1}}));
    // 90 seconds or some more of them: from 60 on is medium, from 600 on high.
    EXPECT_TRUE(one.at("smcceUeList").contains("mediumLevel") ||
                one.at("smcceUeList").contains("highLevel"))
        << one;
    EXPECT_EQ(experience({{"anyUe", true}}).status, 400);
}

// ADR-0943: NSI_LOAD_LEVEL from the NSACF's counts, which the test brings as the MFAF does.
TEST(NwdafNsiLoadE2e, TheLoadOfASliceInstanceIsTold) {
    const char* set = std::getenv("NWDAF_REDIS_URL");
    try {
        sw::redis::Redis(set != nullptr ? set : "tcp://127.0.0.1:6379").ping();
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey: " << e.what();
    }
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    std::ostringstream sd; // a slice of this run: earlier reports stay in Valkey
    sd << std::hex << std::setw(6) << std::setfill('0')
       << (std::chrono::system_clock::now().time_since_epoch() / 1ms) % 0xffffff;
    const json slice{{"sst", 7}, {"sd", sd.str()}};
    std::ifstream in(CONFIG_DIR "/nwdaf.json");
    auto collection = json::parse(in).at("data_collection");
    auto quota = slice;
    quota["max_ues"] = 100;
    quota["nsi_id"] = "nsi-7";
    collection["slice_quotas"] = json::array({quota});
    const auto nwdaf =
        spawn(NWDAF_PATH, "nwdaf", "NWDAF_CONFIG_FILE", {{"data_collection", collection}});
    ASSERT_TRUE(nf_test::wait_tcp_listening(7798));

    http2::Client client({.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                          .key_path = CERTS_DIR "/hello-nf/key.pem",
                          .ca_path = CERTS_DIR "/ca/ca.crt",
                          .verify = {}});
    nf_test::attach_test_tokens(client);
    json reports = json::array();
    for (const int count : {10, 30}) {
        reports.push_back(
            {{"report",
              {{"eventFilter", slice},
               {"sliceStautsInfo", {{"reachedNumUes", {{"numericValNumUes", count}}}}}}}});
    }
    http2::ClientRequest told;
    told.method = "POST";
    told.url = "https://127.0.0.1:7798/nwdaf-inbound/v1/notifications/nsacf_ues";
    told.headers.emplace("content-type", "application/json");
    told.body = json{{"dataAnaNotif", {{"dataNotif", {{"nsacfEventNotifs", reports}}}}}}.dump();
    const auto taken = client.send(told);
    ASSERT_TRUE(taken.has_value());
    ASSERT_EQ(taken->status, 204) << taken->body;

    const auto ask = [&](const json& filter) {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7798/nnwdaf-analyticsinfo/v1/analytics?event-id=NSI_LOAD_LEVEL"
                  "&event-filter=" +
                  sbi_core::uri::encode_query_value(filter.dump());
        const auto resp = client.send(req);
        return resp ? *resp : http2::ClientResponse{};
    };
    const auto got = ask({{"nsiIdInfos", json::array({{{"snssai", slice}}})}});
    ASSERT_EQ(got.status, 200) << got.body;
    const auto info = json::parse(got.body).at("nsiLoadLevelInfos").at(0);
    EXPECT_EQ(info.at("loadLevelInformation"), 20) << info;
    EXPECT_EQ(info.at("nsiId"), "nsi-7") << info;
    EXPECT_EQ(info.at("numOfUes").at("number"), 20.0) << info;
    EXPECT_EQ(ask({{"dnns", json::array({"ims"})}}).status, 400);
}

// ADR-0946: SIGNALLING_STORM from the AMF's counts, which the test brings as the MFAF does.
TEST(NwdafSignallingStormE2e, TheUesThatCauseAStormAreNamed) {
    const char* set = std::getenv("NWDAF_REDIS_URL");
    try {
        sw::redis::Redis(set != nullptr ? set : "tcp://127.0.0.1:6379").ping();
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey: " << e.what();
    }
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    const auto nwdaf = spawn(NWDAF_PATH, "nwdaf", "NWDAF_CONFIG_FILE", json::object());
    ASSERT_TRUE(nf_test::wait_tcp_listening(7798));

    http2::Client client({.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                          .key_path = CERTS_DIR "/hello-nf/key.pem",
                          .ca_path = CERTS_DIR "/ca/ca.crt",
                          .verify = {}});
    nf_test::attach_test_tokens(client);
    const auto now = std::chrono::system_clock::now();
    const auto run = (now.time_since_epoch() / 1ms) % 1000000000; // earlier reports stay
    const auto amf =
        "00000000-0000-4000-8000-000" + std::to_string(1000000000 + run % 100000000).substr(1);
    json ue{{"supi", "imsi-999700000000001"}};
    ue["ueSignallingInfoList"] =
        json::array({json{{"ueSignallingType", "SERVICE_REQUEST"}, {"numOfReq", 42}}});
    json report{{"type", "SIGNALLING_MEASUREMENT_UE_RELATED_REPORT"},
                {"state", {{"active", true}}},
                {"timeStamp", sbi_core::format_rfc3339(now - 1s)},
                {"signallingMeasurementUeRelatedInfo", {{"ueRelatedInfoList", json::array({ue})}}}};
    const json notification{{"amfId", amf}, {"reportList", json::array({report})}};
    http2::ClientRequest told;
    told.method = "POST";
    told.url = "https://127.0.0.1:7798/nwdaf-inbound/v1/notifications/amf_signalling";
    told.headers.emplace("content-type", "application/json");
    told.body =
        json{{"dataAnaNotif", {{"dataNotif", {{"amfEventNotifs", json::array({notification})}}}}}}
            .dump();
    const auto taken = client.send(told);
    ASSERT_TRUE(taken.has_value());
    ASSERT_EQ(taken->status, 204) << taken->body;

    const auto ask = [&](const json& requirement) {
        const json filter{{"sigStormReqs", json::array({requirement})}};
        http2::ClientRequest req;
        req.method = "GET";
        req.url =
            "https://127.0.0.1:7798/nnwdaf-analyticsinfo/v1/analytics?event-id=SIGNALLING_STORM"
            "&event-filter=" +
            sbi_core::uri::encode_query_value(filter.dump());
        const auto resp = client.send(req);
        return resp ? *resp : http2::ClientResponse{};
    };
    json requirement{{"tgtNfInstanceIds", json::array({amf})}, {"thrPeriod", 60}, {"ueReqThr", 41}};
    const auto got = ask(requirement);
    ASSERT_EQ(got.status, 200) << got.body;
    const auto info = json::parse(got.body).at("signalStormInfos").at(0);
    EXPECT_EQ(info.at("srcSupis"), json::array({"imsi-999700000000001"})) << info;
    EXPECT_EQ(info.at("sigInfo").at(0).at("sigAnalytics").at(0).at("recvSigNum"), 42) << info;
    requirement.erase("thrPeriod");
    EXPECT_EQ(ask(requirement).status, 400) << "nothing is counted per second";
}

// ADR-1086: E2E_DATA_VOL_TRANS_TIME. The simulator of the radio's operations data measures, the
// NWDAF collects its files, and the test brings the AMF's location report as the MFAF does.
TEST(NwdafTransferTimeE2e, TheTimeOfAVolumeComesFromTheMeasuredCell) {
    const char* set = std::getenv("NWDAF_REDIS_URL");
    try {
        sw::redis::Redis(set != nullptr ? set : "tcp://127.0.0.1:6379")
            .del("nwdaf:coll:oam_pm"); // as above
    } catch (const std::exception& e) {
        GTEST_SKIP() << "no Valkey: " << e.what();
    }
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    const auto oam = spawn(OAM_PM_PATH,
                           "oam-pm",
                           "OAM-PM_CONFIG_FILE",
                           {{"min_granularity_seconds", 1}, {"tick_interval_ms", 100}});
    ASSERT_TRUE(nf_test::wait_tcp_listening(7840));
    std::ifstream in(CONFIG_DIR "/nwdaf.json");
    const auto config = json::parse(in);
    auto oam_pm = config.at("oam_pm");
    for (auto& job : oam_pm["jobs"]) {
        job["granularityPeriod"] = 1;
        job["reportingPeriod"] = 1;
    }
    const auto nwdaf = spawn(NWDAF_PATH, "nwdaf", "NWDAF_CONFIG_FILE", {{"oam_pm", oam_pm}});
    ASSERT_TRUE(nf_test::wait_tcp_listening(7798));

    http2::Client client({.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                          .key_path = CERTS_DIR "/hello-nf/key.pem",
                          .ca_path = CERTS_DIR "/ca/ca.crt",
                          .verify = {}});
    nf_test::attach_test_tokens(client);
    const auto now = std::chrono::system_clock::now();
    const auto run = std::to_string(1'000'000'000 + now.time_since_epoch() / 1ms % 1'000'000'000);
    const auto supi = "imsi-999703" + run.substr(1);
    const auto& cell = config.at("oam_cells").at(0);
    json report{{"type", "LOCATION_REPORT"},
                {"state", {{"active", true}}},
                {"supi", supi},
                {"timeStamp", sbi_core::format_rfc3339(now - 1s)}};
    report["location"]["nrLocation"] = {{"tai", cell.at("tai")}, {"ncgi", cell.at("ncgi")}};
    http2::ClientRequest told;
    told.method = "POST";
    told.url = "https://127.0.0.1:7798/nwdaf-inbound/v1/notifications/amf";
    told.headers.emplace("content-type", "application/json");
    told.body =
        json{{"dataAnaNotif",
              {{"dataNotif",
                {{"amfEventNotifs", json::array({json{{"reportList", json::array({report})}}})}}}}}}
            .dump();
    const auto taken = client.send(told);
    ASSERT_TRUE(taken.has_value());
    ASSERT_EQ(taken->status, 204) << taken->body;

    const auto ask = [&](const json& filter) {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7798/nnwdaf-analyticsinfo/v1/analytics?event-id="
                  "E2E_DATA_VOL_TRANS_TIME&event-filter=" +
                  sbi_core::uri::encode_query_value(filter.dump()) + "&tgt-ue=" +
                  sbi_core::uri::encode_query_value(json{{"supis", json::array({supi})}}.dump());
        const auto resp = client.send(req);
        return resp ? *resp : http2::ClientResponse{};
    };
    const json filter{{"networkArea", {{"tais", json::array({cell.at("tai")})}}},
                      {"qosRequ", {{"5qi", 9}}},
                      {"dataVlTrnsTmRqs",
                       json::array({{{"repeatDataTrans", 10},
                                     {"dataVolume", {{"downlinkVolume", 10'000'000}}}}})}};
    json info;
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto got = ask(filter);
            info = json::parse(got.body, nullptr, false);
            return got.status == 200 && info.contains("dataVlTrnsTmInfos");
        },
        30s))
        << info;
    ASSERT_TRUE(info.contains("dataVlTrnsTmInfos")) << info;
    const auto& phone = info.at("dataVlTrnsTmInfos")[0].at("e2eDataVolTransTimes")[0].at(
        "e2eDataVolTransTimePerUe")[0];
    EXPECT_EQ(phone.at("supi"), supi);
    // 80 Mbit through a cell that is made to give 85 Mbit/s, with its noise and its busy hours.
    const auto ms = phone.at("dataVolTransTime").at("avgTransTimeDl").get<int>();
    EXPECT_GT(ms, 500);
    EXPECT_LT(ms, 10'000);
    auto without = filter;
    without.erase("networkArea");
    EXPECT_EQ(ask(without).status, 400);
}
