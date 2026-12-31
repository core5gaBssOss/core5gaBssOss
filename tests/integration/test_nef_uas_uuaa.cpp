// ADR-0798: UUAA relayed by the NEF (UAS NF) to a USS. Real nrf + nef processes, an in-process
// USS test double (uss_test_double.hpp, TS29255_Naf_Authentication.yaml) and an in-process
// consumer notification endpoint standing in for the AMF.
//   - TS 23.256 V19.5.0 5.2.2.2 steps 2-6 (UUAA-MM): multi round trip, final AUTH_SUCCESS.
//   - TS 29.256 V19.4.0 5.2.2.2.1 2b and table 6.1.7.3-1: USS rejection -> 403
//     AUTHENTICATION_FAILURE with uasResourceRelease; no USS answer -> 504 PEER_NOT_RESPONDING.
//   - TS 29.256 5.2.2.3.1 (AuthNotify): the USS's REVOKE reaches the consumer as notifType REVOKE
//     with the NEF's notifyCorrId; the UUAA context is then removed.
//   - Not configured USS -> 403 SERVICE_NOT_ALLOWED (this project's choice, ADR-0798).
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "oauth2_enforcement.hpp"
#include "spawn_guard.hpp"
#include "uss_test_double.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
constexpr const char* kNef = "https://127.0.0.1:7790";
constexpr const char* kUssFqdn = "uss.example.test";
constexpr const char* kGpsi = "msisdn-447700900123";
constexpr const char* kSlId = "caa-uav-0001";

// Stands in for the AMF's Notification Endpoint (TS 23.256 5.2.2.2 step 2).
class ConsumerEndpoint {
public:
    ConsumerEndpoint() : server_(ioc_, "127.0.0.1", 0, nf_test::UssTestDouble::tls()) {
        server_.add_route(
            "POST",
            "/amf-uuaa-notify",
            [this](const sbi_core::http2::Request& req) {
                const std::lock_guard lock(mutex_);
                bodies_.push_back(json::parse(req.body, nullptr, false));
                sbi_core::http2::Response r;
                r.status = 204;
                return r;
            },
            sbi_core::http2::RouteAuth::None);
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~ConsumerEndpoint() {
        ioc_.stop();
        thread_.join();
    }
    ConsumerEndpoint(const ConsumerEndpoint&) = delete;
    ConsumerEndpoint& operator=(const ConsumerEndpoint&) = delete;
    std::string uri() const {
        return "https://127.0.0.1:" + std::to_string(server_.local_port()) + "/amf-uuaa-notify";
    }
    std::vector<json> bodies() const {
        const std::lock_guard lock(mutex_);
        return bodies_;
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::thread thread_;
    mutable std::mutex mutex_;
    std::vector<json> bodies_;
};

class NefUasUuaa : public ::testing::Test {
protected:
    nf_test::UssTestDouble uss_;
    ConsumerEndpoint amf_;
    std::unique_ptr<nf_test::SpawnedProcess> nrf_;
    std::unique_ptr<nf_test::SpawnedProcess> nef_;
    sbi_core::http2::Client client_ = nf_test::oauth2_test_client();

    void SetUp() override {
        // Configuration, not code (ADR-0798): only the FQDN map; no default USS.
        ::setenv("NEF_USS_BASE_URLS", json{{kUssFqdn, uss_.base()}}.dump().c_str(), 1);
        ::setenv("NEF_USS_DEFAULT_BASE_URL", "", 1);
        ::setenv("NEF_USS_CERTIFICATE_NAMES", json{{uss_.base(), "hello-nf"}}.dump().c_str(), 1);
        ::setenv("NEF_USS_RESPONSE_TIMEOUT_MS", "1500", 1);
        nrf_ = std::make_unique<nf_test::SpawnedProcess>(NRF_PATH);
        ASSERT_GT(nrf_->pid(), 0);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
        nef_ = std::make_unique<nf_test::SpawnedProcess>(NEF_PATH);
        ASSERT_GT(nef_->pid(), 0);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7790));
        token_ = nf_test::oauth2_test_token(client_, "nnef-authentication", "NEF");
        ASSERT_FALSE(token_.empty());
    }
    void TearDown() override {
        nef_.reset();
        nrf_.reset();
        ::unsetenv("NEF_USS_BASE_URLS");
        ::unsetenv("NEF_USS_DEFAULT_BASE_URL");
        ::unsetenv("NEF_USS_CERTIFICATE_NAMES");
        ::unsetenv("NEF_USS_RESPONSE_TIMEOUT_MS");
    }

    // Nnef_Authentication AuthenticateAuthorize as the AMF, multipart/related with one AA payload.
    sbi_core::http2::ClientResponse authenticate(const json& info, const std::string& payload) {
        sbi_core::multipart::Part root;
        root.content_type = "application/json";
        root.body = info.dump();
        sbi_core::multipart::Part bin;
        bin.content_type = "application/octet-stream";
        bin.content_id = "aa1";
        bin.body = payload;
        auto e = sbi_core::multipart::encode({root, bin});
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(kNef) + "/nnef-authentication/v1/uav-authentications";
        req.headers.emplace("authorization", "Bearer " + token_);
        req.headers.emplace("content-type", e.content_type_header);
        req.body = e.body;
        auto resp = client_.send(req);
        return resp.has_value() ? *resp : sbi_core::http2::ClientResponse{};
    }

    json uav_auth_info(bool with_address) const {
        json info{{"gpsi", kGpsi},
                  {"serviceLevelId", kSlId},
                  {"nfType", "AMF"},
                  {"authNotificationURI", amf_.uri()},
                  {"authContainer", json::array({{{"authMsgPayload", {{"contentId", "aa1"}}}}})}};
        if (with_address) {
            info["authServerAddress"] = kUssFqdn;
        }
        return info;
    }

    static json root_of(const sbi_core::http2::ClientResponse& r) {
        std::string ct;
        for (const auto& [k, v] : r.headers) {
            if (k == "content-type" || k == "Content-Type") {
                ct = v;
            }
        }
        if (sbi_core::multipart::is_multipart_related(ct)) {
            auto parts = sbi_core::multipart::parse(ct, r.body);
            return parts.has_value() && !parts->empty()
                       ? json::parse((*parts)[0].body, nullptr, false)
                       : json();
        }
        return json::parse(r.body, nullptr, false);
    }

    std::string token_;
};

} // namespace

TEST_F(NefUasUuaa, TwoRoundTripsToTheUssThenAuthSuccessWithTheNefsNotifyCorrId) {
    int round = 0;
    uss_.set_script([&round](const nf_test::UssTestDouble::Received& r) {
        ++round;
        json answer{{"gpsi", r.root.value("gpsi", "")}, {"serviceLevelId", kSlId}};
        if (round == 1) { // intermediate: an AA message, no result
            answer["authContainer"] = json::array({{{"authMsgPayload", {{"contentId", "u1"}}}}});
            return nf_test::UssTestDouble::multipart_response(200, answer, "u1", "challenge");
        }
        answer["authContainer"] = json::array(
            {{{"authMsgPayload", {{"contentId", "u2"}}}, {"authResult", "AUTH_SUCCESS"}}});
        answer["authProfIndex"] = "prof-7";
        return nf_test::UssTestDouble::multipart_response(200, answer, "u2", "welcome");
    });

    auto first = authenticate(uav_auth_info(true), "uuaa-request");
    ASSERT_EQ(first.status, 200) << first.body;
    const auto r1 = root_of(first);
    EXPECT_EQ(r1.value("gpsi", ""), kGpsi);
    EXPECT_FALSE(r1.contains("notifyCorrId")) << "intermediate round trip: " << r1.dump();
    EXPECT_NE(first.body.find("challenge"), std::string::npos) << "the USS's AA message is relayed";

    // Intermediate messages carry no authServerAddress (TS 29.256 5.2.2.2.1): the ongoing USS.
    auto second = authenticate(uav_auth_info(false), "uuaa-response");
    ASSERT_EQ(second.status, 200) << second.body;
    const auto r2 = root_of(second);
    ASSERT_TRUE(r2.contains("notifyCorrId")) << r2.dump();
    EXPECT_EQ(r2["authContainer"][0].value("authResult", ""), "AUTH_SUCCESS");
    EXPECT_EQ(r2.value("authProfIndex", ""), "prof-7");
    EXPECT_FALSE(r2.contains("authSessAmbr")) << "not mapped, disclosed";

    const auto got = uss_.received();
    ASSERT_EQ(got.size(), 2U);
    for (const auto& r : got) { // TS29255 UAVAuthInfo as the USS sees it
        EXPECT_EQ(r.root.value("gpsi", ""), kGpsi);
        EXPECT_EQ(r.root.value("serviceLevelId", ""), kSlId);
        EXPECT_EQ(r.root.value("notifyUri", ""),
                  std::string("https://127.0.0.1:7790/nnef-callback/v1/uav-auth-notify"));
        EXPECT_EQ(r.root.value("notifyCorrId", ""), r2.value("notifyCorrId", ""));
        EXPECT_FALSE(r.root.contains("authServerAddress")) << "a TS 29.256 attribute";
        EXPECT_FALSE(r.root.contains("nfType")) << "a TS 29.256 attribute";
        ASSERT_EQ(r.binary_parts.size(), 1U);
        EXPECT_EQ(r.binary_parts[0].content_id.value_or(""), "aa1");
    }
    EXPECT_EQ(got[0].binary_parts[0].body, "uuaa-request");
    EXPECT_EQ(got[1].binary_parts[0].body, "uuaa-response");

    // TS 33.256 5.2.1.5 step 2: another holder of a certificate of this CA may not, with the
    // correlation ID or without it.
    for (const bool with_id : {true, false}) {
        json stranger{{"gpsi", kGpsi}, {"serviceLevelId", kSlId}, {"notifyType", "REVOKE"}};
        if (with_id) {
            stranger["notifyCorrId"] = r2.value("notifyCorrId", "");
        }
        EXPECT_EQ(
            nf_test::UssTestDouble::notify(got[0].root.value("notifyUri", ""), stranger, {}, "smf")
                .status,
            404);
    }
    EXPECT_TRUE(amf_.bodies().empty());

    // TS 29.256 5.2.2.3.1: the USS revokes; the consumer gets AuthNotification REVOKE.
    const auto notify =
        nf_test::UssTestDouble::notify(got[0].root.value("notifyUri", ""),
                                       json{{"gpsi", kGpsi},
                                            {"serviceLevelId", kSlId},
                                            {"notifyCorrId", r2.value("notifyCorrId", "")},
                                            {"notifyType", "REVOKE"}});
    EXPECT_EQ(notify.status, 204) << notify.body;
    const auto seen = amf_.bodies();
    ASSERT_EQ(seen.size(), 1U);
    EXPECT_EQ(seen[0].value("notifType", ""), "REVOKE");
    EXPECT_EQ(seen[0].value("notifyCorrId", ""), r2.value("notifyCorrId", ""));
    EXPECT_EQ(seen[0].value("gpsi", ""), kGpsi);
    EXPECT_EQ(seen[0].value("serviceLevelId", ""), kSlId);

    // The context is gone after the revocation.
    const auto again =
        nf_test::UssTestDouble::notify(got[0].root.value("notifyUri", ""),
                                       json{{"gpsi", kGpsi},
                                            {"serviceLevelId", kSlId},
                                            {"notifyCorrId", r2.value("notifyCorrId", "")},
                                            {"notifyType", "REVOKE"}});
    EXPECT_EQ(again.status, 404) << again.body;
}

TEST_F(NefUasUuaa, AUssRejectionIsA403AuthenticationFailureWithUasResourceRelease) {
    uss_.set_script([](const nf_test::UssTestDouble::Received&) {
        sbi_core::http2::Response r;
        r.status = 403;
        r.headers.emplace("content-type", "application/problem+json");
        r.body = json{{"status", 403}, {"cause", "FAILED_AUTH"}, {"uasResRelInd", true}}.dump();
        return r;
    });
    auto resp = authenticate(uav_auth_info(true), "uuaa-request");
    ASSERT_EQ(resp.status, 403) << resp.body;
    const auto body = json::parse(resp.body, nullptr, false);
    EXPECT_EQ(body["error"].value("cause", ""), "AUTHENTICATION_FAILURE");
    EXPECT_EQ(body.value("uasResourceRelease", false), true);
}

TEST_F(NefUasUuaa, NoAnswerFromTheUssIsA504PeerNotResponding) {
    uss_.set_script([](const nf_test::UssTestDouble::Received&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(3000)); // > the 1500 ms configured
        return sbi_core::http2::Response::json(200, "{}");
    });
    auto resp = authenticate(uav_auth_info(true), "uuaa-request");
    ASSERT_EQ(resp.status, 504) << resp.body;
    EXPECT_EQ(json::parse(resp.body)["error"].value("cause", ""), "PEER_NOT_RESPONDING");
}

TEST_F(NefUasUuaa, AnUnconfiguredUssIsA403ServiceNotAllowedAndTheUssIsNotCalled) {
    auto info = uav_auth_info(true);
    info["authServerAddress"] = "unknown-uss.example.test";
    auto resp = authenticate(info, "uuaa-request");
    ASSERT_EQ(resp.status, 403) << resp.body;
    EXPECT_EQ(json::parse(resp.body)["error"].value("cause", ""), "SERVICE_NOT_ALLOWED");
    EXPECT_TRUE(uss_.received().empty());
}
