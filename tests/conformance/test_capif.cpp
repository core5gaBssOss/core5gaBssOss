// ADR-0794. CAPIF core function, PR 1: the generated DTOs of
// specs/5G_APIs-REL-19/TS29222_CAPIF_API_Provider_Management_API.yaml and
// TS29222_CAPIF_API_Invoker_Management_API.yaml (round trips with the YAML's attribute names and
// required members), SupportedFeatures negotiation (TS 29.571 5.2.2, TS 29.222 tables 8.4.6-1 and
// 8.9.6-1), the CAPIF_Ext1 onboarding criteria check, and the certificate issuer (TS 33.122 6.1).
// PR 2: the DTOs of TS29222_CAPIF_Publish_Service_API.yaml and
// TS29222_CAPIF_Discover_Service_API.yaml, the GetPubServAPIs filters (TS 29.222
// table 8.1.2.2.3.1-1) and the invoker's allowed apiList.
// PR 3: the DTOs of TS29222_CAPIF_Events_API.yaml and TS29222_CAPIF_Security_API.yaml, the
// subscription checks and notification matching (TS 29.222 5.4, 8.3), security method selection,
// the OAuth 2.0 scope and the access token (TS 29.222 5.6, 8.5; TS 33.122 Annex C).

#include <nlohmann/json.hpp>
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <jwt-cpp/jwt.h>
#include <jwt-cpp/traits/nlohmann-json/traits.h>
#include <memory>
#include <set>
#include <string>
#include <unistd.h>
#include <variant>

#include "TS29222_CAPIF_API_Invoker_Management_API.hpp"
#include "TS29222_CAPIF_API_Provider_Management_API.hpp"
#include "TS29222_CAPIF_Discover_Service_API.hpp"
#include "TS29222_CAPIF_Events_API.hpp"
// The Publish Service and Security APIs reference each other, so sbi-codegen emits them as one
// group header since PR 3 generates the Security API.
#include "TS29222_CAPIF_Publish_Service_API_grp.hpp"
#include "capif_events.hpp"
#include "capif_logic.hpp"
#include "capif_security.hpp"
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

// ---- PR 3: CAPIF_Events_API ------------------------------------------------------------------

namespace {

sbi_gen::EventSubscription_CAPIF_Events_API sample_sub(const std::string& extra = "") {
    return json::parse(R"({"events": ["SERVICE_API_AVAILABLE", "API_INVOKER_ONBOARDED"],
                           "notificationDestination": "https://sub.example/notify",
                           "supportedFeatures": "14")" +
                       extra + "}")
        .get<sbi_gen::EventSubscription_CAPIF_Events_API>();
}

const auto kNow = std::chrono::system_clock::now();

} // namespace

TEST(CapifDtos, EventSubscriptionRoundTripsWithTheYamlNames) {
    const auto in = json::parse(R"({
      "events": ["SERVICE_API_UPDATE"],
      "eventFilters": [{"apiIds": ["a1"]}],
      "eventReq": {"notifMethod": "ONE_TIME", "maxReportNbr": 1,
                   "monDur": "2030-01-01T00:00:00Z", "immRep": false},
      "notificationDestination": "https://sub.example/n",
      "supportedFeatures": "4"
    })");
    EXPECT_EQ(json(in.get<sbi_gen::EventSubscription_CAPIF_Events_API>()), in);
    // Table 8.3.4.2.2-1: events and notificationDestination are mandatory.
    EXPECT_THROW((void)json::parse(R"({"events": ["SERVICE_API_UPDATE"]})")
                     .get<sbi_gen::EventSubscription_CAPIF_Events_API>(),
                 json::exception);
    EXPECT_THROW((void)json::parse(R"({"notificationDestination": "https://x"})")
                     .get<sbi_gen::EventSubscription_CAPIF_Events_API>(),
                 json::exception);
}

TEST(CapifDtos, EventNotificationHasSubscriptionIdEventsAndEventDetail) {
    const auto in = json::parse(R"({"subscriptionId": "s1", "events": "API_INVOKER_OFFBOARDED",
                                    "eventDetail": {"apiInvokerIds": ["inv-1"]}})");
    EXPECT_EQ(json(in.get<sbi_gen::EventNotification_CAPIF_Events_API>()), in);
    EXPECT_THROW((void)json::parse(R"({"events": "API_INVOKER_OFFBOARDED"})")
                     .get<sbi_gen::EventNotification_CAPIF_Events_API>(),
                 json::exception);
}

TEST(CapifEvents, FeaturesAreEnhancedEventReportAndCapifExt1) {
    EXPECT_EQ(capif::negotiate_features("ff", capif::kEventsFeatures), "14");
    EXPECT_TRUE(capif::has_feature("14", capif::kFeatureEnhancedEventReport));
    EXPECT_TRUE(capif::has_feature("14", capif::kFeatureEventsCapifExt1));
}

TEST(CapifEvents, ReportsTheApprovedEventsOnly) {
    for (const auto* e : {"SERVICE_API_AVAILABLE",
                          "SERVICE_API_UNAVAILABLE",
                          "SERVICE_API_UPDATE",
                          "API_INVOKER_ONBOARDED",
                          "API_INVOKER_OFFBOARDED",
                          "API_INVOKER_UPDATED",
                          "API_INVOKER_AUTHORIZATION_REVOKED"}) {
        EXPECT_TRUE(capif::reported_event(e, "0")) << e;
    }
    EXPECT_TRUE(capif::reported_event("API_INVOKER_ONBOARDING_CRITERIA_FAILED", "10"));
    EXPECT_FALSE(capif::reported_event("API_INVOKER_ONBOARDING_CRITERIA_FAILED", "4"));
    for (const auto* e : {"SERVICE_API_INVOCATION_SUCCESS",
                          "ACCESS_CONTROL_POLICY_UPDATE",
                          "API_TOPOLOGY_HIDING_CREATED",
                          "SERVICE_API_ONBOARDED_BY_API_INVOKERS_COUNT",
                          "SERVICE_API_DISCOVERY_BY_API_INVOKERS_COUNT"}) {
        EXPECT_FALSE(capif::reported_event(e, "14")) << e;
    }
}

TEST(CapifEvents, ChecksASubscription) {
    EXPECT_FALSE(capif::check_subscription(sample_sub(), "14", kNow));
    const auto bad = [](const std::string& extra, const std::string& pointer) {
        auto sub = sample_sub(extra);
        const auto r = capif::check_subscription(sub, "14", kNow);
        EXPECT_TRUE(r.has_value()) << extra;
        if (r) {
            EXPECT_EQ(r->pointer, pointer) << extra << " " << r->reason;
        }
    };
    // Table 8.3.4.2.2-1: one filter per event.
    bad(R"(, "eventFilters": [{"apiIds": ["a"]}])", "/eventFilters");
    // 5.4.2.2.2: a SERVICE_API_* filter takes apiIds, an invoker event's apiInvokerIds.
    bad(R"(, "eventFilters": [{"aefIds": ["x"]}, {}])", "/eventFilters/0");
    bad(R"(, "eventFilters": [{}, {"apiIds": ["a"]}])", "/eventFilters/1");
    bad(R"(, "eventReq": {"notifMethod": "PERIODIC"})", "/eventReq/notifMethod");
    bad(R"(, "eventReq": {"repPeriod": 60})", "/eventReq/repPeriod");
    bad(R"(, "eventReq": {"maxReportNbr": 0})", "/eventReq/maxReportNbr");
    bad(R"(, "eventReq": {"monDur": "2000-01-01T00:00:00Z"})", "/eventReq/monDur");
    // Table 8.3.4.1-2: grpRepTime does not apply to CAPIF.
    bad(R"(, "eventReq": {"grpRepTime": 5})", "/eventReq");
    auto sub = sample_sub();
    sub.events.push_back({"SERVICE_API_INVOCATION_SUCCESS"});
    ASSERT_TRUE(capif::check_subscription(sub, "14", kNow));
    EXPECT_EQ(capif::check_subscription(sub, "14", kNow)->pointer, "/events/2");
    sub = sample_sub();
    sub.notificationDestination = "http://sub.example/notify";
    ASSERT_TRUE(capif::check_subscription(sub, "14", kNow));
    EXPECT_EQ(capif::check_subscription(sub, "14", kNow)->pointer, "/notificationDestination");
}

// TS 29.500 table 5.2.7.2-1: an incorrect optional IE is OPTIONAL_IE_INCORRECT, a mandatory one
// MANDATORY_IE_INCORRECT.
TEST(CapifEvents, AnIncorrectOptionalIeIsMarkedOptional) {
    auto sub = sample_sub(R"(, "eventReq": {"repPeriod": 60})");
    EXPECT_TRUE(capif::check_subscription(sub, "14", kNow)->optional_ie);
    sub = sample_sub(R"(, "eventFilters": [{}])");
    EXPECT_TRUE(capif::check_subscription(sub, "14", kNow)->optional_ie);
    sub = sample_sub();
    sub.events.push_back({"SERVICE_API_INVOCATION_SUCCESS"});
    EXPECT_FALSE(capif::check_subscription(sub, "14", kNow)->optional_ie);
}

TEST(CapifEvents, SettlingDropsAttributesOfFeaturesNotNegotiated) {
    auto sub = sample_sub(R"(, "eventFilters": [{}, {}], "eventReq": {"maxReportNbr": 2},
                              "requestTestNotification": true)");
    capif::settle_subscription(sub, "10");
    EXPECT_FALSE(sub.eventFilters);
    EXPECT_FALSE(sub.eventReq);
    EXPECT_FALSE(sub.requestTestNotification);
    sub = sample_sub(R"(, "eventFilters": [{}, {}], "eventReq": {"maxReportNbr": 2})");
    capif::settle_subscription(sub, "14");
    EXPECT_TRUE(sub.eventFilters);
    EXPECT_TRUE(sub.eventReq);
}

TEST(CapifEvents, ReportLimitAndExpiry) {
    EXPECT_FALSE(capif::report_limit(sample_sub()));
    EXPECT_EQ(capif::report_limit(sample_sub(R"(, "eventReq": {"maxReportNbr": 3})")), 3);
    EXPECT_EQ(capif::report_limit(sample_sub(R"(, "eventReq": {"notifMethod": "ONE_TIME"})")), 1);
    const auto sub = sample_sub(R"(, "eventReq": {"monDur": "2030-01-01T00:00:00Z"})");
    EXPECT_FALSE(capif::expired(sub, kNow));
    EXPECT_TRUE(capif::expired(sub, kNow + std::chrono::hours(24 * 365 * 10)));
}

TEST(CapifEvents, NotificationMatchesEventsAndFilters) {
    capif::EventOccurrence occ;
    occ.event = "SERVICE_API_AVAILABLE";
    occ.api_ids = {"api-1"};
    occ.aef_ids = {"AEF-1"};
    const auto n = capif::notification_for(sample_sub(), "s1", occ, false);
    ASSERT_TRUE(n);
    EXPECT_EQ(json(*n), json::parse(R"({"subscriptionId": "s1", "events": "SERVICE_API_AVAILABLE",
                              "eventDetail": {"apiIds": ["api-1"]}})"));
    // Without Enhanced_event_report no eventDetail.
    auto plain = sample_sub();
    plain.supportedFeatures = "0";
    EXPECT_FALSE(capif::notification_for(plain, "s1", occ, false)->eventDetail);
    // A filter for another API does not match; a filter for this one does.
    EXPECT_FALSE(capif::notification_for(
        sample_sub(R"(, "eventFilters": [{"apiIds": ["api-2"]}, {}])"), "s1", occ, false));
    EXPECT_TRUE(capif::notification_for(
        sample_sub(R"(, "eventFilters": [{"apiIds": ["api-2", "api-1"]}, {}])"), "s1", occ, false));
    // An event not subscribed.
    occ.event = "API_INVOKER_OFFBOARDED";
    EXPECT_FALSE(capif::notification_for(sample_sub(), "s1", occ, false));
}

TEST(CapifEvents, ServiceApiUpdateCarriesTheApiWithoutShareableInfoToAnInvoker) {
    auto sub = sample_sub();
    sub.events = {{"SERVICE_API_UPDATE"}};
    capif::EventOccurrence occ;
    occ.event = "SERVICE_API_UPDATE";
    occ.api_ids = {"api-1"};
    occ.apis = {sample_api("api-1", "n-a")};
    const auto to_provider = capif::notification_for(sub, "s", occ, false);
    const auto to_invoker = capif::notification_for(sub, "s", occ, true);
    ASSERT_TRUE(to_provider && to_invoker);
    EXPECT_TRUE(to_provider->eventDetail->serviceAPIDescriptions->at(0).shareableInfo);
    EXPECT_FALSE(to_invoker->eventDetail->serviceAPIDescriptions->at(0).shareableInfo);
    EXPECT_FALSE(to_invoker->eventDetail->apiIds);
}

// ---- PR 3: CAPIF_Security_API ----------------------------------------------------------------

namespace {

sbi_gen::ServiceAPIDescription api_at(const std::string& id,
                                      const std::string& name,
                                      const std::string& aef,
                                      const std::string& methods) {
    auto api = sample_api(id, name);
    auto& p = api.aefProfiles->at(0);
    p.aefId = aef;
    p.securityMethods = json::parse(methods).get<std::vector<sbi_gen::SecurityMethod>>();
    p.interfaceDescriptions =
        json::parse(R"([{"fqdn": "aef.example", "port": 443, "securityMethods": ["PKI"]}])")
            .get<std::vector<sbi_gen::InterfaceDescription>>();
    return api;
}

sbi_gen::ServiceSecurity security_req(const std::string& entries) {
    return json::parse(R"({"securityInfo": )" + entries +
                       R"(, "notificationDestination": "https://inv.example/sec",
                            "supportedFeatures": "4"})")
        .get<sbi_gen::ServiceSecurity>();
}

const std::set<std::string> kPkiOauth{"PKI", "OAUTH"};

} // namespace

TEST(CapifDtos, ServiceSecurityAndTokenTypesRoundTripWithTheYamlNames) {
    const auto ss = json::parse(R"({"securityInfo": [{"aefId": "AEF-1",
        "prefSecurityMethods": ["OAUTH"], "selSecurityMethod": "OAUTH"}],
        "notificationDestination": "https://inv.example/sec"})");
    EXPECT_EQ(json(ss.get<sbi_gen::ServiceSecurity>()), ss);
    const auto sn = json::parse(R"({"apiInvokerId": "inv", "aefId": "AEF-1", "apiIds": ["a"],
                                    "cause": "OVERLIMIT_USAGE"})");
    EXPECT_EQ(json(sn.get<sbi_gen::SecurityNotification>()), sn);
    EXPECT_THROW((void)json::parse(R"({"apiInvokerId": "inv", "apiIds": ["a"]})")
                     .get<sbi_gen::SecurityNotification>(),
                 json::exception);
    const auto rsp = json::parse(
        R"({"access_token": "t", "token_type": "Bearer", "expires_in": 60, "scope": "3gpp#a:b"})");
    EXPECT_EQ(json(rsp.get<sbi_gen::AccessTokenRsp_CAPIF_Security_API>()), rsp);
    const auto err = json::parse(R"({"error": "invalid_scope", "error_description": "x"})");
    EXPECT_EQ(json(err.get<sbi_gen::AccessTokenErr_CAPIF_Security_API>()), err);
}

TEST(CapifSecurity, SelectsTheFirstPreferredMethodBothSidesSupport) {
    const auto m = [](const char* j) {
        return json::parse(j).get<std::vector<sbi_gen::SecurityMethod>>();
    };
    EXPECT_EQ(capif::select_method(
                  m(R"(["PSK","OAUTH","PKI"])"), m(R"(["PKI","OAUTH","PSK"])"), kPkiOauth)
                  ->value,
              "OAUTH");
    EXPECT_FALSE(capif::select_method(m(R"(["PSK"])"), m(R"(["PSK"])"), kPkiOauth));
    EXPECT_FALSE(capif::select_method(m(R"(["OAUTH"])"), m(R"(["PKI"])"), kPkiOauth));
}

TEST(CapifSecurity, SettlesPerAefAndPerApi) {
    const std::vector<sbi_gen::ServiceAPIDescription> allowed{
        api_at("api-1", "n-a", "AEF-1", R"(["OAUTH","PKI"])"),
        api_at("api-2", "n-b", "AEF-2", R"(["PKI"])")};
    const auto out = capif::settle_security(security_req(R"([
          {"aefId": "AEF-1", "prefSecurityMethods": ["OAUTH"], "authorizationInfo": "x"},
          {"aefId": "AEF-2", "apiId": "api-2", "prefSecurityMethods": ["OAUTH"]},
          {"aefId": "AEF-9", "prefSecurityMethods": ["PKI"]}])"),
                                            allowed,
                                            kPkiOauth);
    ASSERT_TRUE(std::holds_alternative<capif::SettledSecurity>(out));
    const auto& s = std::get<capif::SettledSecurity>(out);
    EXPECT_EQ(s.body.securityInfo[0].selSecurityMethod->value, "OAUTH");
    EXPECT_FALSE(s.body.securityInfo[0].authorizationInfo); // given only to the AEF
    EXPECT_EQ(s.aefs[0], "AEF-1");
    EXPECT_EQ(s.body.securityInfo[1].apiId, "api-2");       // SecurityInfoPerAPI echoes it
    EXPECT_FALSE(s.body.securityInfo[1].selSecurityMethod); // AEF-2 supports PKI only
    EXPECT_FALSE(s.body.securityInfo[2].selSecurityMethod); // no allowed API at AEF-9
    EXPECT_EQ(s.body.supportedFeatures, "4");
    // Without SecurityInfoPerAPI the apiId is not echoed.
    auto req = security_req(R"([{"aefId": "AEF-2", "apiId": "api-2",
                                 "prefSecurityMethods": ["PKI"]}])");
    req.supportedFeatures = "0";
    const auto plain =
        std::get<capif::SettledSecurity>(capif::settle_security(req, allowed, kPkiOauth));
    EXPECT_FALSE(plain.body.securityInfo[0].apiId);
    EXPECT_EQ(plain.body.securityInfo[0].selSecurityMethod->value, "PKI");
}

TEST(CapifSecurity, AnInterfacePublishedForTwoAefsIsRefused) {
    const std::vector<sbi_gen::ServiceAPIDescription> allowed{
        api_at("api-1", "n-a", "AEF-1", R"(["OAUTH"])"),
        api_at("api-2", "n-b", "AEF-2", R"(["OAUTH"])")};
    const auto out = capif::settle_security(
        security_req(R"([{"interfaceDetails": {"fqdn": "aef.example", "port": 443},
                          "prefSecurityMethods": ["PKI"]}])"),
        allowed,
        kPkiOauth);
    ASSERT_TRUE(std::holds_alternative<capif::InvalidIe>(out));
    EXPECT_EQ(std::get<capif::InvalidIe>(out).pointer, "/securityInfo/0/interfaceDetails");
}

TEST(CapifSecurity, InterfaceMethodsTakePrecedenceOverTheProfile) {
    const std::vector<sbi_gen::ServiceAPIDescription> allowed{
        api_at("api-1", "n-a", "AEF-1", R"(["OAUTH"])")};
    const auto out = capif::settle_security(
        security_req(R"([{"interfaceDetails": {"fqdn": "aef.example", "port": 443},
                          "prefSecurityMethods": ["OAUTH", "PKI"]}])"),
        allowed,
        kPkiOauth);
    const auto& s = std::get<capif::SettledSecurity>(out);
    EXPECT_EQ(s.body.securityInfo[0].selSecurityMethod->value, "PKI");
    EXPECT_EQ(s.aefs[0], "AEF-1");
}

TEST(CapifSecurity, RefusesAnEntryWithBothOrNeitherIdentification) {
    for (
        const auto* e :
        {R"([{"prefSecurityMethods": ["PKI"]}])",
         R"([{"aefId": "A", "interfaceDetails": {"fqdn": "x"}, "prefSecurityMethods": ["PKI"]}])"}) {
        const auto out = capif::settle_security(security_req(e), {}, kPkiOauth);
        ASSERT_TRUE(std::holds_alternative<capif::InvalidIe>(out)) << e;
        EXPECT_EQ(std::get<capif::InvalidIe>(out).pointer, "/securityInfo/0");
    }
    auto req = security_req(R"([{"aefId": "A", "prefSecurityMethods": ["PKI"]}])");
    req.notificationDestination = "http://inv.example/sec";
    EXPECT_TRUE(
        std::holds_alternative<capif::InvalidIe>(capif::settle_security(req, {}, kPkiOauth)));
}

TEST(CapifSecurity, ScopeGrantsOauthApisLessRevocations) {
    const std::vector<sbi_gen::ServiceAPIDescription> allowed{
        api_at("api-1", "n-a", "AEF-1", R"(["OAUTH"])"),
        api_at("api-2", "n-b", "AEF-1", R"(["OAUTH"])"),
        api_at("api-3", "n-c", "AEF-2", R"(["PKI"])")};
    const auto s = std::get<capif::SettledSecurity>(capif::settle_security(
        security_req(R"([{"aefId": "AEF-1", "prefSecurityMethods": ["OAUTH"]},
                          {"aefId": "AEF-2", "prefSecurityMethods": ["PKI"]}])"),
        allowed,
        kPkiOauth));
    EXPECT_EQ(capif::format_scope(capif::granted(s, allowed, {}, true)), "3gpp#AEF-1:n-a,n-b");
    EXPECT_EQ(capif::format_scope(capif::granted(s, allowed, {{"AEF-1", "api-1"}}, true)),
              "3gpp#AEF-1:n-b");
    EXPECT_EQ(capif::format_scope(capif::granted(s, allowed, {}, false)),
              "3gpp#AEF-1:n-a,n-b;AEF-2:n-c");
}

TEST(CapifSecurity, ParsesTheBasicScopeFormat) {
    // The example of TS 29.222 table 8.5.4.2.6-1.
    const auto s = capif::parse_scope(
        "3gpp#aef-jiangsu-nanjing:3gpp-monitoring-event,3gpp-as-session-with-qos;"
        "aef-zhejiang-hangzhou:3gpp-cp-parameter-provisioning,3gpp-pfd-management");
    ASSERT_TRUE(s);
    EXPECT_EQ(s->size(), 2U);
    EXPECT_TRUE(s->at("aef-zhejiang-hangzhou").contains("3gpp-pfd-management"));
    EXPECT_EQ(capif::format_scope(*s),
              "3gpp#aef-jiangsu-nanjing:3gpp-as-session-with-qos,3gpp-monitoring-event;"
              "aef-zhejiang-hangzhou:3gpp-cp-parameter-provisioning,3gpp-pfd-management");
    for (const auto* bad : {"aef:api",
                            "3gpp#",
                            "3gpp#aef",
                            "3gpp#aef:",
                            "3gpp#aef:a b",
                            "3gpp#aef:a,,b",
                            "3gpp#:a"}) {
        EXPECT_FALSE(capif::parse_scope(bad)) << bad;
    }
    EXPECT_TRUE(capif::scope_within(*capif::parse_scope("3gpp#A:x"),
                                    *capif::parse_scope("3gpp#A:x,y;B:z")));
    EXPECT_FALSE(capif::scope_within(*capif::parse_scope("3gpp#A:x;C:q"),
                                     *capif::parse_scope("3gpp#A:x,y;B:z")));
}

TEST(CapifSecurity, ParsesAFormBodyAndRefusesARepeatedParameter) {
    const auto f =
        capif::parse_form("grant_type=client_credentials&client_id=inv%2D1&scope=3gpp%23A%3Ax+y");
    ASSERT_TRUE(f);
    EXPECT_EQ(f->at("client_id"), "inv-1");
    EXPECT_EQ(f->at("scope"), "3gpp#A:x y");
    EXPECT_FALSE(capif::parse_form("a=1&a=2"));
    EXPECT_FALSE(capif::parse_form("a=%zz"));
}

TEST(CapifSecurity, TheTokenCarriesTheSpecClaimsSignedEs256) {
    const auto dir =
        std::filesystem::temp_directory_path() / ("capif-token-test-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(EVP_EC_gen("P-256"), EVP_PKEY_free);
    std::FILE* f = std::fopen((dir / "private.pem").c_str(), "wb");
    PEM_write_PrivateKey(f, key.get(), nullptr, nullptr, 0, nullptr, nullptr);
    std::fclose(f);
    BIO* bio = BIO_new(BIO_s_mem());
    PEM_write_bio_PUBKEY(bio, key.get());
    char* data = nullptr;
    const std::string pub(data, BIO_get_mem_data(bio, &data));
    BIO_free(bio);

    const capif::TokenSigner signer((dir / "private.pem").string());
    const auto exp = std::chrono::system_clock::now() + std::chrono::minutes(5);
    const auto token = signer.sign("inv-1", "3gpp#AEF-1:n-a", exp);
    std::filesystem::remove_all(dir);

    using Traits = jwt::traits::nlohmann_json;
    const auto decoded = jwt::decode<Traits>(token);
    jwt::verify<Traits>().allow_algorithm(jwt::algorithm::es256(pub, "", "", "")).verify(decoded);
    EXPECT_EQ(decoded.get_algorithm(), "ES256");
    // TS 29.222 table 8.5.4.2.8-1 and TS 33.122 table C.2.2-1: iss and client_id are the API
    // invoker ID; exp a NumericDate; scope as granted. No other claim.
    const auto claims = json::parse(decoded.get_payload());
    EXPECT_EQ(claims.at("iss"), "inv-1");
    EXPECT_EQ(claims.at("client_id"), "inv-1");
    EXPECT_EQ(claims.at("scope"), "3gpp#AEF-1:n-a");
    EXPECT_EQ(claims.at("exp").get<long long>(),
              std::chrono::duration_cast<std::chrono::seconds>(exp.time_since_epoch()).count());
    EXPECT_EQ(claims.size(), 4U);
    // It parses as the YAML's AccessTokenClaims.
    EXPECT_NO_THROW((void)claims.get<sbi_gen::AccessTokenClaims_CAPIF_Security_API>());
}
