// ADR-1114, TS 23.273 6.1: a client asks the GMLC where a phone is. Real NRF, UDR, UDM, AUSF, PCF,
// AMF, LMF and GMLC; the rows are entered as the console does it, through the tables of
// node-config. The phone and its gNB are the test's own.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>

#include "../function_tables_database.hpp"
#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;
using nlohmann::json;

constexpr const char* kNetwork = "5G:mnc070.mcc999.3gppnetwork.org";
constexpr const char* kGpsi = "msisdn-9997000001"; // of kTestSupi, as the UDR is seeded

struct WhereIsThePhone : nf_test::FunctionTablesDatabase {
    void SetUp() override {
        nf_test::FunctionTablesDatabase::SetUp();
        if (url.empty()) {
            return;
        }
        ::setenv("UDR_FUNCTIONS_DATABASE_URL", as("udr").c_str(), 1);
        ::setenv("LMF_DATABASE_URL", as("lmf").c_str(), 1);
        ::setenv("GMLC_DATABASE_URL", as("gmlc").c_str(), 1);
    }
    void TearDown() override {
        for (const char* name :
             {"UDR_FUNCTIONS_DATABASE_URL", "LMF_DATABASE_URL", "GMLC_DATABASE_URL"}) {
            ::unsetenv(name);
        }
    }
    void enter(const char* function, const char* table, const json& row) {
        tables->change(
            function, table, {{"by", "anna"}, {"reason", "test"}, {"rows", json::array({row})}});
    }
};

void register_phone(NgapTestGnb& gnb) {
    const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
    gnb.send_raw(gnb.build_initial_ue_message(1, request));
    NgapTestGnb::DownlinkNas nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto challenge = nf_test::parse_authentication_request(nas.nas_pdu);
    ASSERT_TRUE(challenge.has_value());
    const auto res_star = nf_test::compute_res_star(*challenge, kNetwork);
    ASSERT_TRUE(res_star.has_value());
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, 1, nf_test::build_authentication_response(*res_star)));
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kNetwork);
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, 1, nf_test::build_security_mode_complete(keys, 0, request, "")));
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto accept = nf_test::open_secured_downlink(keys, 1, nas.nas_pdu);
    ASSERT_TRUE(accept.has_value());
    ASSERT_EQ(accept->at(2), 0x42); // REGISTRATION ACCEPT
}

} // namespace

TEST_F(WhereIsThePhone, TheTablesOfTheOperatorAndTheSubscriberDecide) {
    nf_test::SpawnedProcess nrf{NRF_PATH}, udr{UDR_PATH}, udm{UDM_PATH}, ausf{AUSF_PATH},
        pcf{PCF_PATH}, amf{AMF_PATH};
    std::optional<nf_test::SpawnedProcess> lmf(std::in_place, LMF_PATH),
        gmlc(std::in_place, GMLC_PATH);
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    nf_test::attach_test_tokens(client);
    ASSERT_TRUE(nf_test::wait_ue_can_register());
    ASSERT_TRUE(nf_test::wait_registered("LMF", "nlmf-loc"));
    ASSERT_TRUE(nf_test::wait_registered("GMLC", "ngmlc-loc"));
    for (const char* url : {"https://127.0.0.1:7782/", "https://127.0.0.1:7783/"}) {
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] {
                sbi_core::http2::ClientRequest req;
                req.method = "GET";
                req.url = url;
                return client.send(req).has_value();
            },
            std::chrono::seconds(15)));
    }

    json last;
    const auto ask = [&](json more = json::object()) {
        json body{
            {"externalClientType", "VALUE_ADDED_SERVICES"}, {"afId", "taxi"}, {"gpsi", kGpsi}};
        body.update(more);
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7794/ngmlc-loc/v1/provide-location";
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto got = client.send(req);
        last = got ? json::parse(got->body, nullptr, false) : json();
        return got ? static_cast<int>(got->status) : 0;
    };
    // A change of a table has its effect after about two seconds.
    const auto becomes = [&](int status, const std::string& cause = {}) {
        return nf_test::wait_until_ready(
            [&] { return ask() == status && (cause.empty() || last.value("cause", "") == cause); },
            std::chrono::seconds(10),
            std::chrono::milliseconds(300));
    };

    EXPECT_TRUE(becomes(403, "UNKOWN_EXTERNAL_CLIENT_OR_AF")) << last;
    enter("gmlc",
          "client",
          {{"client", "taxi"}, {"kind", "VALUE_ADDED_SERVICES"}, {"allowed", true}});
    // The test data of the UDR lets everybody locate this subscriber; the operator's row says no.
    enter("udr",
          "location_privacy",
          {{"subscriber", nf_test::kTestSupi},
           {"client", "taxi"},
           {"action", "LOCATION_NOT_ALLOWED"}});
    EXPECT_TRUE(becomes(403, "POSITIONING_DENIED")) << last;
    enter("udr",
          "location_privacy",
          {{"subscriber", nf_test::kTestSupi},
           {"client", "taxi"},
           {"action", "LOCATION_ALLOWED_WITHOUT_NOTIFICATION"}});
    EXPECT_TRUE(becomes(403, "DETACHED_USER")) << last;

    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb.ng_setup(0x000094));
    ASSERT_NO_FATAL_FAILURE(register_phone(gnb));
    EXPECT_TRUE(becomes(500, "POSITIONING_FAILED")) << last;
    enter("lmf",
          "cell",
          {{"network", "99970"},
           {"cell", "000000001"},
           {"name", "Harbour"},
           {"latitude", 25.1},
           {"longitude", 55.2},
           {"radius_m", 800}});
    ASSERT_TRUE(becomes(200)) << last;
    EXPECT_EQ(last.at("locationEstimate"),
              json({{"shape", "POINT_UNCERTAINTY_CIRCLE"},
                    {"point", {{"lat", 25.1}, {"lon", 55.2}}},
                    {"uncertainty", 800.0}}));
    EXPECT_EQ(last.at("gpsi"), kGpsi);
    EXPECT_FALSE(last.contains("supi")) << "who asks with a number does not get the SIM identity";
    EXPECT_EQ(ask({{"gpsi", "msisdn-100000000"}}), 403);
    EXPECT_EQ(last.value("cause", ""), "UNKNOWN_UE_IDENTIFIER");
    EXPECT_EQ(ask({{"ldrType", "PERIODIC"}}), 501);

    // Each of them is in the table that the console shows, with what the client got.
    json rows;
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            rows = tables->rows("gmlc", "location_request", "located", nullptr).at("rows");
            return !rows.empty();
        },
        std::chrono::seconds(5)));
    ASSERT_FALSE(rows.empty());
    EXPECT_EQ(rows.at(0).at("client"), "taxi");
    EXPECT_EQ(rows.at(0).at("latitude"), 25.1);
    EXPECT_EQ(rows.at(0).at("method"), "CELLID");

    // The same rows are read again after a restart.
    gmlc.emplace(GMLC_PATH);
    lmf.emplace(LMF_PATH);
    ASSERT_TRUE(nf_test::wait_registered("LMF", "nlmf-loc"));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return ask() == 200; }, std::chrono::seconds(20)))
        << last;
}
