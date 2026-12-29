// ADR-0979: the ADM (TS 29.369, TS 33.369 5.2 and 6.1) through the real nrf, udr and adm over mTLS
// with OAuth2. The test asks as an AIOTF.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "aiot/keys.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "device_keys.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kAdm = "https://127.0.0.1:7852";
constexpr const char* kAiotfInstanceId = "6c9e5f3a-1d2b-4c8e-9a10-00000000a107";
constexpr const char* kFirst = "iJmfcAAAAAE=";
constexpr const char* kSecond = "iJmfcAAAAAI=";
constexpr const char* kRandN = "101112131415161718191a1b1c1d1e1f";
constexpr const char* kRandD = "202122232425262728292a2b2c2d2e2f";
// Not those of the lab's file.
const json kKeys{{kFirst, "000102030405060708090a0b0c0d0e0f"},
                 {kSecond, "0f0e0d0c0b0a09080706050403020100"}};

std::string written(const std::string& name, const std::string& content) {
    const auto path =
        std::filesystem::temp_directory_path() / (name + std::to_string(::getpid()) + ".json");
    std::ofstream(path) << content;
    return path;
}

TEST(AdmDeviceKeys, OnlyAGoodFileIsRead) {
    const auto keys = adm::DeviceKeys::read(written("adm-keys-", kKeys.dump()));
    ASSERT_TRUE(keys) << keys.error();
    EXPECT_EQ(keys->size(), 2U);
    EXPECT_EQ(keys->devices(nullptr).size(), 2U);
    EXPECT_FALSE(adm::DeviceKeys::read("/nowhere"));
    for (const json& bad : {json::array(),
                            json{{"iJmfcAAAAA==", "000102030405060708090a0b0c0d0e0f"}},
                            json{{"!", "000102030405060708090a0b0c0d0e0f"}},
                            json{{kFirst, "0001020304"}},
                            json{{kFirst, 5}}}) {
        EXPECT_FALSE(adm::DeviceKeys::read(written("adm-bad-", bad.dump()))) << bad;
    }
}

class Adm : public ::testing::Test {
protected:
    void SetUp() override {
        std::ifstream in(ADM_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["device_keys_file"] = written("adm-keys-", kKeys.dump());
        cfg["max_authentication_vectors"] = 3;
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        udr_.emplace(UDR_PATH);
        nf_test::wait_tcp_listening(7781);
        ::setenv("ADM_CONFIG_FILE", written("adm-", cfg.dump()).c_str(), 1);
        adm_.emplace(ADM_PATH);
        ::unsetenv("ADM_CONFIG_FILE");
        nf_test::wait_tcp_listening(7852);
        ASSERT_TRUE(nf_test::wait_registered("UDR", "nudr-dr"));
        nf_test::register_test_nf(kAiotfInstanceId, "AIOTF");
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] {
                token = token_for("nadm-dm%20nadm-sec");
                return !token.empty();
            },
            std::chrono::seconds(15)));
    }
    std::string token_for(const std::string& scope) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" + std::string(kAiotfInstanceId) +
                   "&scope=" + scope + "&targetNfType=ADM";
        const auto resp = client.send(req);
        return resp.has_value() && resp->status == 200
                   ? json::parse(resp->body).at("access_token").get<std::string>()
                   : "";
    }
    http2::ClientResponse call(const std::string& method,
                               const std::string& path,
                               const json& body = {},
                               const std::string& type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = kAdm + path;
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }

    http2::Client client{{.cert_path = CERTS_DIR "/aiotf/cert.pem",
                          .key_path = CERTS_DIR "/aiotf/key.pem",
                          .ca_path = CERTS_DIR "/ca/ca.crt",
                          .verify = {}}};
    std::string token;
    std::optional<nf_test::SpawnedProcess> nrf_, udr_, adm_;
};

// TS 33.369 5.2.2 steps 1, 7 to 9 and 11.
TEST_F(Adm, GivesWhatAuthenticatesADevice) {
    const std::string sec = "/nadm-sec/v1";
    const auto rand = call("POST", sec + "/get-rand");
    ASSERT_EQ(rand.status, 200) << rand.body;
    const auto rand_n = json::parse(rand.body).at("randN").get<std::string>();
    EXPECT_EQ(rand_n.size(), 32U);
    EXPECT_NE(json::parse(call("POST", sec + "/get-rand").body).at("randN"), rand_n);

    json asked{{"randN", kRandN}, {"randDlist", {kRandD}}, {"aiotDevPermId", kFirst}};
    const auto one = call("POST", sec + "/get-authentication", asked);
    ASSERT_EQ(one.status, 200) << one.body;
    // As in AiotKeys of tests/conformance/test_aiot_core.cpp, for this device.
    const auto expected = [](const char* device) {
        const auto key = aka_crypto::from_hex(kKeys.at(device).get<std::string>()).value();
        return aka_crypto::to_hex(aiot::response(key,
                                                 aka_crypto::from_hex<16>(kRandN).value(),
                                                 aka_crypto::from_hex<16>(kRandD).value(),
                                                 aka_crypto::eap::base64_decode(device).value()));
    };
    EXPECT_EQ(json::parse(one.body),
              (json{{"authDataSets",
                     json::array({{{"randD", kRandD},
                                   {"authDataSet",
                                    json::array({{{"xres", expected(kFirst)},
                                                  {"aiotDevPermId", kFirst}}})}}})}}));

    // Those of PLMN 999-70, or all: any of them may have answered.
    asked.erase("aiotDevPermId");
    asked["filteringInfo"] = aka_crypto::eap::base64_encode({0x13, 0x33, 0x3e, 0xe0});
    for (int i = 0; i < 2; ++i) {
        const auto group = call("POST", sec + "/get-authentication", asked);
        ASSERT_EQ(group.status, 200) << group.body;
        const auto set = json::parse(group.body).at("authDataSets")[0].at("authDataSet");
        ASSERT_EQ(set.size(), 2U);
        EXPECT_EQ(set[1].at("aiotDevPermId"), kSecond);
        EXPECT_EQ(set[1].at("xres"), expected(kSecond));
        asked.erase("filteringInfo");
    }
    asked["randDlist"] = {kRandD, kRandN};
    EXPECT_EQ(call("POST", sec + "/get-authentication", asked).status, 413) << "4 are over 3";
    asked["randDlist"] = {kRandD};
    asked["filteringInfo"] = "AA==";
    EXPECT_EQ(call("POST", sec + "/get-authentication", asked).status, 400);
    asked.erase("filteringInfo");
    asked["aiotDevPermId"] = "iJmfcAAAAAM=";
    const auto unknown = call("POST", sec + "/get-authentication", asked);
    EXPECT_EQ(unknown.status, 404) << "the UDR knows it, but there is no key";
    EXPECT_EQ(json::parse(unknown.body).at("cause"), "DATA_NOT_FOUND");

    const auto key = call("POST",
                          sec + "/get-session-key",
                          {{"aiotDevPermId", kFirst}, {"randN", kRandN}, {"randD", kRandD}});
    ASSERT_EQ(key.status, 200) << key.body;
    EXPECT_EQ(json::parse(key.body), (json{{"kAiotf", "61774e70e295aa4161ba6b5cec8edbd9"}}));
    EXPECT_EQ(call("POST", sec + "/get-tid", {{"aiotDevPermId", kFirst}}).status, 501);
}

// TS 23.369 7.5.2, 7.5.3.
TEST_F(Adm, KeepsWhereADeviceWasLast) {
    const std::string all = "/nadm-dm/v1/aiot-device-profile-data";
    const auto one = all + "/" + kFirst;
    const auto got = call("GET", one);
    ASSERT_EQ(got.status, 200) << got.body;
    EXPECT_EQ(json::parse(got.body).at("aiotDevPermId"), kFirst);

    const json last{{"lastKnownAiotfInfoInd", true}, {"lastKnownAiotfId", kAiotfInstanceId}};
    const auto merge = "application/merge-patch+json";
    EXPECT_EQ(call("PATCH", one, {{"lastKnownAiotfInfo", last}}).status, 415);
    const auto done = call("PATCH", one, {{"lastKnownAiotfInfo", last}}, merge);
    EXPECT_EQ(done.status, 204) << done.body;
    EXPECT_EQ(json::parse(call("GET", one).body).at("lastKnownAiotfInfo"), last);
    EXPECT_EQ(call("PATCH", one, {{"lastKnownAiotfInfo", last}}, merge).status, 204) << "the same";
    EXPECT_EQ(call("PATCH", one, {{"lastKnownAiotfInfo", nullptr}}, merge).status, 400)
        << "it is mandatory";
    EXPECT_EQ(call("PATCH", one, {{"aiotDevPermId", kSecond}}, merge).status, 400);
    EXPECT_EQ(call("PATCH", all + "/AAAA", {{"lastKnownAiotfInfo", last}}, merge).status, 404);

    const auto two = call("GET", all + "?requester-aiot-devices-id=" + kFirst + "," + kSecond);
    ASSERT_EQ(two.status, 200) << two.body;
    EXPECT_EQ(json::parse(two.body).at("aiotDevProfileDataList").size(), 2U);
    EXPECT_EQ(call("GET", all).status, 400);

    const auto af = call("GET", "/nadm-dm/v1/af-authorization-data?af-id=af-app-1");
    ASSERT_EQ(af.status, 200) << af.body;
    EXPECT_EQ(json::parse(af.body).at("afAuthData").at("af-app-1").at("afId"), "af-app-1");
    EXPECT_EQ(call("GET", "/nadm-dm/v1/af-authorization-data?af-id=nobody").status, 404);
}

TEST_F(Adm, GivesKeysToAnAiotfOnly) {
    http2::ClientRequest req;
    req.method = "POST";
    req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=nadm-sec&targetNfType=ADM";
    nf_test::register_test_af();
    const auto refused = nf_test::test_af_client().send(req);
    ASSERT_TRUE(refused.has_value());
    EXPECT_NE(refused->status, 200) << "the NRF gave an AF a token for the keys";

    const auto both = std::exchange(token, token_for("nadm-dm"));
    ASSERT_FALSE(token.empty());
    EXPECT_EQ(call("POST", "/nadm-sec/v1/get-rand").status, 403) << "a token for the profiles";
    token.clear();
    EXPECT_EQ(call("POST", "/nadm-sec/v1/get-rand").status, 401);
}

} // namespace
