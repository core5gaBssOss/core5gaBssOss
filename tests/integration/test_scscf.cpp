// ADR-0824: registration with IMS AKA through real nrf, hss and scscf processes: SIP over UDP and
// TCP to the S-CSCF, TLS 1.3 + mTLS HTTP/2 with NRF-issued tokens to the HSS. This test plays the
// P-CSCF and the UE, whose USIM computes RES, CK and IK from the configured K and OP.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/tls_config.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

#include "ims_sip/endpoint.hpp"
#include "scscf_test_ue.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
using namespace scscf_test;
namespace http2 = sbi_core::http2;

constexpr const char* kHss = "https://127.0.0.1:7828";
constexpr const char* kScscf = "https://127.0.0.1:7829";

class Pcscf {
public:
    explicit Pcscf(bool udp)
        : udp_(udp), endpoint_({.name = "test-pcscf", .address = "127.0.0.1", .port = 25480},
                               [this](std::unique_ptr<resip::SipMessage> m) {
                                   {
                                       const std::scoped_lock lock(mutex_);
                                       received_.push_back(std::move(m));
                                   }
                                   cv_.notify_all();
                               }) {}
    std::unique_ptr<resip::SipMessage> exchange(std::unique_ptr<resip::SipMessage> request) {
        send(std::move(request));
        return next();
    }
    void send(std::unique_ptr<resip::SipMessage> request) {
        endpoint_.send_to(std::move(request),
                          resip::Uri(resip::Data(std::string("sip:127.0.0.1:6060;transport=") +
                                                 (udp_ ? "udp" : "tcp"))));
    }
    void reply(const resip::SipMessage& request, int code) {
        endpoint_.send(
            std::unique_ptr<resip::SipMessage>(resip::Helper::makeResponse(request, code)));
    }
    std::unique_ptr<resip::SipMessage> next() {
        std::unique_lock lock(mutex_);
        if (!cv_.wait_for(lock, 20s, [this] { return !received_.empty(); })) {
            return nullptr;
        }
        auto response = std::move(received_.front());
        received_.pop_front();
        return response;
    }

private:
    bool udp_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::unique_ptr<resip::SipMessage>> received_;
    ims_sip::Endpoint endpoint_; // last: its handler uses the members above
};

// The USIM: checks AUTN's MAC and returns RES, CK and IK.
struct Usim {
    aka_crypto::Key128 k = *aka_crypto::from_hex<16>("465b5ce8b199b49faa5f0a2ee238a6bc");
    aka_crypto::Key128 opc =
        aka_crypto::derive_opc(k, *aka_crypto::from_hex<16>("cdc202d5123e20f62b6d676ac72cb318"));
    aka_crypto::F2345Output out{};
    bool mac_ok = false;

    explicit Usim(const resip::SipMessage& challenge) {
        const auto nonce = ims_sip::parse_aka_nonce(
            challenge.header(resip::h_WWWAuthenticates).front().param(resip::p_nonce).c_str());
        if (!nonce) {
            return;
        }
        const auto& [rand, autn] = *nonce;
        out = aka_crypto::f2345(opc, k, rand);
        aka_crypto::Sqn sqn{};
        for (std::size_t i = 0; i < sqn.size(); ++i) {
            sqn[i] = autn[i] ^ out.ak[i];
        }
        const auto mac = aka_crypto::f1(opc, k, rand, sqn, aka_crypto::Amf{autn[6], autn[7]});
        mac_ok = std::equal(mac.begin(), mac.end(), autn.begin() + 8);
    }
};

class Scscf : public ::testing::TestWithParam<bool> {
protected:
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess hss_{HSS_PATH};
    nf_test::SpawnedProcess scscf_{SCSCF_PATH};
    http2::Client client_{http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                           .key_path = CERTS_DIR "/af/key.pem",
                                           .ca_path = CERTS_DIR "/ca/ca.crt"}};
    Pcscf pcscf_{GetParam()};
    Ue ue_;

    void SetUp() override {
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777)) << "nrf not listening";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7828)) << "hss not listening";
        ASSERT_TRUE(nf_test::wait_tcp_listening(7829)) << "scscf not listening";
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready([this] { return status() == "NOT_REGISTERED"; }, 15s))
            << "hss never answered an authorized request";
        // The S-CSCF has its token once it can fetch a vector.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto r = pcscf_.exchange(ue_.request("no"));
                return r && code(*r) == 401;
            },
            15s))
            << "scscf never challenged";
        ue_.call_id = "call-2";
    }
    json get(const std::string& path) {
        http2::ClientRequest request;
        request.method = "GET";
        request.url = kHss + path;
        const auto r = client_.send(request);
        return r ? json::parse(r->body, nullptr, false) : json();
    }
    std::string status() {
        const auto j = get("/nhss-ims-sdm/v1/impu-" + kImpu + "/ims-data/registration-status");
        return j.is_object() ? j.value("imsUserStatus", "") : "";
    }
    std::unique_ptr<resip::SipMessage> register_fully() {
        const auto challenge = pcscf_.exchange(ue_.request("no"));
        if (!challenge || code(*challenge) != 401) {
            return nullptr;
        }
        const Usim usim(*challenge);
        EXPECT_TRUE(usim.mac_ok);
        return pcscf_.exchange(ue_.answer(
            *challenge, {usim.out.res.begin(), usim.out.res.end()}, usim.out.ik, usim.out.ck));
    }
};

// TS 23.228 5.2.2.3 (registration), 5.2.2.4 (re-registration) and 5.3.1 (mobile-initiated
// deregistration), from the S-CSCF's side.
TEST_P(Scscf, RegistersReRegistersAndDeregistersAUser) {
    auto r = register_fully();
    ASSERT_TRUE(r);
    ASSERT_EQ(code(*r), 200);
    EXPECT_TRUE(r->exists(resip::h_ServiceRoutes));
    EXPECT_TRUE(r->exists(resip::h_PAssociatedUris));
    EXPECT_EQ(status(), "REGISTERED");

    r = pcscf_.exchange(ue_.request("yes"));
    ASSERT_TRUE(r);
    EXPECT_EQ(code(*r), 200);

    ue_.expires = 0;
    r = pcscf_.exchange(ue_.request("yes"));
    ASSERT_TRUE(r);
    EXPECT_EQ(code(*r), 200);
    EXPECT_EQ(status(), "NOT_REGISTERED");
}

TEST_P(Scscf, RefusesAUserWithTheWrongKey) {
    const auto challenge = pcscf_.exchange(ue_.request("no"));
    ASSERT_TRUE(challenge);
    const Usim usim(*challenge);
    auto res = std::vector<std::uint8_t>(usim.out.res.begin(), usim.out.res.end());
    res[0] ^= 1;
    const auto r = pcscf_.exchange(ue_.answer(*challenge, res, usim.out.ik, usim.out.ck));
    ASSERT_TRUE(r);
    EXPECT_EQ(code(*r), 403);
    EXPECT_EQ(status(), "NOT_REGISTERED");
}

// The P-CSCF subscribes to the registration state (TS 24.229 5.2.3) and sees the user leave.
TEST_P(Scscf, TellsTheSubscriberWhatHappensToTheRegistration) {
    ASSERT_EQ(code(*register_fully()), 200);
    const std::string me = "sip:pcscf@127.0.0.1:25480";
    pcscf_.send(ue_.subscribe(ue_.hop, me + (GetParam() ? "" : ";transport=tcp")));
    // The response and the first NOTIFY may arrive in either order.
    std::unique_ptr<resip::SipMessage> notify;
    for (int i = 0; i < 2; ++i) {
        auto m = pcscf_.next();
        ASSERT_TRUE(m);
        if (m->isRequest()) {
            notify = std::move(m);
        } else {
            EXPECT_EQ(code(*m), 200);
        }
    }
    ASSERT_TRUE(notify);
    ASSERT_EQ(notify->method(), resip::NOTIFY);
    EXPECT_EQ(notify->header(resip::h_SubscriptionState).value(), "active");
    pcscf_.reply(*notify, 200);

    ue_.expires = 0;
    pcscf_.send(ue_.request("yes"));
    notify.reset();
    for (int i = 0; i < 2; ++i) {
        auto m = pcscf_.next();
        ASSERT_TRUE(m);
        if (m->isRequest()) {
            notify = std::move(m);
        } else {
            EXPECT_EQ(code(*m), 200);
        }
    }
    ASSERT_TRUE(notify);
    pcscf_.reply(*notify, 200);
    EXPECT_EQ(notify->header(resip::h_SubscriptionState).value(), "terminated");
    const std::string body = notify->getContents()->getBodyData().c_str();
    EXPECT_NE(body.find("state=\"terminated\" event=\"unregistered\""), std::string::npos) << body;
}

// The HSS's DeregistrationNotification: no access token needed (TS 33.501 13.4.1.0).
TEST_P(Scscf, TheHssCallbackEndsARegistration) {
    ASSERT_EQ(code(*register_fully()), 200);
    http2::Client hss(http2::TlsConfig{.cert_path = CERTS_DIR "/hss/cert.pem",
                                       .key_path = CERTS_DIR "/hss/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt"});
    http2::ClientRequest note;
    note.method = "POST";
    note.url = std::string(kScscf) + "/callbacks/ims-deregistration";
    note.headers.emplace("content-type", "application/json");
    note.body = "{}";
    auto answer = hss.send(note);
    ASSERT_TRUE(answer);
    EXPECT_EQ(answer->status, 400);
    note.body = json{
        {"deregReason", {{"reasonCode", "PERMANENT_TERMINATION"}, {"reasonText", "test"}}},
        {"impi",
         kImpi}}.dump();
    answer = hss.send(note);
    ASSERT_TRUE(answer);
    EXPECT_EQ(answer->status, 204);
    const auto r = pcscf_.exchange(ue_.request("yes"));
    ASSERT_TRUE(r);
    EXPECT_EQ(code(*r), 500); // no longer registered here
}

TEST_P(Scscf, OtherMethodsAreNotAllowedYet) {
    auto m = ue_.request("no");
    m->header(resip::h_RequestLine).method() = resip::OPTIONS;
    m->header(resip::h_CSeq).method() = resip::OPTIONS;
    const auto r = pcscf_.exchange(std::move(m));
    ASSERT_TRUE(r);
    EXPECT_EQ(code(*r), 405);
    EXPECT_EQ(r->header(resip::h_Allows).front().value(), "REGISTER");
}

// "integrity-protected" says the P-CSCF checked the UE, so it counts only from a trusted address.
TEST(ScscfTrust, SipFromOutsideTheTrustedNetworksIsForbidden) {
    const auto path = std::filesystem::path(::testing::TempDir()) / "scscf-untrusted.json";
    {
        std::ifstream in(CONFIG_DIR "/scscf.json");
        auto config = json::parse(in);
        config["sip_trusted_networks"] = json::array({"10.0.0.0/8"});
        std::ofstream(path) << config.dump();
    }
    setenv("SCSCF_CONFIG_FILE", path.c_str(), 1);
    const nf_test::SpawnedProcess scscf(SCSCF_PATH);
    unsetenv("SCSCF_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7829));
    Pcscf outsider(true);
    Ue ue;
    const auto r = outsider.exchange(ue.request("yes"));
    ASSERT_TRUE(r);
    EXPECT_EQ(code(*r), 403); // a trusted sender gets 500 here: no such registration
}

INSTANTIATE_TEST_SUITE_P(Transport, Scscf, ::testing::Bool(), [](const auto& test_info) {
    return test_info.param ? "Udp" : "Tcp";
});

} // namespace
