// ADR-0931 with the real NRF and NSSF: a registration's 200 names an AMF set (TS 29.531 5.2.2.2.2
// step 2a), and ranges of tracking areas count (feature ONSSAI). The test is the AMFs.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
namespace http2 = sbi_core::http2;

constexpr const char* kAmf = "00000000-0000-4000-8000-0000000000ab";
constexpr const char* kOtherAmf = "00000000-0000-4000-8000-0000000000ac";
const std::string kNssf = "https://127.0.0.1:7801";
const std::string kAvailability = kNssf + "/nnssf-nssaiavailability/v1/nssai-availability/";

http2::TlsConfig tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

json tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}

class NssfTargetAmfIntegration : public ::testing::Test {
protected:
    void SetUp() override {
        nf_test::attach_test_tokens(client_);
        nf_test::register_test_af();
        ASSERT_TRUE(nf_test::wait_tcp_listening(7801));
        ASSERT_TRUE(nf_test::wait_registered("NSSF", "nnssf-nsselection"));
    }

    http2::ClientResponse
    send(const std::string& method, const std::string& url, const json& body = nullptr) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type",
                                method == "PATCH" ? "application/json-patch+json"
                                                  : "application/json");
            req.body = body.dump();
        }
        auto resp = client_.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }

    http2::ClientResponse ask(const std::string& what, const json& info, const std::string& tac) {
        return send("GET",
                    kNssf + "/nnssf-nsselection/v2/network-slice-information?nf-type=AMF&nf-id=" +
                        kAmf + "&slice-info-request-for-" + what + "=" +
                        sbi_core::uri::encode_query_value(info.dump()) +
                        "&tai=" + sbi_core::uri::encode_query_value(tai(tac).dump()));
    }
    http2::ClientResponse register_with(int sst, const std::string& tac) {
        return ask("registration", {{"requestedNssai", json::array({{{"sst", sst}}})}}, tac);
    }
    http2::ClientResponse session_with(int sst, const std::string& tac) {
        return ask(
            "pdu-session", {{"sNssai", {{"sst", sst}}}, {"roamingIndication", "NON_ROAMING"}}, tac);
    }

    // Slice 1 only, in TA 1 to TA 10.
    static json report() {
        return {
            {"supportedNssaiAvailabilityData",
             json::array(
                 {{{"tai", tai("000001")},
                   {"supportedSnssaiList", json::array({{{"sst", 1}}})},
                   {"taiRangeList",
                    json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                                  {"tacRangeList",
                                   json::array({{{"start", "000001"}, {"end", "00000A"}}})}}})}}})},
            {"amfSetId", "999-70-00-007"},
            {"supportedFeatures", "1"}};
    }

    std::unique_ptr<nf_test::SpawnedProcess> nrf_ =
        std::make_unique<nf_test::SpawnedProcess>(NRF_PATH);
    nf_test::SpawnedProcess nssf_{NSSF_PATH};
    http2::Client client_{tls()};
};

} // namespace

TEST_F(NssfTargetAmfIntegration, ARegistrationNamesAnAmfSetOrIsRefused) {
    const auto alone = register_with(1, "000020");
    EXPECT_EQ(alone.status, 403) << "no AMF: a 200 could not name one. " << alone.body;
    EXPECT_EQ(json::parse(alone.body).value("cause", ""), "SNSSAI_NOT_SUPPORTED");

    // From the NRF.
    const json profile{
        {"nfInstanceId", kOtherAmf},
        {"nfType", "AMF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({"127.0.0.1"})},
        {"amfInfo",
         {{"amfRegionId", "00"},
          {"amfSetId", "002"},
          {"guamiList",
           json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"amfId", "000080"}}})}}}};
    const auto put =
        send("PUT",
             "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/" + std::string(kOtherAmf),
             profile);
    ASSERT_EQ(put.status, 201) << put.body;
    auto resp = register_with(1, "000021"); // an area it has not asked the NRF about
    ASSERT_EQ(resp.status, 200) << resp.body;
    auto body = json::parse(resp.body);
    EXPECT_EQ(body.value("targetAmfSet", ""), "999-70-00-002") << resp.body;
    EXPECT_TRUE(body.contains("allowedNssaiList"));
    EXPECT_FALSE(body.contains("candidateAmfList"));

    // From what an AMF reported.
    ASSERT_EQ(send("PUT", kAvailability + kAmf, report()).status, 200);
    resp = register_with(1, "000005");
    ASSERT_EQ(resp.status, 200) << resp.body;
    EXPECT_EQ(json::parse(resp.body).value("targetAmfSet", ""), "999-70-00-007");

    // Without the NRF, in an area that nobody reported.
    nrf_.reset();
    resp = register_with(1, "000030");
    EXPECT_EQ(resp.status, 500) << resp.body;
}

TEST_F(NssfTargetAmfIntegration, AReportedRangeDecides) {
    EXPECT_EQ(session_with(2, "000002").status, 200) << "nothing is reported yet";
    const auto put = send("PUT", kAvailability + kAmf, report());
    ASSERT_EQ(put.status, 200) << put.body;
    EXPECT_EQ(json::parse(put.body).value("supportedFeatures", ""), "1");
    const auto refused = session_with(2, "000002");
    EXPECT_EQ(refused.status, 403) << refused.body;
    EXPECT_EQ(session_with(1, "000002").status, 200);
    EXPECT_EQ(session_with(2, "00000B").status, 200);

    // A patch that leaves no valid record is refused, and the record stays.
    const auto bad =
        send("PATCH",
             kAvailability + kAmf,
             json::array({{{"op", "remove"}, {"path", "/supportedNssaiAvailabilityData/0/tai"}}}));
    EXPECT_EQ(bad.status, 400) << bad.body;
    EXPECT_EQ(session_with(2, "000002").status, 403);

    // Only a slice that this network does not have: nothing is authorized.
    auto foreign = report();
    foreign["supportedNssaiAvailabilityData"][0]["supportedSnssaiList"] =
        json::array({{{"sst", 77}}});
    EXPECT_EQ(send("PUT", kAvailability + kOtherAmf, foreign).status, 204);
}

// ADR-0934, TS 23.501 5.15.14.
TEST_F(NssfTargetAmfIntegration, APhoneThatKnowsNsagsIsToldThem) {
    auto with_nsag = report();
    with_nsag["supportedNssaiAvailabilityData"][0]["nsagInfos"] =
        json::array({{{"nsagIds", {7}}, {"snssaiList", json::array({{{"sst", 1}}})}}});
    ASSERT_EQ(send("PUT", kAvailability + kAmf, with_nsag).status, 200);
    json info{{"subscribedNssai",
               json::array({{{"subscribedSnssai", {{"sst", 1}}}, {"defaultIndication", true}}})},
              {"nsagSupported", true}};
    const auto told = ask("registration", info, "000002");
    ASSERT_EQ(told.status, 200) << told.body;
    EXPECT_EQ(json::parse(told.body).at("nsagInfos").at(0).at("nsagIds"), json::array({7}));
    info.erase("nsagSupported");
    EXPECT_FALSE(json::parse(ask("registration", info, "000002").body).contains("nsagInfos"));
}

TEST_F(NssfTargetAmfIntegration, AnUnreadableParameterIsNotIgnored) {
    const auto resp = send("GET",
                           kNssf + "/nnssf-nsselection/v2/network-slice-information?nf-type=AMF" +
                               "&nf-id=" + kAmf + "&slice-info-request-for-pdu-session=%7B");
    ASSERT_EQ(resp.status, 400) << resp.body;
    const auto problem = json::parse(resp.body);
    EXPECT_EQ(problem.value("cause", ""), "OPTIONAL_QUERY_PARAM_INCORRECT");
    EXPECT_EQ(problem.at("invalidParams").at(0).at("param"),
              "query slice-info-request-for-pdu-session");
}

TEST_F(NssfTargetAmfIntegration, ASubscriberHearsOfARangeInItsArea) {
    std::mutex mutex;
    std::vector<json> heard;
    boost::asio::io_context ioc;
    http2::Server amf(ioc, "127.0.0.1", 0, tls());
    amf.add_route("POST", "/slices", [&](const http2::Request& req) {
        const std::lock_guard lock(mutex);
        heard.push_back(json::parse(req.body));
        http2::Response resp;
        resp.status = 204;
        return resp;
    });
    amf.start();
    struct Runner {
        boost::asio::io_context& ioc;
        std::thread thread{[this] { ioc.run(); }};
        ~Runner() {
            ioc.stop();
            thread.join();
        }
    } runner{ioc};
    const auto subscribe = [&](const std::string& tac, const json& more) {
        json sub{{"nfNssaiAvailabilityUri",
                  "https://127.0.0.1:" + std::to_string(amf.local_port()) + "/slices"},
                 {"event", "SNSSAI_STATUS_CHANGE_REPORT"},
                 {"taiList", json::array({tai(tac)})}};
        sub.update(more);
        return send("POST", kAvailability + "subscriptions", sub);
    };
    const auto created = subscribe("000004", json::object());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto location = created.headers.find("location");
    ASSERT_NE(location, created.headers.end());
    EXPECT_TRUE(location->second.starts_with("https://")) << location->second;
    ASSERT_EQ(subscribe("000044", json::object()).status, 201);
    ASSERT_EQ(subscribe("000004", {{"expiry", "2020-01-01T00:00:00Z"}}).status, 201);

    ASSERT_EQ(send("PUT", kAvailability + kAmf, report()).status, 200);
    const std::lock_guard lock(mutex); // the NSSF tells them before it answers
    ASSERT_EQ(heard.size(), 1U) << "one is about another area, one is over";
    EXPECT_EQ(heard[0].at("authorizedNssaiAvailabilityData").at(0).at("tai"), tai("000004"));
}
