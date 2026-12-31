// ADR-1064: an application function learns over the NEF where a phone is (TS 23.502 4.15.3.2.2).
// Real NRF, UDR, UDM, AUSF, PCF, AMF and NEF; the phone, the gNB and the application are the test's
// own.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "udr_adapter.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nf_test::NgapTestGnb;
using nlohmann::json;

constexpr const char* kServingNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";

void register_phone(NgapTestGnb& gnb) {
    const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
    gnb.send_raw(gnb.build_initial_ue_message(1, request));
    NgapTestGnb::DownlinkNas nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto challenge = nf_test::parse_authentication_request(nas.nas_pdu);
    ASSERT_TRUE(challenge.has_value());
    const auto res_star = nf_test::compute_res_star(*challenge, kServingNetworkName);
    ASSERT_TRUE(res_star.has_value());
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, 1, nf_test::build_authentication_response(*res_star)));
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName);
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, 1, nf_test::build_security_mode_complete(keys, 0, request, "")));
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
}

sbi_core::http2::TlsConfig certificate(const std::string& name) {
    return {.cert_path = CERTS_DIR "/" + name + "/cert.pem",
            .key_path = CERTS_DIR "/" + name + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt"};
}

// The core with an application beside it, and a customer whose number is 9997000001.
class NefLocation : public ::testing::Test {
protected:
    NefLocation() {
        for (const std::string path : {"/af", "/revoked"}) {
            application_.add_route("POST", path, [this, path](const auto& req) {
                const std::lock_guard lock(mutex_);
                told_[path].push_back(json::parse(req.body));
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            });
        }
        application_.start();
        serving_ = std::jthread([this] { io_.run(); });
        nf_test::attach_test_tokens(client_);
    }
    ~NefLocation() override {
        io_.stop(); // before the thread is joined
        ::unsetenv("NEF_CONFIG_FILE");
    }

    void start(const json& consent) {
        std::ifstream in(std::string(CONFIG_DIR) + "/nef.json");
        auto config = json::parse(in);
        config["location_consent"] = consent;
        const auto path = ::testing::TempDir() + "nef_location.json";
        std::ofstream(path) << config.dump(2);
        ::setenv("NEF_CONFIG_FILE", path.c_str(), 1);
        for (const char* program :
             {NRF_PATH, UDR_PATH, UDM_PATH, AUSF_PATH, PCF_PATH, AMF_PATH, NEF_PATH}) {
            programs_.push_back(std::make_unique<nf_test::SpawnedProcess>(program));
        }
        ASSERT_TRUE(nf_test::wait_ue_can_register());
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] {
                return udr_.provision_network(nf_test::kTestSupi, "9997000001", "default")
                    .has_value();
            },
            20s));
    }

    std::pair<int, std::string> ask(const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7790/3gpp-monitoring-event/v1/fleet/subscriptions";
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client_.send(req);
        return resp.has_value() ? std::pair(static_cast<int>(resp->status), resp->body)
                                : std::pair(0, resp.error());
    }
    // Until the NEF and the UDM have found each other.
    std::pair<int, std::string> ask_until(const json& body, int status) {
        std::pair<int, std::string> answer;
        (void)nf_test::wait_until_ready(
            [&] {
                answer = ask(body);
                return answer.first == status;
            },
            30s);
        return answer;
    }

    void consent(const json& given) {
        const auto now =
            udr_.consent(nf_test::kTestSupi, json{{"userConsentPerPurposeList", given}});
        ASSERT_TRUE(now.has_value()) << now.error();
    }

    // What the application was told first at `path`.
    json told(const std::string& path) {
        json out;
        (void)nf_test::wait_until_ready(
            [&] {
                const std::lock_guard lock(mutex_);
                if (told_[path].empty()) {
                    return false;
                }
                out = told_[path].front();
                return true;
            },
            10s);
        return out;
    }

    const json wanted_{{"notificationDestination", "https://127.0.0.1:18664/af"},
                       {"monitoringType", "LOCATION_REPORTING"},
                       {"locationType", "CURRENT_LOCATION"},
                       {"msisdn", "9997000001"},
                       {"immediateRep", true},
                       {"maximumNumberOfReports", 10}};
    provisioning::UdrAdapter udr_{
        provisioning::parse_udr_adapter_config(
            {{"udr_base_url", "https://127.0.0.1:7781"},
             {"serving_plmn_id", "99970"},
             {"authentication",
              {{"method", "5G_AKA"},
               {"management_field", "8000"},
               {"initial_sqn", "000000000000"}}},
             {"network_profiles",
              {{"default",
                {{"snssais", json::array({{{"sst", 1}, {"sd", "000001"}}})},
                 {"dnn", "internet"},
                 {"ue_ambr", {{"uplink", "1 Gbps"}, {"downlink", "1 Gbps"}}}}}}}}),
        certificate("provisioning")};
    std::mutex mutex_;
    std::map<std::string, std::vector<json>> told_;

private:
    boost::asio::io_context io_;
    sbi_core::http2::Server application_{io_, "127.0.0.1", 18664, certificate("af")};
    sbi_core::http2::Client client_{certificate("af")};
    std::vector<std::unique_ptr<nf_test::SpawnedProcess>> programs_;
    std::jthread serving_;
};

TEST_F(NefLocation, AnApplicationLearnsWhereAPhoneIs) {
    ASSERT_NO_FATAL_FAILURE(start({{"required", false}}));
    // Before the phone is there.
    const auto followed = ask_until(wanted_, 201);
    ASSERT_EQ(followed.first, 201) << followed.second;
    EXPECT_FALSE(json::parse(followed.second).contains("monitoringEventReport"));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb.ng_setup(0x000094));
    ASSERT_NO_FATAL_FAILURE(register_phone(gnb));
    const auto news = told("/af");
    ASSERT_FALSE(news.is_null()) << "the application was not told where the phone is";
    const auto report = news.at("monitoringEventReports").at(0);
    EXPECT_EQ(report.at("monitoringType"), "LOCATION_REPORTING");
    EXPECT_EQ(report.at("msisdn"), "9997000001");
    const auto place = report.at("locationInfo").at("userLocation").at("nrLocation");
    EXPECT_EQ(place.at("tai").at("tac"), "000001");
    EXPECT_EQ(news.dump().find("999700000000001"), std::string::npos)
        << "the SUPI stays in the core";

    // Now it is there: the answer has it.
    auto once = wanted_;
    once["maximumNumberOfReports"] = 1;
    const auto answer = ask(once);
    ASSERT_EQ(answer.first, 200) << answer.second;
    EXPECT_EQ(json::parse(answer.second).at("locationInfo").at("userLocation").at("nrLocation"),
              place);

    once["msisdn"] = "9997000009999";
    EXPECT_EQ(ask(once).first, 404) << "nobody has this number";
}

// ADR-1065: TS 29.522 4.4.2, for an edge server.
TEST_F(NefLocation, WithoutTheCustomersConsentNobodyLearnsIt) {
    ASSERT_NO_FATAL_FAILURE(
        start({{"required", true}, {"edge_servers", {nf_test::kTestAfInstanceId}}}));
    auto wanted = wanted_;
    const auto deaf = ask_until(wanted, 403);
    EXPECT_EQ(deaf.first, 403) << deaf.second;
    EXPECT_EQ(json::parse(deaf.second).value("cause", ""), "CONSENT_REVOCATION_NOT_SUPPORTED");
    wanted["supportedFeatures"] = "4000000"; // feature 27, UserConsentRevocation
    EXPECT_EQ(ask(wanted).first, 400) << "nowhere to tell it";
    wanted["revocationNotifUri"] = "https://127.0.0.1:18664/revoked";

    // Consent for other applications is none for those at the edge.
    ASSERT_NO_FATAL_FAILURE(consent(
        {{"NW_CAP_EXPOSURE", "CONSENT_GIVEN"}, {"EDGEAPP_UE_LOCATION", "CONSENT_NOT_GIVEN"}}));
    const auto refused = ask_until(wanted, 403);
    EXPECT_EQ(refused.first, 403) << refused.second;
    EXPECT_EQ(json::parse(refused.second).value("cause", ""), "USER_CONSENT_NOT_GRANTED");

    ASSERT_NO_FATAL_FAILURE(consent({{"EDGEAPP_UE_LOCATION", "CONSENT_GIVEN"}}));
    const auto taken = ask(wanted);
    ASSERT_EQ(taken.first, 201) << taken.second;

    // Taken back before the phone comes.
    ASSERT_NO_FATAL_FAILURE(consent({{"EDGEAPP_UE_LOCATION", "CONSENT_NOT_GIVEN"}}));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb.ng_setup(0x000094));
    ASSERT_NO_FATAL_FAILURE(register_phone(gnb));
    const auto news = told("/revoked");
    ASSERT_FALSE(news.is_null()) << "the application does not learn that the consent is gone";
    EXPECT_EQ(news.at("consentsRevoked"),
              json::array({{{"ucPurpose", "EDGEAPP_UE_LOCATION"}, {"msisdn", "9997000001"}}}));
    const std::lock_guard lock(mutex_);
    EXPECT_TRUE(told_["/af"].empty()) << "it learned the place";
}

} // namespace
