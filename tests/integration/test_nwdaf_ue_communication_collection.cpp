// ADR-0756: NWDAF UE_COMMUNICATION (TS 23.288 V19.7.0 6.7.3) through the real NWDAF binary.
//
// The UPF delivers its TS 29.564 USER_DATA_USAGE_MEASURES NotificationData to the NWDAF's
// /nwdaf-inbound/v1/ue-comm (the eventNotifyUri the SMF relays, TS 23.502 4.15.4.5.2 step 5).
// This test plays the UPF's part, then asks Nnwdaf_AnalyticsInfo for UE_COMMUNICATION. The UPF
// sending these reports is tested in test_upf_usage_exposure.cpp (ADR-0661), the SMF relay in
// tests/conformance/test_smf_ee_relay.cpp (ADR-0662).
//
// Real processes over TLS 1.3 + mTLS HTTP/2 with real NRF tokens: an NRF and an NWDAF in role
// anlf (config/nwdaf.json, port 7798, smf_base_url set, so UE_COMMUNICATION is served). The NWDAF
// keeps the collected timeline in Valkey; without one the test is skipped, not passed.
#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <tuple>
#include <utility>

#include "no_charging.hpp"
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
        .verify = {},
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
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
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

// One TS 29.564 NotificationData with one USER_DATA_USAGE_MEASURES item: the session's cumulative
// octets, the shape nfs/upf/src/usage_exposure.cpp sends (ADR-0661).
json upf_usage(const std::string& supi,
               std::chrono::system_clock::time_point at,
               std::chrono::system_clock::time_point started,
               std::uint64_t ul,
               std::uint64_t dl) {
    const auto vol = [](std::uint64_t o) { return std::to_string(o) + " B"; };
    return {{"correlationId", "nwdaf-uecomm-test"},
            {"notificationItems",
             json::array({{{"eventType", "USER_DATA_USAGE_MEASURES"},
                           {"ueIpv4Addr", "10.45.0.9"},
                           {"timeStamp", sbi_core::format_rfc3339(at)},
                           {"startTime", sbi_core::format_rfc3339(started)},
                           {"supi", supi},
                           {"dnn", "internet"},
                           {"snssai", {{"sst", 1}, {"sd", "000001"}}},
                           {"userDataUsageMeasurements",
                            json::array({{{"volumeMeasurement",
                                           {{"totalVolume", vol(ul + dl)},
                                            {"ulVolume", vol(ul)},
                                            {"dlVolume", vol(dl)}}}}})}}})}};
}

class NwdafUeCommunicationE2e : public ::testing::Test {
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

TEST_F(NwdafUeCommunicationE2e, UpfUsageReportsBecomeUeCommunicationStatistics) {
    // A SUPI unique to this run: the timeline in Valkey is shared with earlier runs.
    const auto unique = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count() %
                        1000000000;
    char supi[32];
    std::snprintf(supi, sizeof(supi), "imsi-99970%010lld", static_cast<long long>(unique));
    const auto now = std::chrono::system_clock::now();
    const auto started = now - 60s;
    // Baseline, then 20 s of growth, then idle.
    for (const auto& [at, ul, dl] :
         {std::tuple{now - 40s, std::uint64_t{1000}, std::uint64_t{1000}},
          std::tuple{now - 30s, std::uint64_t{1500}, std::uint64_t{3000}},
          std::tuple{now - 20s, std::uint64_t{2000}, std::uint64_t{5000}},
          std::tuple{now - 10s, std::uint64_t{2000}, std::uint64_t{5000}}}) {
        const auto posted =
            send("POST", "/nwdaf-inbound/v1/ue-comm", upf_usage(supi, at, started, ul, dl).dump());
        ASSERT_TRUE(posted.has_value());
        ASSERT_EQ(posted->status, 204) << posted->body;
    }

    const std::string tgt = url_encode(json{{"supis", json::array({supi})}}.dump());
    const auto got =
        send("GET", "/nnwdaf-analyticsinfo/v1/analytics?event-id=UE_COMMUNICATION&tgt-ue=" + tgt);
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 200) << got->body;
    const auto body = json::parse(got->body);
    ASSERT_TRUE(body.contains("ueComms")) << body.dump();
    const auto& comms = body.at("ueComms");
    ASSERT_EQ(comms.size(), 1U) << body.dump();
    const auto& c = comms.at(0);
    // TS 29.520 UeCommunication: commDur and trafChar required, and ts (or recurringTime).
    EXPECT_TRUE(c.contains("commDur") && c.contains("trafChar") && c.contains("ts")) << c.dump();
    EXPECT_GE(c.at("commDur").get<int>(), 19);
    EXPECT_LE(c.at("commDur").get<int>(), 21);
    EXPECT_EQ(c.at("trafChar").at("dnn"), "internet");
    EXPECT_EQ(c.at("trafChar").at("ulVol"), 1000);
    EXPECT_EQ(c.at("trafChar").at("dlVol"), 4000);
    EXPECT_EQ(c.at("perioCommInd"), false);

    // ADR-0938: DN_PERFORMANCE from the same reports. 5000 octets in 20 s of traffic.
    const auto rates =
        send("GET", "/nnwdaf-analyticsinfo/v1/analytics?event-id=DN_PERFORMANCE&tgt-ue=" + tgt);
    ASSERT_TRUE(rates.has_value());
    ASSERT_EQ(rates->status, 200) << rates->body;
    const auto infos = json::parse(rates->body).at("dnPerfInfos");
    ASSERT_EQ(infos.size(), 1U) << rates->body;
    EXPECT_EQ(infos.at(0).at("dnn"), "internet");
    const auto rate =
        infos.at(0).at("dnPerf").at(0).at("perfData").at("avgTrafficRate").get<std::string>();
    EXPECT_NEAR(std::stod(rate), 2000.0, 120.0) << rate; // the reports tell whole seconds
    EXPECT_TRUE(rate.ends_with(" bps")) << rate;
    const auto any = send("GET",
                          "/nnwdaf-analyticsinfo/v1/analytics?event-id=DN_PERFORMANCE&tgt-ue=" +
                              url_encode(json{{"anyUe", true}}.dump()));
    ASSERT_TRUE(any.has_value());
    EXPECT_EQ(any->status, 400) << any->body;

    // ADR-0941: DISPERSION. All of the data was used on one slice.
    const auto spread = send(
        "GET",
        "/nnwdaf-analyticsinfo/v1/analytics?event-id=DISPERSION&tgt-ue=" + tgt + "&event-filter=" +
            url_encode(json{{"snssais",
                             json::array({upf_usage(supi, now, started, 0, 0)
                                              .at("notificationItems")
                                              .at(0)
                                              .at("snssai")})}}
                           .dump()));
    ASSERT_TRUE(spread.has_value());
    ASSERT_EQ(spread->status, 200) << spread->body;
    const auto on = json::parse(spread->body).at("disperInfos").at(0).at("disperCollects").at(0);
    EXPECT_EQ(on.at("disperAmount"), 5000) << on;
    EXPECT_EQ(on.at("disperClass"), "FIXED") << on;
    EXPECT_EQ(on.at("usageRank"), 1) << on;

    // ADR-0942: PDU_SESSION_TRAFFIC. No flow was told, so none of it is the expected one.
    const json expected{{"flowDescs", json::array({"permit out 17 from any 5004 to assigned"})}};
    const auto traffic =
        send("GET",
             "/nnwdaf-analyticsinfo/v1/analytics?event-id=PDU_SESSION_TRAFFIC&tgt-ue=" + tgt +
                 "&event-filter=" +
                 url_encode(json{{"dnns", json::array({"internet"})},
                                 {"pduSesTrafReqs", json::array({expected})}}
                                .dump()));
    ASSERT_TRUE(traffic.has_value());
    ASSERT_EQ(traffic->status, 200) << traffic->body;
    const auto told = json::parse(traffic->body).at("pduSesTrafInfos").at(0);
    EXPECT_FALSE(told.contains("tdMatchTrafs")) << told;
    EXPECT_EQ(told.at("tdUnmatchTrafs").at(0).at("allVol"), 5000) << told;
}

TEST_F(NwdafUeCommunicationE2e, AnalyticsWithoutOneSupiIsRejectedNamingTgtUe) {
    const auto got = send("GET", "/nnwdaf-analyticsinfo/v1/analytics?event-id=UE_COMMUNICATION");
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 400) << got->body;
    const auto problem = json::parse(got->body);
    EXPECT_EQ(problem.value("cause", ""), "OPTIONAL_QUERY_PARAM_INCORRECT") << problem.dump();
    EXPECT_EQ(problem.at("invalidParams").at(0).at("param"), "query tgt-ue") << problem.dump();
}

TEST_F(NwdafUeCommunicationE2e, SubscriptionWithApplicationIdsIsRejectedNamingAppIds) {
    const json sub{{"eventSubscriptions",
                    json::array({{{"event", "UE_COMMUNICATION"},
                                  {"tgtUe", {{"supis", json::array({"imsi-999700000000001"})}}},
                                  {"appIds", json::array({"app1"})}}})},
                   {"notificationURI", "https://127.0.0.1:19995/ue-comm"},
                   {"notifCorrId", "corr-ue-comm"}};
    const auto got = send("POST", "/nnwdaf-eventssubscription/v1/subscriptions", sub.dump());
    ASSERT_TRUE(got.has_value());
    ASSERT_EQ(got->status, 400) << got->body;
    const auto problem = json::parse(got->body);
    EXPECT_EQ(problem.value("cause", ""), "OPTIONAL_IE_INCORRECT") << problem.dump();
    EXPECT_EQ(problem.at("invalidParams").at(0).at("param"), "/eventSubscriptions/0/appIds")
        << problem.dump();
}

// TS 23.288 6.7.3.4 step 2c through the real SMF (ADR-0662's promised end-to-end leg): a
// UE_COMMUNICATION subscription makes the NWDAF subscribe at the SMF for that SUPI, and deleting it
// makes the NWDAF unsubscribe. The SMF subscription's Location is the NWDAF's collection record in
// Valkey (nwdaf:coll:smf_ue_comm:<supi>). No UPF runs: the SUPI has no PDU session, so the SMF has
// nothing to relay and answers 201 (ADR-0662). UPF -> NWDAF reports are the test above.
TEST(NwdafUeCommunicationSmf, ASubscriptionStartsAndItsDeletionStopsTheSmfCollection) {
    if (!valkey_reachable()) {
        GTEST_SKIP() << "no Valkey at " << redis_url() << " -- skipped, not passed";
    }
    nf_test::SpawnedProcess nrf{NRF_PATH};
    std::this_thread::sleep_for(200ms);
    nf_test::SpawnedProcess smf{SMF_PATH};
    nf_test::SpawnedProcess anlf{NWDAF_PATH};
    auto client = make_client();
    nf_test::attach_test_tokens(client);
    const auto send = [&](const char* method, const std::string& path, const std::string& body) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = std::string(kAnlfBase) + path;
        if (!body.empty()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body;
        }
        return client.send(req);
    };
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto r = send("GET", "/nnwdaf-analyticsinfo/v1/context", "");
            return r.has_value() && r->status != 0;
        },
        30s));

    const auto unique = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count() %
                        1000000000;
    char supi[32];
    std::snprintf(supi, sizeof(supi), "imsi-99971%010lld", static_cast<long long>(unique));
    const json sub{{"eventSubscriptions",
                    json::array({{{"event", "UE_COMMUNICATION"},
                                  {"tgtUe", {{"supis", json::array({supi})}}}}})},
                   {"notificationURI", "https://127.0.0.1:19995/ue-comm"},
                   {"notifCorrId", "corr-ue-comm-smf"}};
    const auto created = send("POST", "/nnwdaf-eventssubscription/v1/subscriptions", sub.dump());
    ASSERT_TRUE(created.has_value());
    ASSERT_EQ(created->status, 201) << created->body;
    const auto location = created->headers.find("location");
    ASSERT_NE(location, created->headers.end());

    sw::redis::Redis redis(redis_url());
    const std::string key = std::string("nwdaf:coll:smf_ue_comm:") + supi;
    std::string smf_location;
    // The collection pass runs every report period (10 s by default) and retries until the SMF
    // (which starts alongside) accepts.
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto raw = redis.get(key);
            if (!raw) {
                return false;
            }
            smf_location = json::parse(*raw).value("location", "");
            return !smf_location.empty();
        },
        60s))
        << "the NWDAF never subscribed at the SMF for " << supi;
    // The SMF's Location is absolute ({apiRoot}/nsmf-event-exposure/v1/subscriptions/{id}).
    EXPECT_NE(smf_location.find("/nsmf-event-exposure/v1/subscriptions/"), std::string::npos)
        << smf_location;

    const auto path = location->second.rfind("https://", 0) == 0
                          ? location->second.substr(location->second.find('/', 8))
                          : location->second;
    const auto deleted = send("DELETE", path, "");
    ASSERT_TRUE(deleted.has_value());
    ASSERT_EQ(deleted->status, 204) << deleted->body;
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return !redis.get(key); }, 60s))
        << "the NWDAF never unsubscribed at the SMF for " << supi;
}
