// ADR-0932: the AMF tells the NSSF which slices it serves in which tracking area (TS 23.501 5.15.8,
// TS 29.531 5.3.2.2), from the Supported TA Lists of its gNBs.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include "ngap_test_gnb.hpp"
#include "slice_availability.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;

const amf::ngap::SNssaiBytes kOne{.sst = 1, .sd = std::nullopt};
const amf::ngap::SNssaiBytes kTwo{.sst = 2, .sd = std::array<std::uint8_t, 3>{0, 0, 0xab}};

json tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}

TEST(AmfSliceAvailability, WhatBothTheGnbsAndTheAmfHaveIsReported) {
    const json one{{"sst", 1}};
    const json two{{"sst", 2}, {"sd", "0000AB"}}; // the case of an SD does not matter
    const json other{{"sst", 7}};
    const auto info = amf::availability_info(
        {{{"tai", tai("000002")}, {"slices", {two, other}}},
         {{"tai", tai("000001")}, {"slices", {one}}},
         {{"tai", tai("000003")}, {"slices", {other}}},
         {{"tai", tai("000002")}, {"slices", {one, two}}}}, // a second gNB of the same area
        {kOne, kTwo},
        "999-70-00-007");
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(
        *info,
        (json{{"supportedNssaiAvailabilityData",
               json::array({{{"tai", tai("000001")}, {"supportedSnssaiList", json::array({one})}},
                            {{"tai", tai("000002")},
                             {"supportedSnssaiList",
                              json::array({one, {{"sst", 2}, {"sd", "0000ab"}}})}}})},
              {"amfSetId", "999-70-00-007"}}));
    EXPECT_FALSE(amf::availability_info({}, {kOne}, "x").has_value());
    EXPECT_FALSE(
        amf::availability_info({{{"tai", tai("000003")}, {"slices", {other}}}}, {kOne}, "x")
            .has_value());
    EXPECT_EQ(amf::amf_set_name("999", "70", 0xca, 0x3f), "999-70-ca-03f");
}

TEST(AmfSliceAvailability, TheSettingIsChecked) {
    EXPECT_FALSE(amf::parse_nssf_slices(json::object())->report_availability);
    EXPECT_FALSE(amf::parse_nssf_slices(json::object())->ask_at_registration);
    EXPECT_TRUE(amf::parse_nssf_slices({{"ask_at_registration", true}})->ask_at_registration);
    const auto given =
        amf::parse_nssf_slices({{"report_availability", true}, {"refresh_seconds", 5}});
    ASSERT_TRUE(given.has_value());
    EXPECT_TRUE(given->report_availability);
    EXPECT_EQ(given->refresh, 5s);
    for (const auto& bad : {json{{"refresh_seconds", 4}},
                            json{{"report_availability", 1}},
                            json{{"ask_at_registration", "yes"}},
                            json{{"unknown", true}},
                            json(3)}) {
        EXPECT_FALSE(amf::parse_nssf_slices(bad).has_value()) << bad.dump();
    }
}

class AmfSliceAvailabilityE2E : public ::testing::Test {
protected:
    void SetUp() override {
        std::ifstream in(CONFIG_DIR "/amf.json");
        auto config = json::parse(in);
        config["supported_slices"] = json::array({{{"sst", 1}}, {{"sst", 2}}});
        config["nssf_slices"] = {{"report_availability", true}, {"refresh_seconds", 5}};
        const auto path = ::testing::TempDir() + "slice_availability_amf.json";
        std::ofstream(path) << config.dump(2);
        ::setenv("AMF_CONFIG_FILE", path.c_str(), 1);
        amf_ = std::make_unique<nf_test::SpawnedProcess>(AMF_PATH);
        ::unsetenv("AMF_CONFIG_FILE");
        nf_test::attach_test_tokens(client_);
        nf_test::register_test_af();
        ASSERT_TRUE(nf_test::wait_tcp_listening(7801));
        ASSERT_TRUE(nf_test::wait_registered("NSSF", "nnssf-nsselection"));
        ASSERT_TRUE(nf_test::wait_registered("AMF", "namf-comm"));
    }

    // May a session have slice 2 in this tracking area? The catalogue has it; the gNB has slice 1.
    long session_with_slice_two(const std::string& tac) {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url =
            "https://127.0.0.1:7801/nnssf-nsselection/v2/network-slice-information?nf-type=AMF"
            "&nf-id=00000000-0000-4000-8000-0000000000ab&slice-info-request-for-pdu-session=" +
            sbi_core::uri::encode_query_value(
                json{{"sNssai", {{"sst", 2}}}, {"roamingIndication", "NON_ROAMING"}}.dump()) +
            "&tai=" + sbi_core::uri::encode_query_value(tai(tac).dump());
        const auto resp = client_.send(req);
        return resp.has_value() ? resp->status : 0;
    }

    bool becomes(long status, const std::string& tac) {
        for (int i = 0; i < 150; ++i) {
            if (session_with_slice_two(tac) == status) {
                return true;
            }
            std::this_thread::sleep_for(100ms);
        }
        return false;
    }

    nf_test::SpawnedProcess nrf_{NRF_PATH};
    std::unique_ptr<nf_test::SpawnedProcess> nssf_ =
        std::make_unique<nf_test::SpawnedProcess>(NSSF_PATH);
    std::unique_ptr<nf_test::SpawnedProcess> amf_;
    sbi_core::http2::Client client_{{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                     .key_path = CERTS_DIR "/hello-nf/key.pem",
                                     .ca_path = CERTS_DIR "/ca/ca.crt",
                                     .verify = {}}};
};

TEST_F(AmfSliceAvailabilityE2E, TheNssfKnowsTheSlicesOfAGnbsTrackingArea) {
    EXPECT_EQ(session_with_slice_two("00002a"), 200); // no gNB yet: the catalogue decides
    {
        nf_test::NgapTestGnb gnb;
        ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
        ASSERT_TRUE(gnb.ng_setup(0x501, 0x2a)); // slice 1 in tracking area 2a
        EXPECT_TRUE(becomes(403, "00002a"));
        EXPECT_EQ(session_with_slice_two("00002b"), 200);
    }
    EXPECT_TRUE(becomes(200, "00002a")); // the gNB has gone, and the report with it

    nf_test::NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb.ng_setup(0x501, 0x2a));
    EXPECT_TRUE(becomes(403, "00002a"));
    nssf_.reset(); // it forgets what it was told, and hears it again
    nssf_ = std::make_unique<nf_test::SpawnedProcess>(NSSF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7801));
    EXPECT_TRUE(becomes(403, "00002a"));
}

} // namespace
