// ADR-0797: AIOTF discovery by aiot-area-ids through the real nrf process (TLS 1.3 + mTLS HTTP/2,
// real NRF token). TS 29.510 V19.8.0 table 6.2.3.2.3.1-1 (Query-AIoT); TS 23.369 V19.5.0 5.3.1.
// The parameter is sent as a percent-encoded JSON array (TS 29.501 V19.5.0 5.3.13). NFProfile
// shape: TS29510_Nnrf_NFManagement.yaml aiotfInfoList / AiotfInfo.aiotAreaIDList.
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {
using nlohmann::json;
constexpr const char* kNrf = "https://127.0.0.1:7777";

std::string pct(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

json area(const std::string& code) {
    return json{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"aiotAreaCode", code}};
}

class NrfAiotDiscoveryE2e : public ::testing::Test {
protected:
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    sbi_core::http2::Client client_ = nf_test::oauth2_test_client();

    void SetUp() override {
        ASSERT_GT(nrf_.pid(), 0) << "failed to fork nrf";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777)) << "nrf is not listening on 7777";
    }

    void register_aiotf(const std::string& id, const json& areas) {
        const json profile{{"nfInstanceId", id},
                           {"nfType", "AIOTF"},
                           {"nfStatus", "REGISTERED"},
                           {"ipv4Addresses", {"127.0.0.1"}},
                           {"aiotfInfoList", {{"1", {{"aiotAreaIDList", areas}}}}}};
        const nf_test::EnforcedRoute put{.method = "PUT",
                                         .url =
                                             std::string(kNrf) + "/nnrf-nfm/v1/nf-instances/" + id,
                                         .body = profile.dump()};
        const auto resp = nf_test::send_to(client_, put, "");
        ASSERT_EQ(resp.status, 201) << resp.body;
    }

    nf_test::EnforcedRoute discover(const std::string& extra) {
        return nf_test::EnforcedRoute{
            .method = "GET",
            .url = std::string(kNrf) +
                   "/nnrf-disc/v1/nf-instances?target-nf-type=AIOTF&requester-nf-type=NEF" + extra};
    }
};

std::vector<std::string> ids_of(const json& result) {
    std::vector<std::string> out;
    for (const auto& p : result.value("nfInstances", json::array())) {
        out.push_back(p.at("nfInstanceId").get<std::string>());
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

TEST_F(NrfAiotDiscoveryE2e, ReturnsOnlyTheAiotfsServingEveryRequestedArea) {
    const std::string a = "a1b2c3d4-0000-4000-8000-0000000000f1";
    const std::string b = "a1b2c3d4-0000-4000-8000-0000000000f2";
    register_aiotf(a, json::array({area("00A1B2"), area("00A1B3")}));
    register_aiotf(b, json::array({area("00A1B2")}));
    const auto bearer = nf_test::oauth2_test_token(client_, "nnrf-disc", "NRF");
    ASSERT_FALSE(bearer.empty());

    auto resp = nf_test::send_to(
        client_, discover("&aiot-area-ids=" + pct(json::array({area("00A1B2")}).dump())), bearer);
    ASSERT_EQ(resp.status, 200) << resp.body;
    EXPECT_EQ(ids_of(json::parse(resp.body)), (std::vector<std::string>{a, b}));

    resp = nf_test::send_to(
        client_,
        discover("&aiot-area-ids=" + pct(json::array({area("00A1B2"), area("00a1b3")}).dump())),
        bearer);
    ASSERT_EQ(resp.status, 200) << resp.body;
    EXPECT_EQ(ids_of(json::parse(resp.body)), (std::vector<std::string>{a}));

    resp = nf_test::send_to(
        client_, discover("&aiot-area-ids=" + pct(json::array({area("00FFFF")}).dump())), bearer);
    ASSERT_EQ(resp.status, 200) << resp.body;
    EXPECT_TRUE(ids_of(json::parse(resp.body)).empty()) << resp.body;

    // Without the parameter, discovery is as before: both.
    resp = nf_test::send_to(client_, discover(""), bearer);
    ASSERT_EQ(resp.status, 200) << resp.body;
    EXPECT_EQ(ids_of(json::parse(resp.body)), (std::vector<std::string>{a, b}));
}

TEST_F(NrfAiotDiscoveryE2e, AMalformedAiotAreaIdsIsA400NamingTheQueryParameter) {
    const auto bearer = nf_test::oauth2_test_token(client_, "nnrf-disc", "NRF");
    ASSERT_FALSE(bearer.empty());
    const auto resp = nf_test::send_to(client_, discover("&aiot-area-ids=999,70,00A1B2"), bearer);
    ASSERT_EQ(resp.status, 400) << resp.body;
    const auto problem = json::parse(resp.body, nullptr, false);
    ASSERT_TRUE(problem.is_object()) << resp.body;
    EXPECT_EQ(problem.value("cause", ""), "MANDATORY_IE_INCORRECT");
    ASSERT_TRUE(problem.contains("invalidParams")) << resp.body;
    EXPECT_EQ(problem["invalidParams"][0].value("param", ""), "query aiot-area-ids");
}
