// The HSS's IMS services (ADR-0819): Nhss_imsUECM, Nhss_imsUEAU and Nhss_imsSDM of TS 29.562
// V19.6.0 over real nrf + hss processes (TLS 1.3 + mTLS HTTP/2, NRF-issued tokens), with
// config/hss.json's IMS subscriptions. This test plays the I-CSCF and the S-CSCF, and recomputes
// the UE side of the IMS AKA vector from the configured K/OP, so a vector a UE would reject fails
// here.
#include "sbi_core/http2_server.hpp"
#include "sbi_core/tls_config.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "aka_crypto/hex.hpp"
#include "aka_crypto/milenage.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {
using nlohmann::json;
namespace http2 = sbi_core::http2;
using namespace std::chrono_literals;

constexpr const char* kHss = "https://127.0.0.1:7828";
constexpr std::uint16_t kCscfPort = 17829;
const std::string kDomain = "ims.mnc070.mcc999.3gppnetwork.org";
const std::string kImpi = "999700000000101@" + kDomain;
const std::string kImpu = "sip:" + kImpi;
const std::string kTel = "tel:+999700000000101";
const std::string kOtherImpi = "999700000000102@" + kDomain;
const std::string kUecm = "/nhss-ims-uecm/v1/";
const std::string kSdm = "/nhss-ims-sdm/v1/impu-" + kImpu;
const std::string kUeau =
    "/nhss-ims-ueau/v1/" + kImpi + "/security-information/generate-sip-auth-data";
const std::string kS1 = "sip:scscf1." + kDomain;
const std::string kS2 = "sip:scscf2." + kDomain;

// The S-CSCF's callback endpoints, told apart by path.
class Cscf {
public:
    Cscf()
        : server_(ioc_,
                  "127.0.0.1",
                  kCscfPort,
                  http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                   .key_path = CERTS_DIR "/hello-nf/key.pem",
                                   .ca_path = CERTS_DIR "/ca/ca.crt"}) {
        for (const std::string path : {"/dereg", "/sdm"}) {
            server_.add_route("POST", path, [this, path](const http2::Request& req) {
                {
                    const std::scoped_lock lock(mutex_);
                    notes_.emplace_back(path, json::parse(req.body));
                }
                cv_.notify_all();
                http2::Response resp;
                resp.status = 204;
                return resp;
            });
        }
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Cscf() {
        ioc_.stop();
        thread_.join();
    }
    static std::string url(const std::string& path) {
        return "https://127.0.0.1:" + std::to_string(kCscfPort) + path;
    }
    // The oldest unread notification on `path`, or null after 10 s.
    json next(const std::string& path) {
        std::unique_lock lock(mutex_);
        const auto find = [&] {
            return std::ranges::find(notes_, path, &std::pair<std::string, json>::first);
        };
        if (!cv_.wait_for(lock, 10s, [&] { return find() != notes_.end(); })) {
            return nullptr;
        }
        const auto it = find();
        json body = it->second;
        notes_.erase(it);
        return body;
    }

private:
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<std::pair<std::string, json>> notes_;
};

class HssIms : public ::testing::Test {
protected:
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess hss_{HSS_PATH};
    http2::Client client_{http2::TlsConfig{
        .cert_path = CERTS_DIR "/af/cert.pem",
        .key_path = CERTS_DIR "/af/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    }};

    void SetUp() override {
        ASSERT_GT(nrf_.pid(), 0) << "failed to fork nrf";
        ASSERT_GT(hss_.pid(), 0) << "failed to fork hss";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777)) << "nrf not listening";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7828)) << "hss not listening";
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready([this] { return status() == "NOT_REGISTERED"; }, 15s))
            << "hss never answered an authorized request";
    }

    http2::ClientResponse send(const std::string& method,
                               const std::string& path,
                               const json& body = nullptr,
                               const std::string& content_type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = kHss + path;
        if (!body.is_null()) {
            req.headers.emplace("content-type", content_type);
            req.body = body.dump();
        }
        const auto r = client_.send(req);
        return r.has_value() ? *r : http2::ClientResponse{};
    }
    static json body_of(const http2::ClientResponse& r) {
        return json::parse(r.body, nullptr, false);
    }
    static std::string cause_of(const http2::ClientResponse& r) {
        const auto j = body_of(r);
        return j.is_object() ? j.value("cause", "") : "";
    }
    std::string status() {
        const auto j = body_of(send("GET", kSdm + "/ims-data/registration-status"));
        return j.is_object() ? j.value("imsUserStatus", "") : "";
    }
    http2::ClientResponse
    put(const std::string& type, const std::string& server = kS1, bool reselect = false) {
        json reg{{"imsRegistrationType", type},
                 {"impi", kImpi},
                 {"cscfServerName", server},
                 {"scscfInstanceId", nf_test::kTestAfInstanceId},
                 {"deregCallbackUri", Cscf::url("/dereg")}};
        if (reselect) {
            reg["scscfReselectionIndicator"] = true;
        }
        return send("PUT", kUecm + "impu-" + kImpu + "/scscf-registration", reg);
    }
    http2::ClientResponse authorize(const std::string& impu, const json& extra = json::object()) {
        json body{{"authorizationType", "REGISTRATION"}, {"visitedNetworkIdentifier", kDomain}};
        body.update(extra);
        return send("POST", kUecm + impu + "/authorize", body);
    }
};

// What the UE computes from a vector: the HSS's SQN, and whether AUTN's MAC verifies.
struct UeView {
    aka_crypto::Key128 k = *aka_crypto::from_hex<16>("465b5ce8b199b49faa5f0a2ee238a6bc");
    aka_crypto::Key128 opc =
        aka_crypto::derive_opc(k, *aka_crypto::from_hex<16>("cdc202d5123e20f62b6d676ac72cb318"));
    aka_crypto::F2345Output out{};
    aka_crypto::Sqn sqn{};
    bool mac_ok = false;

    explicit UeView(const json& av) {
        const auto rand = *aka_crypto::from_hex<16>(av.at("rand").get<std::string>());
        const auto autn = *aka_crypto::from_hex<16>(av.at("autn").get<std::string>());
        out = aka_crypto::f2345(opc, k, rand);
        for (std::size_t i = 0; i < 6; ++i) {
            sqn[i] = autn[i] ^ out.ak[i];
        }
        const auto mac = aka_crypto::f1(opc, k, rand, sqn, aka_crypto::Amf{autn[6], autn[7]});
        mac_ok = std::equal(mac.begin(), mac.end(), autn.begin() + 8);
    }
};

// TS 23.228 5.2.2.3 as the HSS sees it: authorize, authenticate, register, read the profile,
// deregister.
TEST_F(HssIms, RegistrationFromFirstContactToDeregistration) {
    auto r = authorize(kImpu, {{"impi", kImpi}});
    ASSERT_EQ(r.status, 200) << r.body;
    auto j = body_of(r);
    EXPECT_EQ(j.at("authorizationResult"), "FIRST_REGISTRATION");
    EXPECT_EQ(j.at("scscfSelectionAssistanceInfo").at("scscfNames").at(0), "sip:scscf." + kDomain);
    EXPECT_FALSE(j.contains("cscfServerName"));

    r = send("POST",
             kUeau,
             {{"cscfServerName", kS1},
              {"sipAuthenticationScheme", "DIGEST-AKAV1-MD5"},
              {"sipNumberAuthItems", 2}});
    ASSERT_EQ(r.status, 200) << r.body;
    j = body_of(r);
    EXPECT_EQ(j.at("impi"), kImpi);
    ASSERT_EQ(j.at("3gAkaAvs").size(), 2U);
    for (const auto& av : j.at("3gAkaAvs")) {
        const UeView ue(av);
        EXPECT_TRUE(ue.mac_ok) << "the UE would reject AUTN";
        EXPECT_EQ(av.at("xres"), aka_crypto::to_hex(ue.out.res));
        EXPECT_EQ(av.at("ck"), aka_crypto::to_hex(ue.out.ck));
        EXPECT_EQ(av.at("ik"), aka_crypto::to_hex(ue.out.ik));
    }
    EXPECT_LT(UeView(j["3gAkaAvs"][0]).sqn, UeView(j["3gAkaAvs"][1]).sqn);
    EXPECT_EQ(status(), "AUTHENTICATION_PENDING");

    r = put("INITIAL_REGISTRATION");
    ASSERT_EQ(r.status, 201) << r.body;
    EXPECT_EQ(r.headers.find("location")->second.rfind(std::string(kHss) + kUecm, 0), 0U);
    EXPECT_EQ(body_of(r).at("irsImpus"), json::array({kImpu, kTel}));
    EXPECT_EQ(put("RE_REGISTRATION").status, 200);
    EXPECT_EQ(status(), "REGISTERED");

    r = authorize(kTel); // the other identity of the set
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r),
              (json{{"authorizationResult", "SUBSEQUENT_REGISTRATION"}, {"cscfServerName", kS1}}));

    r = send("GET", kSdm + "/ims-data/location-data/server-name");
    EXPECT_EQ(body_of(r), (json{{"scscfName", kS1}})) << r.body;
    r = send("GET", kSdm + "/ims-data/profile-data");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(body_of(r).at("imsServiceProfiles").at(0).contains("ifcs"));
    EXPECT_TRUE(body_of(r).contains("chargingInfo"));
    r = send("GET", kSdm + "/ims-data/profile-data?dataset-names=CHARGING_DATA");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_FALSE(body_of(r).at("imsServiceProfiles").at(0).contains("ifcs"));
    EXPECT_TRUE(body_of(r).contains("chargingInfo"));
    EXPECT_EQ(send("GET", kSdm + "/ims-data/profile-data/ifcs").status, 200);
    EXPECT_EQ(send("GET", kSdm + "/ims-data/profile-data/charging-info").status, 200);
    r = send("GET", kSdm + "/ims-data/profile-data/priority-levels");
    EXPECT_EQ(r.status, 404);
    EXPECT_EQ(cause_of(r), "DATA_NOT_FOUND");
    // TS 29.562 5.3.2.2.2.3 (ADR-0841): an IMS AS learns the IMPI and the IMSI.
    r = send("GET", kSdm + "/identities/private-identities");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r).at("privateIdentities"),
              json::parse(R"([{"privateIdentity":")" + kImpi +
                          R"(","privateIdentityType":"IMPI"},{"privateIdentity":"999700000000101",)"
                          R"("privateIdentityType":"IMSI"}])"));
    r = send("GET", kSdm + "/identities/ims-associated-identities");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r).at("irsState"), "REGISTERED");
    EXPECT_EQ(body_of(r).at("publicIdentities").at("publicIdentities").size(), 2U);

    EXPECT_EQ(put("USER_DEREGISTRATION").status, 204);
    EXPECT_EQ(status(), "NOT_REGISTERED");
    r = send("GET", kSdm + "/ims-data/location-data/server-name");
    EXPECT_EQ(r.status, 404);
    EXPECT_EQ(cause_of(r), "DATA_NOT_FOUND");
}

// TS 29.562 5.2.2.5.2, 5.4.2.2.2: the refusals and their causes.
TEST_F(HssIms, Refusals) {
    auto r = authorize("sip:nobody@" + kDomain);
    EXPECT_EQ(r.status, 404) << r.body;
    EXPECT_EQ(cause_of(r), "USER_NOT_FOUND");
    r = authorize(kImpu, {{"impi", kOtherImpi}});
    EXPECT_EQ(r.status, 403) << r.body;
    EXPECT_EQ(cause_of(r), "IDENTITIES_DO_NOT_MATCH");
    EXPECT_EQ(authorize(kImpu, {{"visitedNetworkIdentifier", "elsewhere.org"}}).status, 403);

    r = send("POST", kUeau, {{"cscfServerName", kS1}, {"sipAuthenticationScheme", "DIGEST-HTTP"}});
    EXPECT_EQ(r.status, 501) << r.body;
    EXPECT_EQ(cause_of(r), "UNSUPPORTED_SIP_AUTHENTICATION_SCHEME");
    r = send("POST", kUeau, {{"sipAuthenticationScheme", "DIGEST-AKAV1-MD5"}});
    EXPECT_EQ(r.status, 400) << r.body;
    EXPECT_EQ(cause_of(r), "MANDATORY_IE_MISSING");
    r = put("NOT_A_TYPE");
    EXPECT_EQ(r.status, 403) << r.body;
    EXPECT_EQ(cause_of(r), "ERROR_IN_REGISTRATION_TYPE");
}

// TS 33.203 6.1.3: after a synchronisation failure the next vector follows the UE's SQN.
TEST_F(HssIms, Resynchronisation) {
    const json ask{{"cscfServerName", kS1}, {"sipAuthenticationScheme", "DIGEST-AKAV1-MD5"}};
    auto r = send("POST", kUeau, ask);
    ASSERT_EQ(r.status, 200) << r.body;
    const auto av = body_of(r).at("3gAkaAvs").at(0);
    auto resync = ask;
    resync["resynchronizationInfo"] = {{"rand", av.at("rand")}, {"auts", std::string(28, '0')}};
    r = send("POST", kUeau, resync);
    EXPECT_EQ(r.status, 403) << r.body;
    EXPECT_EQ(cause_of(r), "AUTHENTICATION_REJECTED");
    resync["resynchronizationInfo"]["auts"] = "xyz";
    EXPECT_EQ(send("POST", kUeau, resync).status, 400);

    // The UE is at a higher SQN and says so in AUTS = (SQN_MS xor AK*) || MAC-S.
    const UeView ue(av);
    const auto rand = *aka_crypto::from_hex<16>(av.at("rand").get<std::string>());
    const auto sqn_ms = *aka_crypto::from_hex<6>("ffaa00000000");
    const auto ak_star = aka_crypto::f5_star(ue.opc, ue.k, rand);
    const auto mac_s = aka_crypto::f1_star(ue.opc, ue.k, rand, sqn_ms);
    aka_crypto::Auts auts{};
    for (std::size_t i = 0; i < 6; ++i) {
        auts[i] = sqn_ms[i] ^ ak_star[i];
    }
    std::copy(mac_s.begin(), mac_s.end(), auts.begin() + 6);
    resync["resynchronizationInfo"]["auts"] = aka_crypto::to_hex(auts);
    r = send("POST", kUeau, resync);
    ASSERT_EQ(r.status, 200) << r.body;
    const UeView next(body_of(r).at("3gAkaAvs").at(0));
    EXPECT_TRUE(next.mac_ok);
    EXPECT_GT(next.sqn, sqn_ms);

    // An S-CSCF that did not send the challenge cannot resynchronise.
    resync["cscfServerName"] = kS2;
    EXPECT_EQ(send("POST", kUeau, resync).status, 403);
}

// TS 29.562 5.2.2.2.2 step 2a and 5.2.2.3.2: another S-CSCF is refused, unless it was reselected;
// then the old one is told.
TEST_F(HssIms, AReselectedServerReplacesTheOldOneWhichIsNotified) {
    Cscf cscf;
    ASSERT_EQ(put("INITIAL_REGISTRATION").status, 201);
    auto r = put("INITIAL_REGISTRATION", kS2);
    ASSERT_EQ(r.status, 403) << r.body;
    EXPECT_EQ(cause_of(r), "IDENTITY_ALREADY_REGISTERED");
    EXPECT_EQ(body_of(r).at("scscfServerName"), kS1);

    ASSERT_EQ(put("INITIAL_REGISTRATION", kS2, true).status, 201);
    const auto note = cscf.next("/dereg");
    ASSERT_FALSE(note.is_null()) << "the old S-CSCF was not notified";
    EXPECT_EQ(note.at("deregReason").at("reasonCode"), "NEW_SERVER_ASSIGNED");
    EXPECT_EQ(note.at("impi"), kImpi);
}

// TS 29.562 5.3.2.3 to 5.3.2.5: subscribe, be notified, modify, unsubscribe.
TEST_F(HssIms, SdmSubscriptionReportsTheRegistrationStatus) {
    Cscf cscf;
    const json sub{
        {"nfInstanceId", nf_test::kTestAfInstanceId},
        {"callbackReference", Cscf::url("/sdm")},
        {"monitoredResourceUris", json::array({kHss + kSdm + "/ims-data/registration-status"})}};
    auto r = send("POST", kSdm + "/subscriptions", sub);
    ASSERT_EQ(r.status, 201) << r.body;
    const auto path = r.headers.find("location")->second.substr(std::string(kHss).size());

    ASSERT_EQ(put("INITIAL_REGISTRATION").status, 201);
    const auto note = cscf.next("/sdm");
    ASSERT_FALSE(note.is_null()) << "no data change notification";
    const auto& item = note.at("notifyItems").at(0);
    EXPECT_EQ(item.at("resourceId"), sub["monitoredResourceUris"][0]);
    EXPECT_EQ(item.at("changes").at(0).at("newValue"), "REGISTERED");

    const json patch = json::array(
        {{{"op", "replace"}, {"path", "/callbackReference"}, {"value", Cscf::url("/other")}}});
    EXPECT_EQ(send("PATCH", path, patch).status, 415);
    EXPECT_EQ(send("PATCH", path, patch, "application/json-patch+json").status, 204);
    EXPECT_EQ(send("DELETE", path).status, 204);
    r = send("DELETE", path);
    EXPECT_EQ(r.status, 404);
    EXPECT_EQ(cause_of(r), "CONTEXT_NOT_FOUND");

    auto other = sub;
    other["monitoredResourceUris"] = json::array({kHss + kSdm + "/repository-data"});
    r = send("POST", kSdm + "/subscriptions", other);
    EXPECT_EQ(r.status, 501) << r.body;
    EXPECT_EQ(cause_of(r), "UNSUPPORTED_RESOURCE_URI");
}

// TS 29.562 5.2.2.6 to 5.2.2.8.
TEST_F(HssIms, RestorationInformation) {
    const auto path = kUecm + "impu-" + kImpu + "/scscf-registration/scscf-restoration-info";
    const json info{{"scscfRestorationInfoRequest",
                     {{"userName", kImpi},
                      {"restorationInfo",
                       json::array({{{"path", "<sip:pcscf." + kDomain + ";lr>"},
                                     {"contact", "<sip:101@[2001:db8::1]>"}}})}}}};
    ASSERT_EQ(put("INITIAL_REGISTRATION").status, 201);
    EXPECT_EQ(send("GET", path).status, 404);
    auto r = send("PUT", path, info);
    ASSERT_EQ(r.status, 201) << r.body;
    EXPECT_EQ(send("PUT", path, info).status, 204);
    r = send("GET", path);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r).at("scscfRestorationInfoResponse").at(0).at("userName"), kImpi);
    EXPECT_EQ(send("DELETE", path).status, 204);
    EXPECT_EQ(send("DELETE", path).status, 404);
}

// N72, TS 29.562 5.3.2.2.8, 5.3.2.7.2, 5.3.2.7.3 (ADR-0925), sequence numbers as TS 29.328 6.1.2.1.
TEST_F(HssIms, RepositoryData) {
    const auto list = kSdm + "/repository-data";
    const auto one = list + "/other%20service";
    // From the configuration, for the DCSF: base64 of the JSON there.
    auto r = send("GET", list + "/data-channel");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(body_of(r).at("sequenceNumber"), 0);
    const auto configured = body_of(r);

    r = send("GET", one);
    EXPECT_EQ(r.status, 404);
    EXPECT_EQ(cause_of(r), "DATA_NOT_FOUND");
    r = send("PUT", one, {{"sequenceNumber", 0}, {"serviceData", "AAEC"}});
    ASSERT_EQ(r.status, 201) << r.body;
    const auto location = r.headers.find("location");
    ASSERT_NE(location, r.headers.end());
    EXPECT_TRUE(location->second.starts_with(kHss)) << location->second;
    EXPECT_TRUE(location->second.ends_with("/repository-data/other%20service"));

    r = send("PUT", one, {{"sequenceNumber", 0}, {"serviceData", "AwQF"}});
    EXPECT_EQ(r.status, 409) << "a second creation";
    EXPECT_EQ(cause_of(r), "OUT_OF_SYNC");
    EXPECT_EQ(send("PUT", one, {{"sequenceNumber", 2}, {"serviceData", "AwQF"}}).status, 409);
    const json changed{{"sequenceNumber", 1}, {"serviceData", "AwQF"}};
    EXPECT_EQ(send("PUT", one, changed).status, 200);
    EXPECT_EQ(body_of(send("GET", one)), changed);

    r = send("PUT", one, {{"sequenceNumber", 2}, {"serviceData", "*"}});
    EXPECT_EQ(r.status, 400) << "not base64";
    EXPECT_EQ(cause_of(r), "MANDATORY_IE_INCORRECT");
    r = send("PUT", one, {{"sequenceNumber", 2}, {"serviceData", std::string(65540, 'A')}});
    EXPECT_EQ(r.status, 413);
    EXPECT_EQ(cause_of(r), "TOO_MUCH_DATA");

    r = send("GET", list + "?service-indications=data-channel,other%20service,none");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(
        body_of(r),
        (json{{"repositoryDataMap", {{"data-channel", configured}, {"other service", changed}}}}));
    EXPECT_EQ(send("GET", list + "?service-indications=none").status, 404);
    r = send("GET", list);
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(cause_of(r), "MANDATORY_QUERY_PARAM_MISSING");

    EXPECT_EQ(send("DELETE", one).status, 204);
    r = send("DELETE", one);
    EXPECT_EQ(r.status, 404);
    EXPECT_EQ(cause_of(r), "DATA_NOT_FOUND");
    for (const std::string who : {"impu-sip:nobody@" + kDomain, "impi-" + kImpi}) {
        r = send("GET", "/nhss-ims-sdm/v1/" + who + "/repository-data/data-channel");
        EXPECT_EQ(r.status, 404) << who;
        EXPECT_EQ(cause_of(r), "USER_NOT_FOUND") << who;
    }
}

} // namespace
