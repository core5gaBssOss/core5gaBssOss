// ADR-1064: an application function learns over the NEF where a phone is (TS 23.502 4.15.3.2.2).
// Real NRF, UDR, UDM, AUSF, PCF, AMF and NEF; the phone, the gNB and the application are the test's
// own.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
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

TEST(NefLocation, AnApplicationLearnsWhereAPhoneIs) {
    const sbi_core::http2::TlsConfig tls{.cert_path = CERTS_DIR "/af/cert.pem",
                                         .key_path = CERTS_DIR "/af/key.pem",
                                         .ca_path = CERTS_DIR "/ca/ca.crt"};
    // The application.
    std::mutex mutex;
    std::vector<json> told;
    boost::asio::io_context io;
    sbi_core::http2::Server application(io, "127.0.0.1", 18664, tls);
    application.add_route("POST", "/af", [&](const sbi_core::http2::Request& req) {
        const std::lock_guard lock(mutex);
        told.push_back(json::parse(req.body));
        sbi_core::http2::Response resp;
        resp.status = 204;
        return resp;
    });
    application.start();
    std::jthread serving([&] { io.run(); });
    const struct Stop {
        boost::asio::io_context& io;
        ~Stop() { io.stop(); } // before the thread is joined
    } stop{io};

    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess udm(UDM_PATH);
    nf_test::SpawnedProcess ausf(AUSF_PATH);
    nf_test::SpawnedProcess pcf(PCF_PATH);
    nf_test::SpawnedProcess amf(AMF_PATH);
    nf_test::SpawnedProcess nef(NEF_PATH);
    sbi_core::http2::Client client(tls);
    nf_test::attach_test_tokens(client);
    const auto ask = [&](const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7790/3gpp-monitoring-event/v1/fleet/subscriptions";
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client.send(req);
        return resp.has_value() ? std::pair(static_cast<int>(resp->status), resp->body)
                                : std::pair(0, resp.error());
    };
    ASSERT_TRUE(nf_test::wait_ue_can_register());
    json wanted{{"notificationDestination", "https://127.0.0.1:18664/af"},
                {"monitoringType", "LOCATION_REPORTING"},
                {"locationType", "CURRENT_LOCATION"},
                {"msisdn", "9997000001"},
                {"immediateRep", true},
                {"maximumNumberOfReports", 10}};
    // Before the phone is there.
    std::pair<int, std::string> followed;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            followed = ask(wanted);
            return followed.first == 201;
        },
        30s))
        << followed.first << followed.second;
    EXPECT_FALSE(json::parse(followed.second).contains("monitoringEventReport"));

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb.ng_setup(0x000094));
    ASSERT_NO_FATAL_FAILURE(register_phone(gnb));
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex);
            return !told.empty();
        },
        10s))
        << "the application was not told where the phone is";
    json report;
    {
        const std::lock_guard lock(mutex);
        report = told[0].at("monitoringEventReports").at(0);
    }
    EXPECT_EQ(report.at("monitoringType"), "LOCATION_REPORTING");
    EXPECT_EQ(report.at("msisdn"), "9997000001");
    const auto place = report.at("locationInfo").at("userLocation").at("nrLocation");
    EXPECT_EQ(place.at("tai").at("tac"), "000001");
    EXPECT_FALSE(report.dump().contains("999700000000001")) << "the SUPI stays in the core";

    // Now it is there: the answer has it.
    wanted["maximumNumberOfReports"] = 1;
    const auto once = ask(wanted);
    ASSERT_EQ(once.first, 200) << once.second;
    EXPECT_EQ(json::parse(once.second).at("locationInfo").at("userLocation").at("nrLocation"),
              place);

    wanted["msisdn"] = "9997000009999";
    EXPECT_EQ(ask(wanted).first, 404) << "nobody has this number";
}

} // namespace
