// ADR-0794. The CAPIF core function, PR 1, against a real capif process over TLS 1.3 HTTP/2 with
// Valkey:
//  - Onboard_API_Invoker (TS 29.222 5.5.2.2) on the onboarding listener (server-certificate TLS,
//    TS 29.222 10.2) with an OAuth 2.0 onboarding credential (TS 33.122 6.1): no credential 401
//    with a Bearer challenge, a credential for another audience 401, an unusable public key 400
//    MANDATORY_IE_INCORRECT naming the IE, unmet CAPIF_Ext1 onboarding criteria 403
//    ONBOARDING_CRI_NOT_MET, and a good request 201 with an absolute Location and a client
//    certificate whose subject CN is the API invoker ID;
//  - Update_API_Invoker_Details (5.5.2.5) and Offboard_API_Invoker (5.5.2.3) over mutual TLS with
//    that certificate: PUT 200, PATCH 200 (application/merge-patch+json; application/json 415),
//    another client's certificate 403, DELETE 204, then 404;
//  - Register_API_Provider (5.11.2.2) with a regSec credential: 201 with the domain and function
//    IDs, certificates and the regSec; a bad regSec 403; a function with an unusable key left out
//    with a failReason (5.11.2.2.2 c); Update_API_Provider (5.11.2.3) PUT and PATCH 200 with the
//    API management function's certificate and 403 with the AEF's; Deregister_API_Provider
//    (5.11.2.4) 204, then 404.
// PR 3 (Events and Security): an AEF subscribes to CAPIF events and receives Notify_Event for a
// publication, an onboarding, a revocation and an offboarding at a local HTTPS receiver; an API
// invoker obtains a security method and an access token whose signature and claims are checked;
// the AEF obtains the invoker's security information and revokes one API, after which the invoker
// gets the authorization revoked notification and no token for it.
// Needs Valkey (CAPIF_REDIS_URL, default config/capif.json) and scripts/gen-lab-pki.sh capif.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/jwt.hpp"

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <nlohmann/json.hpp>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <jwt-cpp/jwt.h>
#include <jwt-cpp/traits/nlohmann-json/traits.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kOnboard =
    "https://127.0.0.1:7827/api-invoker-management/v1/onboardedInvokers";
constexpr const char* kInvokers =
    "https://127.0.0.1:7826/api-invoker-management/v1/onboardedInvokers";
constexpr const char* kRegistrations =
    "https://127.0.0.1:7826/api-provider-management/v1/registrations";
constexpr const char* kPublished = "https://127.0.0.1:7826/published-apis/v1";
constexpr const char* kDiscover = "https://127.0.0.1:7826/service-apis/v1/allServiceAPIs";
constexpr const char* kEvents = "https://127.0.0.1:7826/capif-events/v1";
constexpr const char* kSecurity = "https://127.0.0.1:7826/capif-security/v1";
constexpr const char* kCcfId = "capif-ccf-lab";             // config/capif.json ccf_id
constexpr const char* kIss = "capif-lab-credential-issuer"; // its credential_issuers[0]

struct PkeyFree {
    void operator()(EVP_PKEY* k) const { EVP_PKEY_free(k); }
};
struct BioFree {
    void operator()(BIO* b) const { BIO_free(b); }
};
struct X509Free {
    void operator()(X509* c) const { X509_free(c); }
};

std::string bio_string(BIO* bio) {
    char* data = nullptr;
    const long len = BIO_get_mem_data(bio, &data);
    return {data, static_cast<std::size_t>(len)};
}

// A key pair of an API invoker or API provider function: its public key as the request carries it
// (PEM SubjectPublicKeyInfo) and its private key in a file, for a client to present the
// certificate the CCF issues for it.
struct KeyPair {
    std::unique_ptr<EVP_PKEY, PkeyFree> key{EVP_EC_gen("P-256")};
    std::filesystem::path dir;
    explicit KeyPair(const std::string& name) {
        dir = std::filesystem::temp_directory_path() /
              ("capif-it-" + std::to_string(::getpid()) + "-" + name);
        std::filesystem::create_directories(dir);
        std::FILE* f = std::fopen((dir / "key.pem").c_str(), "wb");
        PEM_write_PrivateKey(f, key.get(), nullptr, nullptr, 0, nullptr, nullptr);
        std::fclose(f);
    }
    ~KeyPair() { std::filesystem::remove_all(dir); }
    KeyPair(const KeyPair&) = delete;
    KeyPair& operator=(const KeyPair&) = delete;
    std::string public_pem() const {
        std::unique_ptr<BIO, BioFree> bio(BIO_new(BIO_s_mem()));
        PEM_write_bio_PUBKEY(bio.get(), key.get());
        return bio_string(bio.get());
    }
    // A client presenting `cert_pem` (issued by the CCF) with this key.
    http2::Client client(const std::string& cert_pem) const {
        std::ofstream(dir / "cert.pem") << cert_pem;
        return http2::Client(http2::TlsConfig{
            .cert_path = (dir / "cert.pem").string(),
            .key_path = (dir / "key.pem").string(),
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {},
        });
    }
};

std::string subject_cn(const std::string& pem) {
    std::unique_ptr<BIO, BioFree> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    std::unique_ptr<X509, X509Free> cert(PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr));
    if (!cert) {
        return {};
    }
    char buf[256] = {};
    X509_NAME_get_text_by_NID(X509_get_subject_name(cert.get()), NID_commonName, buf, sizeof(buf));
    return buf;
}

std::string credential(const std::string& aud = kCcfId) {
    sbi_core::jwt::Issuer issuer(CERTS_DIR "/capif-issuer/private.pem", kIss);
    return issuer.issue("capif-integration-test", aud, "", std::chrono::seconds(300)).token;
}

http2::ClientResponse send(http2::Client& c,
                           const std::string& method,
                           const std::string& url,
                           const std::string& body = {},
                           const std::string& content_type = "application/json",
                           const std::string& bearer = {}) {
    http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.body = body;
    if (!body.empty()) {
        req.headers.emplace("content-type", content_type);
    }
    if (!bearer.empty()) {
        req.headers.emplace("authorization", "Bearer " + bearer);
    }
    auto resp = c.send(req);
    EXPECT_TRUE(resp.has_value()) << method << " " << url;
    return resp.has_value() ? *resp : http2::ClientResponse{};
}

std::string header(const http2::ClientResponse& r, const std::string& name) {
    const auto it = r.headers.find(name);
    return it == r.headers.end() ? std::string{} : it->second;
}

json body_of(const http2::ClientResponse& r) {
    return json::parse(r.body, nullptr, false);
}

// The onboarding listener requests no client certificate; the client still has one configured
// (sbi_core::http2::Client requires it), which the server never asks for.
http2::Client onboarding_client() {
    return http2::Client(http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
        .verify = {},
    });
}

// A TLS 1.3 client with NO certificate: true when the listener on `port` completes the handshake
// and answers the HTTP/2 preface with its SETTINGS frame (as
// test_sbi_tls_client_cert_optional.cpp). In TLS 1.3 a server that requires a certificate refuses
// it after the client's handshake, so a refusal shows as a failed read.
bool certless_client_is_served(unsigned short port) {
    namespace ssl = boost::asio::ssl;
    boost::asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    ctx.load_verify_file(CERTS_DIR "/ca/ca.crt");
    ctx.set_verify_mode(ssl::verify_peer);
    ssl::stream<boost::asio::ip::tcp::socket> s(ioc, ctx);
    static constexpr std::array<unsigned char, 3> kAlpn{2, 'h', '2'};
    SSL_set_alpn_protos(s.native_handle(), kAlpn.data(), static_cast<unsigned>(kAlpn.size()));
    boost::system::error_code ec;
    s.lowest_layer().connect({boost::asio::ip::make_address("127.0.0.1"), port}, ec);
    if (!ec) {
        s.handshake(ssl::stream_base::client, ec);
    }
    if (ec) {
        return false;
    }
    std::string preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    preface.append(std::string_view("\x00\x00\x00\x04\x00\x00\x00\x00\x00", 9));
    boost::asio::write(s, boost::asio::buffer(preface), ec);
    std::array<unsigned char, 9> frame{};
    if (!ec) {
        boost::asio::read(s, boost::asio::buffer(frame), ec);
    }
    return !ec && frame[3] == 0x4;
}

json onboarding_request(const KeyPair& kp) {
    return json{{"onboardingInformation", {{"apiInvokerPublicKey", kp.public_pem()}}},
                {"notificationDestination", "https://invoker.example/notify"},
                {"apiInvokerInformation", "integration test"},
                {"supportedFeatures", "24"}};
}

class CapifCcf : public ::testing::Test {
protected:
    nf_test::SpawnedProcess capif_{CAPIF_PATH};
    http2::Client onboarding_ = onboarding_client();

    void SetUp() override {
        ASSERT_GT(capif_.pid(), 0) << "failed to fork capif";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7826)) << "capif not listening on 7826";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7827)) << "capif not listening on 7827";
    }
};

} // namespace

// TS 29.222 10.2: onboarding is served with server-certificate TLS only (the API invoker has no
// certificate yet); every other CAPIF API requires a client certificate.
TEST_F(CapifCcf, OnlyTheOnboardingListenerServesAClientWithoutACertificate) {
    EXPECT_TRUE(certless_client_is_served(7827));
    EXPECT_FALSE(certless_client_is_served(7826));
}

TEST_F(CapifCcf, OnboardingWithoutACredentialIsChallenged) {
    KeyPair kp("nocred");
    const auto r = send(onboarding_, "POST", kOnboard, onboarding_request(kp).dump());
    EXPECT_EQ(r.status, 401) << r.body;
    EXPECT_EQ(header(r, "www-authenticate").rfind("Bearer realm=", 0), 0U)
        << header(r, "www-authenticate");
}

TEST_F(CapifCcf, OnboardingWithACredentialForAnotherAudienceIsRefused) {
    KeyPair kp("aud");
    const auto r = send(onboarding_,
                        "POST",
                        kOnboard,
                        onboarding_request(kp).dump(),
                        "application/json",
                        credential("another-ccf"));
    EXPECT_EQ(r.status, 401) << r.body;
    EXPECT_NE(header(r, "www-authenticate").find("invalid_token"), std::string::npos);
}

TEST_F(CapifCcf, AnUnusablePublicKeyIsMandatoryIeIncorrect) {
    auto req = json{{"onboardingInformation", {{"apiInvokerPublicKey", "not a key"}}},
                    {"notificationDestination", "https://invoker.example/notify"},
                    {"supportedFeatures", "0"}};
    const auto r =
        send(onboarding_, "POST", kOnboard, req.dump(), "application/json", credential());
    ASSERT_EQ(r.status, 400) << r.body;
    const auto p = body_of(r);
    EXPECT_EQ(p.value("cause", ""), "MANDATORY_IE_INCORRECT");
    ASSERT_TRUE(p.contains("invalidParams")) << r.body;
    EXPECT_EQ(p["invalidParams"][0].value("param", ""),
              "/onboardingInformation/apiInvokerPublicKey");
}

TEST_F(CapifCcf, UnmetOnboardingCriteriaAreRefusedWithCapifExt1) {
    KeyPair kp("criteria");
    auto req = onboarding_request(kp);
    // config/capif.json supports PKI and OAUTH, not PSK.
    req["onboardingInformation"]["onboardingCriteria"] = json::array({{{"secMethods", {"PSK"}}}});
    const auto r =
        send(onboarding_, "POST", kOnboard, req.dump(), "application/json", credential());
    EXPECT_EQ(r.status, 403) << r.body;
    EXPECT_EQ(body_of(r).value("cause", ""), "ONBOARDING_CRI_NOT_MET");
}

TEST_F(CapifCcf, OnboardUpdateAndOffboardAnApiInvoker) {
    KeyPair kp("invoker");
    const auto created = send(onboarding_,
                              "POST",
                              kOnboard,
                              onboarding_request(kp).dump(),
                              "application/json",
                              credential());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto inv = body_of(created);
    const auto id = inv.value("apiInvokerId", "");
    ASSERT_FALSE(id.empty()) << created.body;
    EXPECT_EQ(header(created, "location"), std::string(kInvokers) + "/" + id);
    EXPECT_EQ(inv.value("supportedFeatures", ""), "24");
    const auto cert = inv["onboardingInformation"].value("apiInvokerCertificate", "");
    EXPECT_EQ(subject_cn(cert), id);

    auto mtls = kp.client(cert);
    const std::string url = std::string(kInvokers) + "/" + id;

    auto put_body = inv;
    put_body["apiInvokerInformation"] = "updated by PUT";
    const auto put = send(mtls, "PUT", url, put_body.dump());
    EXPECT_EQ(put.status, 200) << put.body;
    EXPECT_EQ(body_of(put).value("apiInvokerInformation", ""), "updated by PUT");

    const auto patch_json = send(mtls, "PATCH", url, R"({"apiInvokerInformation":"x"})");
    EXPECT_EQ(patch_json.status, 415) << patch_json.body;
    const auto patch = send(mtls,
                            "PATCH",
                            url,
                            R"({"apiInvokerInformation":"updated by PATCH"})",
                            "application/merge-patch+json");
    EXPECT_EQ(patch.status, 200) << patch.body;
    EXPECT_EQ(body_of(patch).value("apiInvokerInformation", ""), "updated by PATCH");

    // Another API invoker's certificate does not own this resource.
    KeyPair other("other");
    const auto other_created = send(onboarding_,
                                    "POST",
                                    kOnboard,
                                    onboarding_request(other).dump(),
                                    "application/json",
                                    credential());
    ASSERT_EQ(other_created.status, 201) << other_created.body;
    const auto other_inv = body_of(other_created);
    auto other_mtls =
        other.client(other_inv["onboardingInformation"].value("apiInvokerCertificate", ""));
    EXPECT_EQ(send(other_mtls, "DELETE", url).status, 403);

    EXPECT_EQ(send(mtls, "DELETE", url).status, 204);
    EXPECT_EQ(send(mtls, "DELETE", url).status, 404);
    EXPECT_EQ(send(other_mtls,
                   "DELETE",
                   std::string(kInvokers) + "/" + other_inv.value("apiInvokerId", ""))
                  .status,
              204);
}

TEST_F(CapifCcf, RegisterUpdateAndDeregisterAnApiProviderDomain) {
    KeyPair amf("prov-amf");
    KeyPair aef("prov-aef");
    // A provider-side client for the registration itself: the lab NF certificate, which the
    // mutual-TLS listener's trust bundle (lab root + CCF CA) accepts.
    auto apf_bootstrap = onboarding_client();
    const json req{
        {"regSec", credential()},
        {"apiProvFuncs",
         json::array(
             {{{"regInfo", {{"apiProvPubKey", amf.public_pem()}}}, {"apiProvFuncRole", "AMF"}},
              {{"regInfo", {{"apiProvPubKey", aef.public_pem()}}}, {"apiProvFuncRole", "AEF"}},
              {{"regInfo", {{"apiProvPubKey", "not a key"}}}, {"apiProvFuncRole", "APF"}}})},
        {"apiProvDomInfo", "integration test domain"},
        {"suppFeat", "1"}};

    auto bad = req;
    bad["regSec"] = "not a credential";
    EXPECT_EQ(send(apf_bootstrap, "POST", kRegistrations, bad.dump()).status, 403);

    const auto created = send(apf_bootstrap, "POST", kRegistrations, req.dump());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto dom = body_of(created);
    const auto dom_id = dom.value("apiProvDomId", "");
    ASSERT_FALSE(dom_id.empty());
    EXPECT_EQ(header(created, "location"), std::string(kRegistrations) + "/" + dom_id);
    EXPECT_EQ(dom.value("regSec", ""), req["regSec"].get<std::string>());
    EXPECT_EQ(dom.value("suppFeat", ""), "1");
    // TS 29.222 5.11.2.2.2 c: the APF with an unusable key is left out and reported.
    ASSERT_EQ(dom["apiProvFuncs"].size(), 2U) << created.body;
    EXPECT_NE(dom.value("failReason", "").find("apiProvFuncs/2"), std::string::npos)
        << created.body;

    std::string amf_cert, aef_cert;
    for (const auto& f : dom["apiProvFuncs"]) {
        const auto cert = f["regInfo"].value("apiProvCert", "");
        EXPECT_EQ(subject_cn(cert), f.value("apiProvFuncId", ""));
        (f.value("apiProvFuncRole", "") == "AMF" ? amf_cert : aef_cert) = cert;
    }
    auto amf_client = amf.client(amf_cert);
    auto aef_client = aef.client(aef_cert);
    const std::string url = std::string(kRegistrations) + "/" + dom_id;

    auto put_body = dom;
    put_body.erase("failReason");
    put_body["apiProvDomInfo"] = "updated by PUT";
    EXPECT_EQ(send(aef_client, "PUT", url, put_body.dump()).status, 403);
    const auto put = send(amf_client, "PUT", url, put_body.dump());
    EXPECT_EQ(put.status, 200) << put.body;
    EXPECT_EQ(body_of(put).value("apiProvDomInfo", ""), "updated by PUT");
    // Unchanged keys keep their certificates and identities.
    EXPECT_EQ(body_of(put)["apiProvFuncs"], dom["apiProvFuncs"]);

    const auto patch = send(amf_client,
                            "PATCH",
                            url,
                            R"({"apiProvDomInfo":"updated by PATCH"})",
                            "application/merge-patch+json");
    EXPECT_EQ(patch.status, 200) << patch.body;
    EXPECT_EQ(body_of(patch).value("apiProvDomInfo", ""), "updated by PATCH");

    EXPECT_EQ(send(aef_client, "DELETE", url).status, 403);
    EXPECT_EQ(send(amf_client, "DELETE", url).status, 204);
    EXPECT_EQ(send(amf_client, "DELETE", url).status, 404);
}

// ADR-0794 PR 2: TS 23.222 8.3-8.7 -- an APF publishes, retrieves, updates and unpublishes a
// service API; an onboarded API invoker discovers it and is allowed it in its "apiList"; the APIs
// go with their provider domain's deregistration (E4).
TEST_F(CapifCcf, PublishDiscoverAndOnboardAgainstPublishedServiceApis) {
    KeyPair amf("pub-amf");
    KeyPair apf("pub-apf");
    KeyPair aef("pub-aef");
    auto bootstrap = onboarding_client();
    const json reg{
        {"regSec", credential()},
        {"apiProvFuncs",
         json::array(
             {{{"regInfo", {{"apiProvPubKey", amf.public_pem()}}}, {"apiProvFuncRole", "AMF"}},
              {{"regInfo", {{"apiProvPubKey", apf.public_pem()}}}, {"apiProvFuncRole", "APF"}},
              {{"regInfo", {{"apiProvPubKey", aef.public_pem()}}}, {"apiProvFuncRole", "AEF"}}})}};
    const auto created = send(bootstrap, "POST", kRegistrations, reg.dump());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto dom = body_of(created);
    std::string amf_cert, apf_cert, apf_id, aef_id;
    for (const auto& f : dom["apiProvFuncs"]) {
        const auto role = f.value("apiProvFuncRole", "");
        if (role == "AMF") {
            amf_cert = f["regInfo"].value("apiProvCert", "");
        } else if (role == "APF") {
            apf_cert = f["regInfo"].value("apiProvCert", "");
            apf_id = f.value("apiProvFuncId", "");
        } else {
            aef_id = f.value("apiProvFuncId", "");
        }
    }
    ASSERT_FALSE(apf_id.empty() || aef_id.empty()) << created.body;
    auto apf_client = apf.client(apf_cert);
    auto amf_client = amf.client(amf_cert);
    const std::string coll = std::string(kPublished) + "/" + apf_id + "/service-apis";
    // Unique per run, so that APIs another run left in Valkey never match by name.
    const std::string api_name = "nnef-pfdmanagement-" + apf_id;

    const json api{
        {"apiName", api_name},
        {"aefProfiles",
         json::array({{{"aefId", aef_id},
                       {"versions",
                        json::array({{{"apiVersion", "v1"},
                                      {"resources",
                                       json::array({{{"resourceName", "PFD transactions"},
                                                     {"commType", "REQUEST_RESPONSE"},
                                                     {"uri", "/{scsAsId}/transactions"}}})}}})},
                       {"protocol", "HTTP_2"},
                       {"dataFormat", "JSON"},
                       {"domainName", "nef.example"}}})},
        {"shareableInfo", {{"isShareable", false}}},
        {"serviceAPICategory", "pfd"}};

    // Only the APF named in the path may publish (E1), and only for an AEF of its domain.
    EXPECT_EQ(send(amf_client, "POST", coll, api.dump()).status, 403);
    auto foreign_aef = api;
    foreign_aef["aefProfiles"][0]["aefId"] = "AEF-not-registered";
    EXPECT_EQ(send(apf_client, "POST", coll, foreign_aef.dump()).status, 400);

    const auto pub = send(apf_client, "POST", coll, api.dump());
    ASSERT_EQ(pub.status, 201) << pub.body;
    const auto published = body_of(pub);
    const auto api_id = published.value("apiId", "");
    ASSERT_FALSE(api_id.empty()) << pub.body;
    const std::string url = coll + "/" + api_id;
    EXPECT_EQ(header(pub, "location"), url);

    const auto all = send(apf_client, "GET", coll);
    ASSERT_EQ(all.status, 200) << all.body;
    EXPECT_EQ(body_of(all).size(), 1U);
    EXPECT_EQ(send(apf_client, "GET", url).status, 200);
    EXPECT_EQ(send(apf_client, "GET", coll + "/unknown").status, 404);

    auto put_body = published;
    put_body["description"] = "updated by PUT";
    const auto put = send(apf_client, "PUT", url, put_body.dump());
    EXPECT_EQ(put.status, 200) << put.body;
    EXPECT_EQ(body_of(put).value("description", ""), "updated by PUT");
    EXPECT_EQ(send(apf_client, "PATCH", url, R"({"description":"x"})").status, 415);
    const auto patch = send(apf_client,
                            "PATCH",
                            url,
                            R"({"description":"updated by PATCH","apiName":"renamed"})",
                            "application/merge-patch+json");
    EXPECT_EQ(patch.status, 200) << patch.body;
    EXPECT_EQ(body_of(patch).value("description", ""), "updated by PATCH");
    EXPECT_EQ(body_of(patch).value("apiId", ""), api_id);
    // "apiName" is not a ServiceAPIDescriptionPatch member, so the PATCH does not apply it.
    EXPECT_EQ(body_of(patch).value("apiName", ""), api_name);

    // An API invoker that asks for the published API and an unpublished one (CAPIF_Ext1).
    KeyPair kp("discoverer");
    auto onboard = onboarding_request(kp);
    onboard["supportedFeatures"] = "20"; // CAPIF_Ext1 (feature 6) of table 8.4.6-1 only
    onboard["apiList"] = {{"serviceAPIDescriptions",
                           json::array({{{"apiName", api_name}}, {{"apiName", "not-published"}}})}};
    const auto onboarded =
        send(onboarding_, "POST", kOnboard, onboard.dump(), "application/json", credential());
    ASSERT_EQ(onboarded.status, 201) << onboarded.body;
    const auto inv = body_of(onboarded);
    const auto inv_id = inv.value("apiInvokerId", "");
    ASSERT_TRUE(inv.contains("apiList")) << onboarded.body;
    ASSERT_EQ(inv["apiList"]["serviceAPIDescriptions"].size(), 1U) << onboarded.body;
    EXPECT_EQ(inv["apiList"]["serviceAPIDescriptions"][0].value("apiId", ""), api_id);
    EXPECT_FALSE(inv["apiList"]["serviceAPIDescriptions"][0].contains("shareableInfo"));
    ASSERT_TRUE(inv.contains("failureReasons")) << onboarded.body;
    ASSERT_EQ(inv["failureReasons"].size(), 1U) << onboarded.body;
    EXPECT_EQ(inv["failureReasons"][0]["apiName"], json::array({"not-published"}));
    EXPECT_EQ(inv["failureReasons"][0].value("failureCode", ""), "UNSPECIFIED");

    auto inv_client = kp.client(inv["onboardingInformation"].value("apiInvokerCertificate", ""));
    const std::string disc = std::string(kDiscover) + "?api-invoker-id=" + inv_id;
    EXPECT_EQ(send(inv_client, "GET", std::string(kDiscover)).status, 400);
    EXPECT_EQ(send(apf_client, "GET", disc).status, 403); // not the invoker's certificate
    const auto found = send(inv_client, "GET", disc + "&api-name=" + api_name + "&protocol=HTTP_2");
    ASSERT_EQ(found.status, 200) << found.body;
    const auto apis = body_of(found)["serviceAPIDescriptions"];
    ASSERT_EQ(apis.size(), 1U) << found.body;
    EXPECT_EQ(apis[0].value("apiId", ""), api_id);
    EXPECT_FALSE(apis[0].contains("shareableInfo"));
    const auto none = send(inv_client, "GET", disc + "&api-version=v9");
    ASSERT_EQ(none.status, 200) << none.body;
    EXPECT_FALSE(body_of(none).contains("serviceAPIDescriptions")) << none.body;
    // MultiStepDiscovery (feature 6): api-ids alone, and no other filter beside it (NOTE 3).
    const auto by_id = send(inv_client, "GET", disc + "&supported-features=20&api-ids=" + api_id);
    ASSERT_EQ(by_id.status, 200) << by_id.body;
    EXPECT_EQ(body_of(by_id)["serviceAPIDescriptions"].size(), 1U);
    EXPECT_EQ(body_of(by_id).value("suppFeat", ""), "20");
    // NOTE 3, and api-supported-features without api-name: 400 OPTIONAL_QUERY_PARAM_INCORRECT
    // (TS 29.500 table 5.2.7.2-1; user decision, ADR-0794 PR 2).
    for (const std::string& q : {disc + "&supported-features=20&api-ids=" + api_id + "&api-cat=pfd",
                                 disc + "&supported-features=1&api-supported-features=1"}) {
        const auto bad = send(inv_client, "GET", q);
        EXPECT_EQ(bad.status, 400) << q;
        EXPECT_EQ(body_of(bad).value("cause", ""), "OPTIONAL_QUERY_PARAM_INCORRECT") << bad.body;
    }

    // Unpublish, then publish again and deregister the domain: the API goes with it (E4).
    EXPECT_EQ(send(amf_client, "DELETE", url).status, 403);
    EXPECT_EQ(send(apf_client, "DELETE", url).status, 204);
    EXPECT_EQ(send(apf_client, "GET", url).status, 404);
    const auto again = send(apf_client, "POST", coll, api.dump());
    ASSERT_EQ(again.status, 201) << again.body;
    EXPECT_EQ(send(amf_client,
                   "DELETE",
                   std::string(kRegistrations) + "/" + dom.value("apiProvDomId", ""))
                  .status,
              204);
    const auto after = send(inv_client, "GET", disc + "&api-name=" + api_name);
    ASSERT_EQ(after.status, 200) << after.body;
    EXPECT_FALSE(body_of(after).contains("serviceAPIDescriptions")) << after.body;
    EXPECT_EQ(send(inv_client, "DELETE", std::string(kInvokers) + "/" + inv_id).status, 204);
}

namespace {

// The notification receiver of PR 3: an HTTPS (HTTP/2, mutual TLS against the lab CA, which
// signed the CCF's own certificate) server that records every POST and answers 204.
class Receiver {
public:
    explicit Receiver(unsigned short port)
        : server_(ioc_,
                  "127.0.0.1",
                  port,
                  http2::TlsConfig{
                      .cert_path = CERTS_DIR "/hello-nf/cert.pem",
                      .key_path = CERTS_DIR "/hello-nf/key.pem",
                      .ca_path = CERTS_DIR "/ca/ca.crt",
                      .verify = {},
                  }) {
        for (const char* path : {"/notify", "/sec"}) {
            server_.add_route(
                "POST",
                path,
                [this, path](const http2::Request& req) {
                    const std::lock_guard lock(mu_);
                    got_.push_back({path, json::parse(req.body, nullptr, false)});
                    http2::Response r;
                    r.status = 204;
                    return r;
                },
                http2::RouteAuth::None);
        }
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Receiver() {
        ioc_.stop();
        thread_.join();
    }
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;

    // The first body POSTed to `path` that satisfies `pred`, waiting up to 10 s.
    std::optional<json> wait_for(const std::string& path,
                                 const std::function<bool(const json&)>& pred) {
        for (int i = 0; i < 100; ++i) {
            {
                const std::lock_guard lock(mu_);
                for (const auto& [p, b] : got_) {
                    if (p == path && pred(b)) {
                        std::optional<json> found;
                        found.emplace(b);
                        return found;
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return std::nullopt;
    }

private:
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
    std::mutex mu_;
    std::vector<std::pair<std::string, json>> got_;
};

// A notification of `event` for the subscription `sub_id` (a subscription that an aborted run left
// in Valkey may notify the same receiver).
bool is_event(const json& n, const std::string& event, const std::string& sub_id) {
    return n.is_object() && n.value("events", "") == event &&
           n.value("subscriptionId", "") == sub_id;
}

} // namespace

// ADR-0794 PR 3: TS 23.222 8.8, 8.10, 8.11, 8.23.3 -- CAPIF events and the CAPIF_Security_API.
TEST_F(CapifCcf, EventsSecurityMethodTokenAndRevocation) {
    Receiver receiver(17830);
    KeyPair amf("ev-amf");
    KeyPair apf("ev-apf");
    KeyPair aef("ev-aef");
    KeyPair inv("ev-inv");
    auto bootstrap = onboarding_client();
    const json reg{
        {"regSec", credential()},
        {"apiProvFuncs",
         json::array(
             {{{"regInfo", {{"apiProvPubKey", amf.public_pem()}}}, {"apiProvFuncRole", "AMF"}},
              {{"regInfo", {{"apiProvPubKey", apf.public_pem()}}}, {"apiProvFuncRole", "APF"}},
              {{"regInfo", {{"apiProvPubKey", aef.public_pem()}}}, {"apiProvFuncRole", "AEF"}}})}};
    const auto created = send(bootstrap, "POST", kRegistrations, reg.dump());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto dom = body_of(created);
    std::string amf_cert, apf_cert, aef_cert, apf_id, aef_id;
    for (const auto& f : dom["apiProvFuncs"]) {
        const auto role = f.value("apiProvFuncRole", "");
        const auto cert = f["regInfo"].value("apiProvCert", "");
        if (role == "AMF") {
            amf_cert = cert;
        } else if (role == "APF") {
            apf_cert = cert;
            apf_id = f.value("apiProvFuncId", "");
        } else {
            aef_cert = cert;
            aef_id = f.value("apiProvFuncId", "");
        }
    }
    ASSERT_FALSE(apf_id.empty() || aef_id.empty()) << created.body;
    auto amf_client = amf.client(amf_cert);
    auto apf_client = apf.client(apf_cert);
    auto aef_client = aef.client(aef_cert);

    // ---- Subscribe_Event (5.4.2.2): the AEF, with Enhanced_event_report.
    const std::string subs = std::string(kEvents) + "/" + aef_id + "/subscriptions";
    const json sub{{"events",
                    {"SERVICE_API_AVAILABLE",
                     "API_INVOKER_ONBOARDED",
                     "API_INVOKER_AUTHORIZATION_REVOKED",
                     "API_INVOKER_OFFBOARDED"}},
                   {"notificationDestination", "https://127.0.0.1:17830/notify"},
                   {"supportedFeatures", "4"}};
    // F2: only the subscriber itself.
    EXPECT_EQ(send(amf_client, "POST", subs, sub.dump()).status, 403);
    auto count_event = sub;
    count_event["events"].push_back("SERVICE_API_ONBOARDED_BY_API_INVOKERS_COUNT");
    EXPECT_EQ(send(aef_client, "POST", subs, count_event.dump()).status, 400);
    auto cleartext = sub;
    cleartext["notificationDestination"] = "http://127.0.0.1:17830/notify";
    EXPECT_EQ(send(aef_client, "POST", subs, cleartext.dump()).status, 400);
    auto no_features = sub;
    no_features.erase("supportedFeatures");
    const auto nf = send(aef_client, "POST", subs, no_features.dump());
    EXPECT_EQ(nf.status, 400);
    EXPECT_EQ(body_of(nf).value("cause", ""), "MANDATORY_IE_MISSING") << nf.body;

    const auto sc = send(aef_client, "POST", subs, sub.dump());
    ASSERT_EQ(sc.status, 201) << sc.body;
    const auto sub_url = header(sc, "location");
    EXPECT_EQ(sub_url.rfind(subs + "/", 0), 0U) << sub_url;
    const auto sub_id = sub_url.substr(sub_url.rfind('/') + 1);
    EXPECT_EQ(body_of(sc).value("supportedFeatures", ""), "4");

    // ---- SERVICE_API_AVAILABLE on publication.
    const std::string api_name = "nnef-pfdmanagement-" + apf_id;
    const json api{
        {"apiName", api_name},
        {"aefProfiles",
         json::array({{{"aefId", aef_id},
                       {"versions",
                        json::array({{{"apiVersion", "v1"},
                                      {"resources",
                                       json::array({{{"resourceName", "PFD transactions"},
                                                     {"commType", "REQUEST_RESPONSE"},
                                                     {"uri", "/{scsAsId}/transactions"}}})}}})},
                       {"protocol", "HTTP_2"},
                       {"dataFormat", "JSON"},
                       {"securityMethods", {"OAUTH", "PKI"}}}})}};
    const auto pub = send(
        apf_client, "POST", std::string(kPublished) + "/" + apf_id + "/service-apis", api.dump());
    ASSERT_EQ(pub.status, 201) << pub.body;
    const auto api_id = body_of(pub).value("apiId", "");
    const auto available = receiver.wait_for("/notify", [&](const json& n) {
        return is_event(n, "SERVICE_API_AVAILABLE", sub_id) &&
               n.value("eventDetail", json::object()).value("apiIds", json::array()) ==
                   json::array({api_id});
    });
    ASSERT_TRUE(available) << "no SERVICE_API_AVAILABLE for " << api_id;

    // ---- API_INVOKER_ONBOARDED, with the API allowed.
    auto onboard = onboarding_request(inv);
    onboard["apiList"] = {{"serviceAPIDescriptions", {{{"apiName", api_name}, {"apiId", api_id}}}}};
    const auto on =
        send(onboarding_, "POST", kOnboard, onboard.dump(), "application/json", credential());
    ASSERT_EQ(on.status, 201) << on.body;
    const auto inv_id = body_of(on).value("apiInvokerId", "");
    auto inv_client =
        inv.client(body_of(on)["onboardingInformation"].value("apiInvokerCertificate", ""));
    EXPECT_TRUE(receiver.wait_for(
        "/notify",
        [&](const json& n) {
            return is_event(n, "API_INVOKER_ONBOARDED", sub_id) &&
                   n["eventDetail"].value("apiInvokerIds", json::array()) == json::array({inv_id});
        }))
        << "no API_INVOKER_ONBOARDED for " << inv_id;

    // ---- Obtain_Security_Method (5.6.2.2).
    const std::string ctx_url = std::string(kSecurity) + "/trustedInvokers/" + inv_id;
    const json sec{{"securityInfo", {{{"aefId", aef_id}, {"prefSecurityMethods", {"OAUTH"}}}}},
                   {"notificationDestination", "https://127.0.0.1:17830/sec"},
                   {"supportedFeatures", "4"}};
    EXPECT_EQ(send(aef_client, "PUT", ctx_url, sec.dump()).status, 403);
    const auto put = send(inv_client, "PUT", ctx_url, sec.dump());
    ASSERT_EQ(put.status, 201) << put.body;
    EXPECT_EQ(header(put, "location"), ctx_url);
    EXPECT_EQ(body_of(put)["securityInfo"][0].value("selSecurityMethod", ""), "OAUTH") << put.body;
    EXPECT_EQ(send(inv_client, "PUT", ctx_url, sec.dump()).status, 403); // exists: use update
    EXPECT_EQ(send(inv_client, "POST", ctx_url + "/update", sec.dump()).status, 200);

    // ---- Obtain_Authorization (5.6.2.3): the token endpoint.
    const std::string token_url = std::string(kSecurity) + "/securities/" + inv_id + "/token";
    const std::string form = "grant_type=client_credentials&client_id=" + inv_id;
    const auto tok = send(inv_client, "POST", token_url, form, "application/x-www-form-urlencoded");
    ASSERT_EQ(tok.status, 200) << tok.body;
    const auto rsp = body_of(tok);
    const std::string want_scope = "3gpp#" + aef_id + ":" + api_name;
    EXPECT_EQ(rsp.value("token_type", ""), "Bearer");
    EXPECT_EQ(rsp.value("scope", ""), want_scope);
    EXPECT_EQ(header(tok, "cache-control"), "no-store");
    {
        std::ifstream in(CERTS_DIR "/capif-token/public.pem");
        const std::string pub_key((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
        using Traits = jwt::traits::nlohmann_json;
        const auto decoded = jwt::decode<Traits>(rsp.value("access_token", ""));
        EXPECT_NO_THROW(jwt::verify<Traits>()
                            .allow_algorithm(jwt::algorithm::es256(pub_key, "", "", ""))
                            .verify(decoded));
        const auto claims = json::parse(decoded.get_payload());
        EXPECT_EQ(claims.value("iss", ""), inv_id);
        EXPECT_EQ(claims.value("client_id", ""), inv_id);
        EXPECT_EQ(claims.value("scope", ""), want_scope);
    }
    const auto bad_grant = send(inv_client,
                                "POST",
                                token_url,
                                "grant_type=authorization_code&client_id=" + inv_id,
                                "application/x-www-form-urlencoded");
    EXPECT_EQ(bad_grant.status, 400);
    EXPECT_EQ(body_of(bad_grant).value("error", ""), "unsupported_grant_type");
    const auto wide = send(inv_client,
                           "POST",
                           token_url,
                           form + "&scope=3gpp%23" + aef_id + "%3Aanother-api",
                           "application/x-www-form-urlencoded");
    EXPECT_EQ(wide.status, 400);
    EXPECT_EQ(body_of(wide).value("error", ""), "invalid_scope");
    const auto not_me =
        send(aef_client, "POST", token_url, form, "application/x-www-form-urlencoded");
    EXPECT_EQ(not_me.status, 401);
    EXPECT_EQ(body_of(not_me).value("error", ""), "invalid_client");

    // ---- Obtain_API_Invoker_Info (5.6.2.4): the AEF only.
    EXPECT_EQ(send(apf_client, "GET", ctx_url).status, 403);
    const auto info =
        send(aef_client, "GET", ctx_url + "?authenticationInfo=true&authorizationInfo=true");
    ASSERT_EQ(info.status, 200) << info.body;
    const auto entry = body_of(info)["securityInfo"][0];
    EXPECT_EQ(entry.value("authorizationInfo", ""), want_scope);
    EXPECT_EQ(entry.value("authenticationInfo", "").rfind("-----BEGIN CERTIFICATE-----", 0), 0U);

    // ---- Revoke_Authorization (5.6.2.5) for the API.
    const json revoke{{"apiInvokerId", inv_id}, {"apiIds", {api_id}}, {"cause", "OVERLIMIT_USAGE"}};
    EXPECT_EQ(send(apf_client, "POST", ctx_url + "/delete", revoke.dump()).status, 403);
    EXPECT_EQ(send(aef_client, "POST", ctx_url + "/delete", revoke.dump()).status, 204);
    const auto revoked = receiver.wait_for("/sec", [&](const json& n) {
        return n.is_object() && n.value("apiInvokerId", "") == inv_id;
    });
    ASSERT_TRUE(revoked) << "no authorization revoked notification";
    EXPECT_EQ(*revoked,
              (json{{"apiInvokerId", inv_id},
                    {"aefId", aef_id},
                    {"apiIds", {api_id}},
                    {"cause", "OVERLIMIT_USAGE"}}));
    EXPECT_TRUE(receiver.wait_for("/notify", [&](const json& n) {
        return is_event(n, "API_INVOKER_AUTHORIZATION_REVOKED", sub_id);
    }));
    const auto after =
        send(inv_client, "POST", token_url, form, "application/x-www-form-urlencoded");
    EXPECT_EQ(after.status, 400);
    EXPECT_EQ(body_of(after).value("error", ""), "invalid_scope");

    // ---- Update_Event_Subscription (5.4.2.5) and API_INVOKER_OFFBOARDED.
    auto upd = sub;
    upd["events"].push_back("API_INVOKER_UPDATED");
    const auto sput = send(aef_client, "PUT", sub_url, upd.dump());
    EXPECT_EQ(sput.status, 200) << sput.body;
    const auto spatch = send(aef_client,
                             "PATCH",
                             sub_url,
                             R"({"events": ["API_INVOKER_OFFBOARDED"]})",
                             "application/merge-patch+json");
    EXPECT_EQ(spatch.status, 200) << spatch.body;
    EXPECT_EQ(body_of(spatch)["events"], json::array({"API_INVOKER_OFFBOARDED"}));
    EXPECT_EQ(send(inv_client, "DELETE", std::string(kInvokers) + "/" + inv_id).status, 204);
    EXPECT_TRUE(receiver.wait_for("/notify", [&](const json& n) {
        return is_event(n, "API_INVOKER_OFFBOARDED", sub_id) &&
               n["eventDetail"].value("apiInvokerIds", json::array()) == json::array({inv_id});
    }));

    // ---- Unsubscribe_Event (5.4.2.3), then the domain goes.
    EXPECT_EQ(send(amf_client, "DELETE", sub_url).status, 403);
    EXPECT_EQ(send(aef_client, "DELETE", sub_url).status, 204);
    EXPECT_EQ(send(aef_client, "DELETE", sub_url).status, 404);
    EXPECT_EQ(send(amf_client,
                   "DELETE",
                   std::string(kRegistrations) + "/" + dom.value("apiProvDomId", ""))
                  .status,
              204);
}
