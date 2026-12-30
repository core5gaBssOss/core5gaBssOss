// ADR-0652/ADR-0653: NWDAF UE_MOBILITY and NETWORK_PERFORMANCE (number of UEs) (TS 23.288
// V19.7.0 6.7.2) end to end through the real NWDAF binary.
//
// The DCCF collection delivers the AMF's TS 29.518 AmfEventNotification bodies to the NWDAF's
// inbound URI as a TS 29.576 NmfafDataRetrievalNotification, with dataAnaNotif.dataNotif
// .amfEventNotifs (TS 29.575 NotificationData). This test plays the MFAF's part: it POSTs that
// body to /nwdaf-inbound/v1/notifications/amf, as test_nwdaf_mtlf.cpp does for the NRF source.
// It then asks Nnwdaf_AnalyticsInfo for UE_MOBILITY. The AMF sending these reports is
// tested in test_amf_ngap_handover.cpp (ADR-0651); the DCCF/MFAF relay of an AMF source in
// test_dccf.cpp / test_mfaf.cpp.
//
// Real processes over TLS 1.3 + mTLS HTTP/2 with real NRF tokens: an NRF and an NWDAF in role
// anlf (config/nwdaf.json, port 7798). The NWDAF keeps the collected timeline in Valkey; without
// one the test is skipped, not passed.
#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <utility>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;

constexpr const char* kAnlfBase = "https://127.0.0.1:7798";

sbi_core::http2::Client make_client() {
    sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    return sbi_core::http2::Client(std::move(tls));
}

std::string redis_url() {
    const char* url = std::getenv("NWDAF_REDIS_URL");
    return url != nullptr ? url : "tcp://127.0.0.1:6379";
}

bool valkey_reachable() {
    try {
        sw::redis::Redis(redis_url()).ping();
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::string url_encode(const std::string& s) {
    std::string out;
    for (const unsigned char c : s) {
        if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

nf_test::SpawnedProcess spawn_anlf_after_nrf() {
    std::this_thread::sleep_for(200ms);
    return nf_test::SpawnedProcess(NWDAF_PATH);
}

json nr_location(const char* cell) {
    const json plmn = {{"mcc", "999"}, {"mnc", "70"}};
    return {{"tai", {{"plmnId", plmn}, {"tac", "000001"}}},
            {"ncgi", {{"plmnId", plmn}, {"nrCellId", cell}}}};
}

// One AmfEventNotification with one LOCATION_REPORT, the shape nfs/amf/src/event_exposure.cpp
// sends (ADR-0651).
json amf_location_notification(const std::string& supi,
                               std::chrono::system_clock::time_point at,
                               const char* cell) {
    return {{"notifyCorrelationId", "amf"},
            {"reportList",
             json::array({{{"type", "LOCATION_REPORT"},
                           {"state", {{"active", true}}},
                           {"timeStamp", sbi_core::format_rfc3339(at)},
                           {"supi", supi},
                           {"location", {{"nrLocation", nr_location(cell)}}}}})}};
}

class NwdafUeMobility : public ::testing::Test {
protected:
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess anlf_ = spawn_anlf_after_nrf();
    sbi_core::http2::Client client_ = make_client();

    void SetUp() override {
        if (!valkey_reachable()) {
            GTEST_SKIP() << "no Valkey at " << redis_url() << " -- skipped, not passed";
        }
        ASSERT_GT(anlf_.pid(), 0);
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                sbi_core::http2::ClientRequest req;
                req.method = "GET";
                req.url = std::string(kAnlfBase) + "/nnwdaf-analyticsinfo/v1/context";
                const auto r = client_.send(req);
                return r.has_value() && r->status != 0;
            },
            30s))
            << "the NWDAF never became reachable";
    }

    std::optional<sbi_core::http2::ClientResponse>
    send(const char* method, const std::string& path, const std::string& body = "") {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = std::string(kAnlfBase) + path;
        if (!body.empty()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body;
        }
        auto r = client_.send(req);
        if (!r.has_value()) {
            return std::nullopt;
        }
        return std::move(*r);
    }
};

} // namespace

TEST_F(NwdafUeMobility, CollectedAmfLocationReportsBecomeTimeSlotsForTheSupi) {
    // A SUPI unique to this run: the timeline in Valkey is shared with earlier runs.
    const auto unique = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count() %
                        1000000000;
    char supi[32];
    std::snprintf(supi, sizeof(supi), "imsi-99970%010lld", static_cast<long long>(unique));
    const auto now = std::chrono::system_clock::now();
    const json delivery{
        {"dataAnaNotif",
         {{"dataNotif",
           {{"amfEventNotifs",
             json::array({amf_location_notification(supi, now - 20s, "000000010"),
                          amf_location_notification(supi, now - 10s, "000000020")})}}}}}};
    const auto posted = send("POST", "/nwdaf-inbound/v1/notifications/amf", delivery.dump());
    ASSERT_TRUE(posted.has_value());
    ASSERT_EQ(posted->status, 204) << posted->body;

    const std::string tgt = url_encode(json{{"supis", json::array({supi})}}.dump());
    const auto got =
        send("GET", "/nnwdaf-analyticsinfo/v1/analytics?event-id=UE_MOBILITY&tgt-ue=" + tgt);
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 200) << got->body;
    const auto body = json::parse(got->body);
    ASSERT_TRUE(body.contains("ueMobs")) << body.dump();
    const auto& slots = body.at("ueMobs");
    ASSERT_EQ(slots.size(), 2U) << body.dump();
    // TS 29.520 UeMobility: duration and locInfos required, and ts (or recurringTime).
    for (const auto& s : slots) {
        EXPECT_TRUE(s.contains("ts") && s.contains("duration") && s.contains("locInfos"))
            << s.dump();
    }
    EXPECT_EQ(slots.at(0).at("locInfos").at(0).at("loc").at("nrLocation").at("ncgi").at("nrCellId"),
              "000000010");
    EXPECT_EQ(slots.at(1).at("locInfos").at(0).at("loc").at("nrLocation").at("ncgi").at("nrCellId"),
              "000000020");
    EXPECT_GE(slots.at(0).at("duration").get<int>(), 9);
    EXPECT_LE(slots.at(0).at("duration").get<int>(), 11);
}

TEST_F(NwdafUeMobility, AnalyticsWithoutOneSupiIsRejectedNamingTgtUe) {
    const auto got = send("GET", "/nnwdaf-analyticsinfo/v1/analytics?event-id=UE_MOBILITY");
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 400) << got->body;
    const auto problem = json::parse(got->body);
    EXPECT_EQ(problem.value("cause", ""), "OPTIONAL_QUERY_PARAM_INCORRECT") << problem.dump();
    EXPECT_EQ(problem.at("invalidParams").at(0).at("param"), "query tgt-ue") << problem.dump();
}

TEST_F(NwdafUeMobility, SubscriptionForAGroupIsRejectedNamingTgtUe) {
    const json sub{
        {"eventSubscriptions",
         json::array({{{"event", "UE_MOBILITY"},
                       {"tgtUe", {{"intGroupIds", json::array({"00000001-999-70-01"})}}}}})},
        {"notificationURI", "https://127.0.0.1:19995/ue-mobility"},
        {"notifCorrId", "corr-ue-mobility"}};
    const auto got = send("POST", "/nnwdaf-eventssubscription/v1/subscriptions", sub.dump());
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 400) << got->body;
    const auto problem = json::parse(got->body);
    EXPECT_EQ(problem.value("cause", ""), "OPTIONAL_IE_INCORRECT") << problem.dump();
    EXPECT_EQ(problem.at("invalidParams").at(0).at("param"), "/eventSubscriptions/0/tgtUe")
        << problem.dump();
}

// ADR-0653: NETWORK_PERFORMANCE NUM_OF_UE (TS 23.288 6.6, Table 6.6.2-2) from the same collected
// AMF location reports: two UEs in a TA unique to this run, for 20 s and 10 s of a 30 s period,
// average one UE.
TEST_F(NwdafUeMobility, NumberOfUesPerTaFromTheSameCollection) {
    const auto unique = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    char tac[8];
    std::snprintf(tac, sizeof(tac), "%06llX", static_cast<unsigned long long>(unique & 0xFFFFFF));
    char supi_a[32];
    char supi_b[32];
    std::snprintf(
        supi_a, sizeof(supi_a), "imsi-99971%010lld", static_cast<long long>(unique % 1000000000));
    std::snprintf(
        supi_b, sizeof(supi_b), "imsi-99972%010lld", static_cast<long long>(unique % 1000000000));
    const auto now = std::chrono::system_clock::now();
    auto in_tac = [&](const char* supi, std::chrono::system_clock::time_point at) {
        json n = amf_location_notification(supi, at, "000000010");
        n["reportList"][0]["location"]["nrLocation"]["tai"]["tac"] = tac;
        return n;
    };
    const json delivery{
        {"dataAnaNotif",
         {{"dataNotif",
           {{"amfEventNotifs",
             json::array({in_tac(supi_a, now - 20s), in_tac(supi_b, now - 10s)})}}}}}};
    const auto posted = send("POST", "/nwdaf-inbound/v1/notifications/amf", delivery.dump());
    ASSERT_TRUE(posted.has_value());
    ASSERT_EQ(posted->status, 204) << posted->body;

    const json tai{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
    const std::string filter = url_encode(json{
        {"networkArea", {{"tais", json::array({tai})}}},
        {"nwPerfTypes",
         json::array({"NUM_OF_UE"})}}.dump());
    const std::string tgt = url_encode(json{{"anyUe", true}}.dump());
    const std::string ana =
        url_encode(json{{"startTs", sbi_core::format_rfc3339(now - 30s)}}.dump());
    const auto got = send("GET",
                          "/nnwdaf-analyticsinfo/v1/analytics?event-id=NETWORK_PERFORMANCE"
                          "&event-filter=" +
                              filter + "&tgt-ue=" + tgt + "&ana-req=" + ana);
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 200) << got->body;
    const auto body = json::parse(got->body);
    ASSERT_TRUE(body.contains("nwPerfs")) << body.dump();
    ASSERT_EQ(body.at("nwPerfs").size(), 1U) << body.dump();
    const auto& perf = body.at("nwPerfs").at(0);
    EXPECT_EQ(perf.at("nwPerfType"), "NUM_OF_UE");
    EXPECT_EQ(perf.at("networkArea").at("tais").at(0).at("tac"), tac);
    EXPECT_EQ(perf.at("absoluteNum"), 1) << perf.dump();
}

TEST_F(NwdafUeMobility, NetworkPerformanceWithoutAnAreaIsRejectedNamingTheFilter) {
    const auto got = send("GET", "/nnwdaf-analyticsinfo/v1/analytics?event-id=NETWORK_PERFORMANCE");
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 400) << got->body;
    const auto problem = json::parse(got->body);
    EXPECT_EQ(problem.value("cause", ""), "OPTIONAL_QUERY_PARAM_INCORRECT") << problem.dump();
    EXPECT_EQ(problem.at("invalidParams").at(0).at("param"), "query event-filter")
        << problem.dump();
}

// ADR-0944: how many UEs were in an area and which share of them moved, from the same reports.
TEST_F(NwdafUeMobility, MovementBehaviourCountsTheUesOfAnArea) {
    const auto now = std::chrono::system_clock::now();
    const auto run =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    std::ostringstream tac; // an area of this run: earlier reports stay in Valkey
    tac << std::hex << std::setw(6) << std::setfill('0') << run % 0xffffff;
    json reports = json::array();
    const auto entered = [&](int ue, std::chrono::seconds ago, const char* cell) {
        auto one = amf_location_notification(
            "imsi-99970" + std::to_string(run % 1000000000) + std::to_string(ue), now - ago, cell);
        one["reportList"][0]["location"]["nrLocation"]["tai"]["tac"] = tac.str();
        reports.push_back(one);
    };
    entered(1, 60s, "000000001");
    entered(2, 60s, "000000001");
    entered(2, 30s, "000000002");
    const auto taken =
        send("POST",
             "/nwdaf-inbound/v1/notifications/amf",
             json{{"dataAnaNotif", {{"dataNotif", {{"amfEventNotifs", reports}}}}}}.dump());
    ASSERT_TRUE(taken.has_value());
    ASSERT_EQ(taken->status, 204) << taken->body;

    const json tai{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac.str()}};
    const json filter{{"networkArea", {{"tais", json::array({tai})}}}};
    const std::string path =
        "/nnwdaf-analyticsinfo/v1/analytics?event-id=MOVEMENT_BEHAVIOUR&event-filter=" +
        url_encode(filter.dump());
    const auto got = send("GET", path + "&tgt-ue=" + url_encode(R"({"anyUe":true})"));
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 200) << got->body;
    const auto slot = json::parse(got->body).at("movBehavInfos").at(0).at("movBehavs").at(0);
    EXPECT_EQ(slot.at("numOfUe"), 2) << slot;
    EXPECT_EQ(slot.at("ratio"), 50) << slot;

    const auto nobody = send("GET", path);
    ASSERT_TRUE(nobody.has_value());
    EXPECT_EQ(nobody->status, 400) << nobody->body;
}
