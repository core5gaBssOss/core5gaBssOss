// ADR-0794. CAPIF core function, PR 1: the generated DTOs of
// specs/5G_APIs-REL-19/TS29222_CAPIF_API_Provider_Management_API.yaml and
// TS29222_CAPIF_API_Invoker_Management_API.yaml (round trips with the YAML's attribute names and
// required members), SupportedFeatures negotiation (TS 29.571 5.2.2, TS 29.222 tables 8.4.6-1 and
// 8.9.6-1), the CAPIF_Ext1 onboarding criteria check, and the certificate issuer (TS 33.122 6.1).
// PR 2: the DTOs of TS29222_CAPIF_Publish_Service_API.yaml and
// TS29222_CAPIF_Discover_Service_API.yaml, the GetPubServAPIs filters (TS 29.222
// table 8.1.2.2.3.1-1) and the invoker's allowed apiList.

#include <nlohmann/json.hpp>
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>

#include "TS29222_CAPIF_API_Invoker_Management_API.hpp"
#include "TS29222_CAPIF_API_Provider_Management_API.hpp"
#include "TS29222_CAPIF_Discover_Service_API.hpp"
// The Publish Service and Security APIs reference each other, so sbi-codegen emits them as one
// group header since PR 3 generates the Security API.
#include "TS29222_CAPIF_Publish_Service_API_grp.hpp"
#include "capif_logic.hpp"
#include "cert_issuer.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

// ---- DTOs ------------------------------------------------------------------------------------

TEST(CapifDtos, ApiProviderEnrolmentDetailsRoundTripsWithTheYamlNames) {
    const auto in = json::parse(R"({
      "apiProvDomId": "dom-1",
      "regSec": "token",
      "apiProvFuncs": [{
        "apiProvFuncId": "AEF-1",
        "regInfo": {"apiProvPubKey": "key", "apiProvCert": "cert"},
        "apiProvFuncRole": "AEF",
        "apiProvFuncInfo": "aef"
      }],
      "apiProvDomInfo": "domain",
      "suppFeat": "1",
      "failReason": "none",
      "apiProvName": "provider"
    })");
    const auto d = in.get<sbi_gen::APIProviderEnrolmentDetails>();
    EXPECT_EQ(d.regSec, "token");
    ASSERT_TRUE(d.apiProvFuncs.has_value());
    EXPECT_EQ(d.apiProvFuncs->at(0).apiProvFuncRole.value, sbi_gen::ApiProviderFuncRole::AEF);
    EXPECT_EQ(json(d), in);
}

TEST(CapifDtos, ApiProviderEnrolmentDetailsRequiresRegSec) {
    EXPECT_THROW(
        json::parse(R"({"apiProvDomInfo": "x"})").get<sbi_gen::APIProviderEnrolmentDetails>(),
        json::exception);
}

TEST(CapifDtos, ApiInvokerEnrolmentDetailsRoundTripsWithTheYamlNames) {
    const auto in = json::parse(R"({
      "apiInvokerId": "inv-1",
      "onboardingInformation": {
        "apiInvokerPublicKey": "key",
        "apiInvokerCertificate": "cert",
        "onboardingCriteria": [{"secMethods": ["PKI", "OAUTH"]}]
      },
      "notificationDestination": "https://invoker.example/notify",
      "apiInvokerInformation": "app",
      "supportedFeatures": "24"
    })");
    const auto d = in.get<sbi_gen::APIInvokerEnrolmentDetails>();
    EXPECT_EQ(d.onboardingInformation.apiInvokerPublicKey, "key");
    EXPECT_EQ(json(d), in);
}

TEST(CapifDtos, ApiInvokerEnrolmentDetailsRequiresOnboardingInformationAndDestination) {
    EXPECT_THROW(json::parse(R"({"notificationDestination": "https://x"})")
                     .get<sbi_gen::APIInvokerEnrolmentDetails>(),
                 json::exception);
    EXPECT_THROW(json::parse(R"({"onboardingInformation": {"apiInvokerPublicKey": "k"}})")
                     .get<sbi_gen::APIInvokerEnrolmentDetails>(),
                 json::exception);
}

TEST(CapifDtos, PatchBodiesCarryOnlyTheirYamlMembers) {
    const auto p = json::parse(R"({"apiProvDomInfo": "new"})")
                       .get<sbi_gen::APIProviderEnrolmentDetailsPatch>();
    EXPECT_EQ(p.apiProvDomInfo, std::optional<std::string>("new"));
    const auto q = json::parse(R"({"apiInvokerInformation": "new"})")
                       .get<sbi_gen::APIInvokerEnrolmentDetailsPatch>();
    EXPECT_EQ(q.apiInvokerInformation, std::optional<std::string>("new"));
}

TEST(CapifDtos, EnrolFailReasonUsesTheYamlEnumeration) {
    sbi_gen::EnrolFailReason r;
    r.apiName = json::array({"api-1"});
    r.failureCode.value = sbi_gen::EnrolFailCause::UNSPECIFIED;
    EXPECT_EQ(json(r), json::parse(R"({"apiName": ["api-1"], "failureCode": "UNSPECIFIED"})"));
}

// ---- SupportedFeatures ---------------------------------------------------------------------

TEST(CapifFeatures, NegotiatesTheIntersection) {
    // Invoker Management: the CCF supports 3 PatchUpdate and 6 CAPIF_Ext1 (0x24).
    EXPECT_EQ(capif::negotiate_features("3f", capif::kInvokerMgmtFeatures), "24");
    EXPECT_EQ(capif::negotiate_features("4", capif::kInvokerMgmtFeatures), "4");
    EXPECT_EQ(capif::negotiate_features("20", capif::kInvokerMgmtFeatures), "20");
    EXPECT_EQ(capif::negotiate_features("1", capif::kInvokerMgmtFeatures), "0");
    EXPECT_EQ(capif::negotiate_features(std::nullopt, capif::kInvokerMgmtFeatures), "0");
    EXPECT_EQ(capif::negotiate_features("zz", capif::kInvokerMgmtFeatures), "0");
    // Provider Management: 1 PatchUpdate only; 2 RNAA is not supported.
    EXPECT_EQ(capif::negotiate_features("3", capif::kProviderMgmtFeatures), "1");
    // A longer string than the CCF knows: the higher features are simply not supported.
    EXPECT_EQ(capif::negotiate_features("0F24", capif::kInvokerMgmtFeatures), "24");
}

TEST(CapifFeatures, ReadsFeatureBitsFromTheRight) {
    EXPECT_TRUE(capif::has_feature("20", capif::kFeatureCapifExt1));
    EXPECT_FALSE(capif::has_feature("2", capif::kFeatureCapifExt1));
    EXPECT_TRUE(capif::has_feature("4", 3));
    EXPECT_FALSE(capif::has_feature("", 1));
    EXPECT_FALSE(capif::has_feature("1", 0));
}

// ---- Onboarding criteria (CAPIF_Ext1) --------------------------------------------------------

TEST(CapifCriteria, ACriterionIsMetOnlyWhenEverySecurityMethodIsSupported) {
    const auto criteria =
        json::parse(R"([{"secMethods": ["PKI"]}, {"secMethods": ["PSK", "PKI"]}])")
            .get<std::vector<sbi_gen::OnboardingCriteria>>();
    const auto unmet = capif::unmet_criteria(criteria, {"PKI", "OAUTH"});
    ASSERT_EQ(unmet.size(), 1U);
    EXPECT_EQ(unmet[0].secMethods.size(), 2U);
    EXPECT_TRUE(capif::unmet_criteria(criteria, {"PKI", "PSK"}).empty());
}

TEST(CapifSecrets, ConstantTimeEqual) {
    EXPECT_TRUE(capif::constant_time_equal("abc", "abc"));
    EXPECT_FALSE(capif::constant_time_equal("abc", "abd"));
    EXPECT_FALSE(capif::constant_time_equal("abc", "ab"));
}

// ---- Certificate issuer ----------------------------------------------------------------------

namespace {

struct PkeyFree {
    void operator()(EVP_PKEY* k) const { EVP_PKEY_free(k); }
};
struct X509Free {
    void operator()(X509* c) const { X509_free(c); }
};
struct BioFree {
    void operator()(BIO* b) const { BIO_free(b); }
};
using Pkey = std::unique_ptr<EVP_PKEY, PkeyFree>;

std::string public_pem(EVP_PKEY* key) {
    std::unique_ptr<BIO, BioFree> bio(BIO_new(BIO_s_mem()));
    PEM_write_bio_PUBKEY(bio.get(), key);
    char* data = nullptr;
    const long len = BIO_get_mem_data(bio.get(), &data);
    return {data, static_cast<std::size_t>(len)};
}

std::unique_ptr<X509, X509Free> parse_cert(const std::string& pem) {
    std::unique_ptr<BIO, BioFree> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    return std::unique_ptr<X509, X509Free>(PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr));
}

std::string common_name(X509_NAME* name) {
    char buf[256] = {};
    X509_NAME_get_text_by_NID(name, NID_commonName, buf, sizeof(buf));
    return buf;
}

// A self-signed EC P-256 CA written to a fresh directory, as scripts/gen-lab-pki.sh's capif-ca.
class CapifCertIssuer : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() /
               ("capif-ca-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir_);
        ca_key_.reset(EVP_EC_gen("P-256"));
        ca_.reset(X509_new());
        X509_set_version(ca_.get(), 2);
        ASN1_INTEGER_set(X509_get_serialNumber(ca_.get()), 1);
        X509_NAME* n = X509_get_subject_name(ca_.get());
        X509_NAME_add_entry_by_NID(n,
                                   NID_commonName,
                                   MBSTRING_UTF8,
                                   reinterpret_cast<const unsigned char*>("Test CCF CA"),
                                   -1,
                                   -1,
                                   0);
        X509_set_issuer_name(ca_.get(), n);
        X509_gmtime_adj(X509_getm_notBefore(ca_.get()), 0);
        X509_gmtime_adj(X509_getm_notAfter(ca_.get()), 3600);
        X509_set_pubkey(ca_.get(), ca_key_.get());
        X509_sign(ca_.get(), ca_key_.get(), EVP_sha256());
        std::FILE* f = std::fopen((dir_ / "ca.crt").c_str(), "wb");
        PEM_write_X509(f, ca_.get());
        std::fclose(f);
        f = std::fopen((dir_ / "ca.key").c_str(), "wb");
        PEM_write_PrivateKey(f, ca_key_.get(), nullptr, nullptr, 0, nullptr, nullptr);
        std::fclose(f);
    }
    void TearDown() override { std::filesystem::remove_all(dir_); }

    capif::CertIssuer issuer() const {
        return capif::CertIssuer(
            (dir_ / "ca.crt").string(), (dir_ / "ca.key").string(), std::chrono::hours(24));
    }

    std::filesystem::path dir_;
    Pkey ca_key_;
    std::unique_ptr<X509, X509Free> ca_;
};

} // namespace

TEST_F(CapifCertIssuer, IssuesAClientCertificateWithTheIdAsCommonName) {
    Pkey key(EVP_EC_gen("P-256"));
    const auto pem = issuer().issue(public_pem(key.get()), "invoker-42");
    ASSERT_TRUE(pem.has_value()) << pem.error();
    const auto cert = parse_cert(*pem);
    ASSERT_NE(cert, nullptr);
    // TS 29.222 table 8.4.4.2.5-1: subject CN = the API invoker ID.
    EXPECT_EQ(common_name(X509_get_subject_name(cert.get())), "invoker-42");
    EXPECT_EQ(common_name(X509_get_issuer_name(cert.get())), "Test CCF CA");
    EXPECT_EQ(X509_verify(cert.get(), ca_key_.get()), 1);
    EXPECT_EQ(EVP_PKEY_eq(X509_get0_pubkey(cert.get()), key.get()), 1);
    EXPECT_EQ(X509_check_ca(cert.get()), 0);
    EXPECT_NE(X509_get_extended_key_usage(cert.get()) & XKU_SSL_CLIENT, 0U);
    EXPECT_EQ(X509_get_extended_key_usage(cert.get()) & XKU_SSL_SERVER, 0U);
}

TEST_F(CapifCertIssuer, AcceptsRsa2048) {
    Pkey key(EVP_RSA_gen(2048));
    EXPECT_TRUE(issuer().issue(public_pem(key.get()), "aef-1").has_value());
}

TEST_F(CapifCertIssuer, RefusesWeakOrUnsupportedKeys) {
    Pkey rsa(EVP_RSA_gen(1024));
    EXPECT_FALSE(issuer().issue(public_pem(rsa.get()), "x").has_value());
    Pkey p384(EVP_EC_gen("P-384"));
    EXPECT_FALSE(issuer().issue(public_pem(p384.get()), "x").has_value());
    EXPECT_FALSE(issuer().issue("not a key", "x").has_value());
    EXPECT_FALSE(issuer()
                     .issue("-----BEGIN PUBLIC KEY-----\nAAAA\n-----END PUBLIC KEY-----\n", "x")
                     .has_value());
}

TEST_F(CapifCertIssuer, RefusesACaKeyThatDoesNotMatchItsCertificate) {
    Pkey other(EVP_EC_gen("P-256"));
    std::FILE* f = std::fopen((dir_ / "ca.key").c_str(), "wb");
    PEM_write_PrivateKey(f, other.get(), nullptr, nullptr, 0, nullptr, nullptr);
    std::fclose(f);
    EXPECT_THROW(issuer(), std::runtime_error);
}

// ---- PR 2: Publish / Discover -----------------------------------------------------------------

namespace {

sbi_gen::ServiceAPIDescription sample_api(const std::string& id, const std::string& name) {
    return json::parse(R"({
      "apiName": ")" + name +
                       R"(",
      "apiId": ")" + id +
                       R"(",
      "aefProfiles": [{
        "aefId": "AEF-1",
        "versions": [{
          "apiVersion": "v1",
          "resources": [{"resourceName": "r", "commType": "REQUEST_RESPONSE", "uri": "/r"}],
          "custOperations": [{"commType": "SUBSCRIBE_NOTIFY", "custOpName": "subscribe"}]
        }],
        "protocol": "HTTP_2",
        "dataFormat": "JSON"
      }],
      "shareableInfo": {"isShareable": true, "capifProvDoms": ["dom-1"]},
      "serviceAPICategory": "cat-a",
      "apiSuppFeats": "5"
    })")
        .get<sbi_gen::ServiceAPIDescription>();
}

} // namespace

TEST(CapifDtos, ServiceApiDescriptionRoundTripsWithTheYamlNames) {
    const json in = sample_api("api-1", "n-a");
    const auto out = json(in.get<sbi_gen::ServiceAPIDescription>());
    EXPECT_EQ(out, in);
    EXPECT_THROW((void)json::parse(R"({"apiId":"x"})").get<sbi_gen::ServiceAPIDescription>(),
                 json::exception); // apiName is required
}

TEST(CapifDtos, ServiceApiDescriptionPatchHasNoApiNameOrApiId) {
    const auto p = json::parse(R"({"description":"d","serviceAPICategory":"c"})")
                       .get<sbi_gen::ServiceAPIDescriptionPatch>();
    const auto out = json(p);
    EXPECT_FALSE(out.contains("apiName"));
    EXPECT_FALSE(out.contains("apiId"));
    EXPECT_EQ(out.value("description", ""), "d");
}

TEST(CapifDtos, DiscoveredApisOmitsAnEmptyList) {
    sbi_gen::DiscoveredAPIs d;
    EXPECT_EQ(json(d), json::object()); // serviceAPIDescriptions has minItems 1
    d.serviceAPIDescriptions = std::vector{sample_api("api-1", "n-a")};
    d.suppFeat = "20";
    const auto out = json(d);
    EXPECT_EQ(out["serviceAPIDescriptions"].size(), 1U);
    EXPECT_EQ(out.value("suppFeat", ""), "20");
}

TEST(CapifDiscover, EveryPresentFilterMustMatch) {
    const auto api = sample_api("api-1", "n-a");
    capif::DiscoverQuery q;
    EXPECT_TRUE(capif::matches(api, q));
    q.api_name = "n-a";
    q.api_version = "v1";
    q.protocol = "HTTP_2";
    q.data_format = "JSON";
    q.aef_id = "AEF-1";
    q.api_cat = "cat-a";
    EXPECT_TRUE(capif::matches(api, q));
    for (auto mutate : std::vector<void (*)(capif::DiscoverQuery&)>{
             [](capif::DiscoverQuery& x) { x.api_name = "n-b"; },
             [](capif::DiscoverQuery& x) { x.api_version = "v2"; },
             [](capif::DiscoverQuery& x) { x.protocol = "HTTP_1_1"; },
             [](capif::DiscoverQuery& x) { x.data_format = "XML"; },
             [](capif::DiscoverQuery& x) { x.aef_id = "AEF-2"; },
             [](capif::DiscoverQuery& x) { x.api_cat = "cat-b"; }}) {
        auto miss = q;
        mutate(miss);
        EXPECT_FALSE(capif::matches(api, miss));
    }
}

TEST(CapifDiscover, CommTypeMatchesResourcesAndCustomOperations) {
    const auto api = sample_api("api-1", "n-a");
    capif::DiscoverQuery q;
    q.comm_type = "REQUEST_RESPONSE";
    EXPECT_TRUE(capif::matches(api, q));
    q.comm_type = "SUBSCRIBE_NOTIFY";
    EXPECT_TRUE(capif::matches(api, q));
    q.comm_type = "OTHER";
    EXPECT_FALSE(capif::matches(api, q));
}

TEST(CapifDiscover, ApiSupportedFeaturesAndApiIds) {
    const auto api = sample_api("api-1", "n-a"); // apiSuppFeats "5": features 1 and 3
    capif::DiscoverQuery q;
    q.api_supported_features = "4";
    EXPECT_TRUE(capif::matches(api, q));
    q.api_supported_features = "6"; // feature 2 not offered
    EXPECT_FALSE(capif::matches(api, q));
    q = {};
    q.api_ids = {"api-9", "api-1"};
    EXPECT_TRUE(capif::matches(api, q));
    q.api_ids = {"api-9"};
    EXPECT_FALSE(capif::matches(api, q));
}

TEST(CapifDiscover, InvokersNeverSeeShareableInformation) {
    EXPECT_FALSE(json(capif::for_invoker(sample_api("api-1", "n-a"))).contains("shareableInfo"));
}

TEST(CapifAllowedApis, MatchesByApiIdOrElseByNameAndReportsTheRest) {
    const std::vector published{
        sample_api("api-1", "n-a"), sample_api("api-2", "n-a"), sample_api("api-3", "n-b")};
    sbi_gen::ServiceAPIDescription by_name;
    by_name.apiName = "n-a";
    sbi_gen::ServiceAPIDescription by_id;
    by_id.apiName = "n-b";
    by_id.apiId = "api-3";
    sbi_gen::ServiceAPIDescription wrong_id;
    wrong_id.apiName = "n-a";
    wrong_id.apiId = "api-9";
    sbi_gen::ServiceAPIDescription missing;
    missing.apiName = "n-z";
    const auto r = capif::allowed_apis({by_name, by_id, by_name, wrong_id, missing}, published);
    ASSERT_EQ(r.allowed.size(), 3U); // api-1, api-2, api-3, each once
    EXPECT_EQ(r.allowed[0].apiId, "api-1");
    EXPECT_EQ(r.allowed[1].apiId, "api-2");
    EXPECT_EQ(r.allowed[2].apiId, "api-3");
    EXPECT_FALSE(r.allowed[0].shareableInfo.has_value());
    EXPECT_EQ(r.unmatched, (std::vector<std::string>{"n-a", "n-z"}));
}
