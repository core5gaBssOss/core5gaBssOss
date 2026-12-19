// HSS increment 1 (ADR-0796): the UDM-HSS interworking services of TS 29.563 V19.4.0 over real
// nrf + hss processes (TLS 1.3 + mTLS HTTP/2, NRF-issued tokens), with config/hss.json's two
// subscribers. Each case follows the TS 29.563 clause 5 flow it names (TS 23.632 V19.2.0 4.2.2 for
// the vector, 4.5 for HSS discovery). The UE side of the vector is recomputed from the configured
// K/OP with libs/aka-crypto, so a vector the UE would reject fails here.
#include <nlohmann/json.hpp>

#include <chrono>
#include <string>
#include <thread>

#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"
#include "aka_crypto/milenage.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {
using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kHss = "https://127.0.0.1:7828";
// config/hss.json: subscriber 1 has PGW data, an IMEI, an MME and an MSC/VLR registered, and MTC
// provider mtc-provider-1 allowed; subscriber 2 has none of them.
constexpr const char* kImsi1 = "999700000000101";
constexpr const char* kImsi2 = "999700000000102";
constexpr const char* kSnn = "5G:mnc070.mcc999.3gppnetwork.org";

// A client with the lab AF's certificate (the identity the test tokens are issued to).
http2::Client af_client() {
    return http2::Client(http2::TlsConfig{
        .cert_path = CERTS_DIR "/af/cert.pem",
        .key_path = CERTS_DIR "/af/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
}

class Hss : public ::testing::Test {
protected:
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess hss_{HSS_PATH};
    http2::Client client_ = af_client();

    void SetUp() override {
        ASSERT_GT(nrf_.pid(), 0) << "failed to fork nrf";
        ASSERT_GT(hss_.pid(), 0) << "failed to fork hss";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777)) << "nrf not listening";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7828)) << "hss not listening";
        nf_test::attach_test_tokens(client_);
        // The HSS answers before its NFRegister lands, and the NRF issues no nhss-* token until
        // then: wait for the first authorized answer.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                return send("GET",
                            "/nhss-sdm/v1/imsi-" + std::string(kImsi1) + "/ue-context-in-pgw-data")
                           .status == 200;
            },
            std::chrono::seconds(15)))
            << "hss never answered an authorized request";
    }

    http2::ClientResponse send(const std::string& method,
                               const std::string& path,
                               const std::string& body = "",
                               const std::string& content_type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = std::string(kHss) + path;
        if (!body.empty()) {
            req.headers.emplace("content-type", content_type);
            req.body = body;
        }
        const auto r = client_.send(req);
        return r.has_value() ? *r : http2::ClientResponse{};
    }

    static std::string cause_of(const http2::ClientResponse& r) {
        const auto j = json::parse(r.body, nullptr, false);
        return j.is_object() ? j.value("cause", "") : "";
    }
};

// TS 29.563 5.2.2.2.2 / TS 23.632 4.2.2: the UDM gets a 5G HE AKA vector the UE accepts.
TEST_F(Hss, GenerateAvGivesAVectorTheUeAccepts) {
    const auto r =
        send("POST",
             "/nhss-ueau/v1/generate-av",
             json{{"imsi", kImsi1}, {"authType", "5G_AKA"}, {"servingNetworkName", kSnn}}.dump());
    ASSERT_EQ(r.status, 200) << r.body;
    const auto av = json::parse(r.body).at("av5GHeAka");
    EXPECT_EQ(av.at("avType"), "5G_HE_AKA");

    // The UE: K/OP from config/hss.json (TS 35.207 Test Set 1).
    const auto k = *aka_crypto::from_hex<16>("465b5ce8b199b49faa5f0a2ee238a6bc");
    const auto opc =
        aka_crypto::derive_opc(k, *aka_crypto::from_hex<16>("cdc202d5123e20f62b6d676ac72cb318"));
    const auto rand = *aka_crypto::from_hex<16>(av.at("rand").get<std::string>());
    const auto autn = *aka_crypto::from_hex<16>(av.at("autn").get<std::string>());
    const auto out = aka_crypto::f2345(opc, k, rand);
    aka_crypto::Ak48 sqn_xor_ak{};
    std::copy(autn.begin(), autn.begin() + 6, sqn_xor_ak.begin());
    aka_crypto::Sqn sqn{};
    for (std::size_t i = 0; i < 6; ++i) {
        sqn[i] = sqn_xor_ak[i] ^ out.ak[i];
    }
    EXPECT_EQ(aka_crypto::to_hex(sqn), "ff9bb4d0b607")
        << "the first vector uses the configured SQN";
    const aka_crypto::Amf amf{autn[6], autn[7]};
    const auto mac = aka_crypto::f1(opc, k, rand, sqn, amf);
    EXPECT_TRUE(std::equal(mac.begin(), mac.end(), autn.begin() + 8)) << "MAC-A does not verify";
    EXPECT_EQ(av.at("xresStar"),
              aka_crypto::to_hex(aka_crypto::derive_res_star(out.ck, out.ik, kSnn, rand, out.res)));
    EXPECT_EQ(av.at("kausf"),
              aka_crypto::to_hex(aka_crypto::derive_kausf(out.ck, out.ik, kSnn, sqn_xor_ak)));
}

TEST_F(Hss, GenerateAvForEapAkaPrimeAndForAnUnknownUser) {
    auto r = send(
        "POST",
        "/nhss-ueau/v1/generate-av",
        json{{"imsi", kImsi2}, {"authType", "EAP_AKA_PRIME"}, {"servingNetworkName", kSnn}}.dump());
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(json::parse(r.body).contains("avEapAkaPrime")) << r.body;
    // Table 6.1.7.3-1.
    r = send("POST",
             "/nhss-ueau/v1/generate-av",
             json{{"imsi", "999700000000199"}, {"authType", "5G_AKA"}, {"servingNetworkName", kSnn}}
                 .dump());
    EXPECT_EQ(r.status, 404) << r.body;
    EXPECT_EQ(cause_of(r), "USER_NOT_FOUND");
}

// TS 29.563 5.3.2.2.2: 200 with the data, 404 DATA_NOT_FOUND when the UE has none.
TEST_F(Hss, UeContextInPgwData) {
    auto r = send("GET", "/nhss-sdm/v1/imsi-" + std::string(kImsi1) + "/ue-context-in-pgw-data");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(json::parse(r.body)["pgwInfo"][0]["dnn"], "internet") << r.body;
    r = send("GET", "/nhss-sdm/v1/imsi-" + std::string(kImsi2) + "/ue-context-in-pgw-data");
    EXPECT_EQ(r.status, 404) << r.body;
    EXPECT_EQ(cause_of(r), "DATA_NOT_FOUND");
}

// TS 29.563 5.3.2.3-5.3.2.6: subscribe (absolute Location, immediate report), modify (RFC 6902
// only), unsubscribe.
TEST_F(Hss, SdmSubscriptionLifecycle) {
    const std::string ue = "imsi-" + std::string(kImsi1);
    const json sub{
        {"nfInstanceId", nf_test::kTestAfInstanceId},
        {"callbackReference", "https://127.0.0.1:1/cb"},
        {"monitoredResourceUris",
         json::array({std::string(kHss) + "/nhss-sdm/v1/" + ue + "/ue-context-in-pgw-data"})},
        {"immediateReport", true}};
    auto r = send("POST", "/nhss-sdm/v1/" + ue + "/subscriptions", sub.dump());
    ASSERT_EQ(r.status, 201) << r.body;
    const auto loc = r.headers.find("location");
    ASSERT_NE(loc, r.headers.end());
    EXPECT_EQ(loc->second.rfind(std::string(kHss) + "/nhss-sdm/v1/" + ue + "/subscriptions/", 0),
              0U)
        << loc->second;
    EXPECT_EQ(json::parse(r.body)["report"]["ueContextInPgwData"]["pgwInfo"][0]["dnn"], "internet");
    const auto path = loc->second.substr(std::string(kHss).size());

    const std::string patch =
        R"([{"op":"replace","path":"/callbackReference","value":"https://127.0.0.1:2/cb"}])";
    r = send("PATCH", path, patch, "application/merge-patch+json");
    EXPECT_EQ(r.status, 415) << r.body;
    r = send("PATCH", path, patch, "application/json-patch+json");
    EXPECT_EQ(r.status, 204) << r.body;

    EXPECT_EQ(send("DELETE", path).status, 204);
    r = send("DELETE", path);
    EXPECT_EQ(r.status, 404) << r.body;
    EXPECT_EQ(cause_of(r), "SUBSCRIPTION_NOT_FOUND");

    // Step 2c: another resource cannot be monitored.
    auto other = sub;
    other["monitoredResourceUris"] = json::array({std::string(kHss) + "/nhss-sdm/v1/" + ue + "/x"});
    EXPECT_EQ(send("POST", "/nhss-sdm/v1/" + ue + "/subscriptions", other.dump()).status, 501);
}

// TS 29.563 5.4.2.2-5.4.2.4.
TEST_F(Hss, UeContextManagement) {
    auto r = send("POST",
                  "/nhss-uecm/v1/deregister-sn",
                  json{{"imsi", kImsi1}, {"deregReason", "EPS_TO_5GS_MOBILITY"}}.dump());
    EXPECT_EQ(r.status, 204) << r.body;
    r = send("POST",
             "/nhss-uecm/v1/deregister-sn",
             json{{"imsi", "999700000000199"}, {"deregReason", "EPS_TO_5GS_MOBILITY"}}.dump());
    EXPECT_EQ(r.status, 404) << r.body;
    EXPECT_EQ(cause_of(r), "USER_NOT_FOUND");

    // 5.4.2.3 step 2a: 200 with the previous IMEI when one was stored, 204 when none was.
    r = send("POST",
             "/nhss-uecm/v1/imei-update",
             json{{"imsi", kImsi1}, {"imei", "35100000000003"}}.dump());
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(json::parse(r.body)["previousImei"], "35100000000002") << r.body;
    r = send("POST",
             "/nhss-uecm/v1/imei-update",
             json{{"imsi", kImsi2}, {"imeisv", "3510000000000301"}}.dump());
    EXPECT_EQ(r.status, 204) << r.body;

    r = send("POST",
             "/nhss-uecm/v1/roaming-status-update",
             json{{"imsi", kImsi1}, {"plmnId", {{"mcc", "001"}, {"mnc", "01"}}}}.dump());
    EXPECT_EQ(r.status, 204) << r.body;
}

// TS 29.563 5.5.2.2.2 step 2e / Table 6.4.7.3-1: no event type can be monitored without an MME.
TEST_F(Hss, EventExposureRefusesMonitoringItCannotDo) {
    const std::string ue = "imsi-" + std::string(kImsi1);
    auto r =
        send("POST",
             "/nhss-ee/v1/" + ue + "/ee-subscriptions",
             json{{"callbackReference", "https://127.0.0.1:1/ee"},
                  {"monitoringConfigurations", {{"1", {{"eventType", "LOSS_OF_CONNECTIVITY"}}}}}}
                 .dump());
    EXPECT_EQ(r.status, 501) << r.body;
    EXPECT_EQ(cause_of(r), "UNSUPPORTED_MONITORING_EVENT_TYPE");
    EXPECT_EQ(json::parse(r.body)["failedMonitoringConfigs"]["1"]["failedCause"],
              "UNSUPPORTED_MONITORING_EVENT_TYPE")
        << r.body;
}

// TS 29.563 5.6.2.2-5.6.2.5.
TEST_F(Hss, ParameterProvisioning) {
    const std::string path = "/nhss-pp/v1/imsi-" + std::string(kImsi1) + "/pp-data-store/af-1";
    const json entry{{"referenceId", 7},
                     {"communicationCharacteristics", {{"maximumLatency", 30}}},
                     {"mtcProviderInformation", "mtc-provider-1"}};
    EXPECT_EQ(send("PUT", path, entry.dump()).status, 201);
    EXPECT_EQ(send("PUT", path, entry.dump()).status, 204);
    auto r = send("GET", path);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(json::parse(r.body)["referenceId"], 7);

    auto other = entry;
    other["mtcProviderInformation"] = "mtc-provider-2";
    r = send("PUT", path, other.dump());
    EXPECT_EQ(r.status, 403) << r.body;
    EXPECT_EQ(cause_of(r), "MTC_PROVIDER_NOT_ALLOWED");

    EXPECT_EQ(send("DELETE", path).status, 204);
    EXPECT_EQ(send("DELETE", path).status, 404);
}

// TS 23.632 4.5: the UDM finds the HSS through the NRF by its IMSI range or HSS Group ID.
TEST_F(Hss, RegistersItsHssInfoWithTheNrf) {
    const auto r =
        send("GET", "/nhss-sdm/v1/imsi-" + std::string(kImsi1) + "/ue-context-in-pgw-data");
    ASSERT_EQ(r.status, 200);
    http2::ClientRequest disc;
    disc.method = "GET";
    disc.url = std::string(nf_test::kTestNrfBase) +
               "/nnrf-disc/v1/nf-instances?target-nf-type=HSS&requester-nf-type=AF";
    const auto d = client_.send(disc);
    ASSERT_TRUE(d.has_value()) << d.error();
    ASSERT_EQ(d->status, 200) << d->body;
    const auto instances = json::parse(d->body).at("nfInstances");
    ASSERT_EQ(instances.size(), 1U) << d->body;
    EXPECT_EQ(instances[0]["hssInfo"]["groupId"], "hss-group-1") << d->body;
    EXPECT_EQ(instances[0]["hssInfo"]["imsiRanges"][0]["start"], "999700000000100") << d->body;
}

// ADR-0499: a request without a token is refused with WWW-Authenticate: Bearer.
TEST_F(Hss, RequestWithoutTokenIsRefused) {
    http2::Client bare = af_client();
    http2::ClientRequest req;
    req.method = "GET";
    req.url = std::string(kHss) + "/nhss-sdm/v1/imsi-" + kImsi1 + "/ue-context-in-pgw-data";
    const auto r = bare.send(req);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->status, 401) << r->body;
    EXPECT_NE(r->headers.find("www-authenticate"), r->headers.end());
}

} // namespace
