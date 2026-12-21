// ADR-0825: the I-CSCF between real nrf, hss and scscf processes. This test plays the P-CSCF and
// the UE; for calls, which the S-CSCF does not serve yet, it plays the S-CSCF too.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/tls_config.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

#include "aka_crypto/milenage.hpp"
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

using Message = std::unique_ptr<resip::SipMessage>;

class Peer {
public:
    explicit Peer(std::uint16_t port)
        : endpoint_({.name = "test-peer", .address = "127.0.0.1", .port = port}, [this](Message m) {
              {
                  const std::scoped_lock lock(mutex_);
                  received_.push_back(std::move(m));
              }
              cv_.notify_all();
          }) {}
    void to_icscf(Message m, bool udp = true) {
        endpoint_.send_to(std::move(m),
                          resip::Uri(resip::Data(std::string("sip:127.0.0.1:6061;transport=") +
                                                 (udp ? "udp" : "tcp"))));
    }
    void reply(const resip::SipMessage& request, int status) {
        endpoint_.send(Message(resip::Helper::makeResponse(request, status)));
    }
    void cancel(const resip::Data& id) { endpoint_.cancel(id); }
    Message next(std::chrono::seconds wait = 20s) { // 100 Trying is of no interest
        std::unique_lock lock(mutex_);
        while (cv_.wait_for(lock, wait, [this] { return !received_.empty(); })) {
            auto m = std::move(received_.front());
            received_.pop_front();
            if (!m->isResponse() || code(*m) != 100) {
                return m;
            }
        }
        return nullptr;
    }
    Message exchange(Message m, bool udp) {
        to_icscf(std::move(m), udp);
        return next();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Message> received_;
    ims_sip::Endpoint endpoint_; // last: its handler uses the members above
};

// The UE's answer to a challenge: RES, IK and CK from the K and OP of config/hss.json.
Message answered(Ue& ue, const resip::SipMessage& challenge) {
    const auto k = *aka_crypto::from_hex<16>("465b5ce8b199b49faa5f0a2ee238a6bc");
    const auto opc =
        aka_crypto::derive_opc(k, *aka_crypto::from_hex<16>("cdc202d5123e20f62b6d676ac72cb318"));
    const auto nonce = ims_sip::parse_aka_nonce(
        challenge.header(resip::h_WWWAuthenticates).front().param(resip::p_nonce).c_str());
    if (!nonce) {
        return nullptr;
    }
    const auto& [rand, autn] = *nonce;
    const auto out = aka_crypto::f2345(opc, k, rand);
    return ue.answer(challenge, {out.res.begin(), out.res.end()}, out.ik, out.ck);
}

Message call(const std::string& uri) {
    auto m = std::make_unique<resip::SipMessage>();
    m->header(resip::h_RequestLine) = resip::RequestLine(resip::INVITE);
    m->header(resip::h_RequestLine).uri() = resip::Uri(resip::Data(uri));
    m->header(resip::h_To) = resip::NameAddr(resip::Data("<" + uri + ">"));
    m->header(resip::h_From) = resip::NameAddr(resip::Data("<sip:caller@visited.test>"));
    m->header(resip::h_From).param(resip::p_tag) = resip::Helper::computeTag(8);
    m->header(resip::h_CallId).value() = resip::Helper::computeCallId();
    m->header(resip::h_CSeq).method() = resip::INVITE;
    m->header(resip::h_CSeq).sequence() = 1;
    m->header(resip::h_MaxForwards).value() = 70;
    m->header(resip::h_Vias).push_back(resip::Via());
    m->header(resip::h_Contacts)
        .push_back(resip::NameAddr(resip::Data("<sip:caller@127.0.0.1:25480>")));
    return m;
}

class ConfigFile { // config/icscf.json with changes, for the next process started
public:
    explicit ConfigFile(const json& changes) {
        const auto path = std::filesystem::path(::testing::TempDir()) / "icscf-test.json";
        std::ifstream in(CONFIG_DIR "/icscf.json");
        auto config = json::parse(in);
        config.merge_patch(changes);
        std::ofstream(path) << config.dump();
        setenv("ICSCF_CONFIG_FILE", path.c_str(), 1);
    }
    ~ConfigFile() { unsetenv("ICSCF_CONFIG_FILE"); }
    ConfigFile(const ConfigFile&) = delete;
    ConfigFile& operator=(const ConfigFile&) = delete;
};

std::string hss_status(http2::Client& client) {
    http2::ClientRequest request;
    request.method = "GET";
    request.url =
        "https://127.0.0.1:7828/nhss-ims-sdm/v1/impu-" + kImpu + "/ims-data/registration-status";
    const auto r = client.send(request);
    const auto j = r ? json::parse(r->body, nullptr, false) : json();
    return j.is_object() ? j.value("imsUserStatus", "") : "";
}

http2::TlsConfig af_tls() {
    return {.cert_path = CERTS_DIR "/af/cert.pem",
            .key_path = CERTS_DIR "/af/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt"};
}

// TS 23.228 5.2.2.3 and 5.2.2.4, then 5.3.1: P-CSCF -> I-CSCF -> S-CSCF, both asking the HSS.
class IcscfRegistration : public ::testing::TestWithParam<bool> {};

TEST_P(IcscfRegistration, AUserRegistersAndDeregistersThroughIt) {
    const nf_test::SpawnedProcess nrf(NRF_PATH);
    const nf_test::SpawnedProcess hss(HSS_PATH);
    const nf_test::SpawnedProcess scscf(SCSCF_PATH);
    const nf_test::SpawnedProcess icscf(ICSCF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7828));
    ASSERT_TRUE(nf_test::wait_tcp_listening(6060));
    ASSERT_TRUE(nf_test::wait_tcp_listening(6061));
    http2::Client client(af_tls());
    nf_test::attach_test_tokens(client);
    Peer pcscf(25480);
    Ue ue;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto r = pcscf.exchange(ue.request("no"), GetParam());
            return r && code(*r) == 401;
        },
        20s))
        << "never challenged: the CSCFs get their tokens from the NRF first";

    ue.call_id = "call-2";
    const auto challenge = pcscf.exchange(ue.request("no"), GetParam());
    ASSERT_TRUE(challenge);
    ASSERT_EQ(code(*challenge), 401);
    EXPECT_EQ(challenge->header(resip::h_Vias).size(), 1u);
    auto response = answered(ue, *challenge);
    ASSERT_TRUE(response);
    const auto ok = pcscf.exchange(std::move(response), GetParam());
    ASSERT_TRUE(ok);
    EXPECT_EQ(code(*ok), 200);
    EXPECT_TRUE(ok->exists(resip::h_ServiceRoutes));
    EXPECT_EQ(hss_status(client), "REGISTERED");

    ue.expires = 0;
    const auto gone = pcscf.exchange(ue.request("yes"), GetParam());
    ASSERT_TRUE(gone);
    EXPECT_EQ(code(*gone), 200);
    EXPECT_EQ(hss_status(client), "NOT_REGISTERED");

    ue.expires = 3600;
    ue.impu = "sip:nobody@" + kDomain;
    const auto unknown = pcscf.exchange(ue.request("no"), GetParam());
    ASSERT_TRUE(unknown);
    EXPECT_EQ(code(*unknown), 403);
}

INSTANTIATE_TEST_SUITE_P(Transport, IcscfRegistration, ::testing::Bool(), [](const auto& i) {
    return i.param ? "Udp" : "Tcp";
});

// TS 23.228 5.7: the part of a terminating call from the entry point to the S-CSCF.
class IcscfCall : public ::testing::Test {
protected:
    static constexpr const char* kName = "sip:scscf.ims.mnc070.mcc999.3gppnetwork.org";
    ConfigFile config_{{{"scscf_response_timeout_ms", 1000},
                        {"scscfs",
                         json::array({{{"server_name", kName},
                                       {"sip_uri", "sip:127.0.0.1:25481;transport=tcp"},
                                       {"capabilities", json::array({1})}}})}}};
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess hss_{HSS_PATH};
    nf_test::SpawnedProcess icscf_{ICSCF_PATH};
    Peer caller_{25480};

    void SetUp() override {
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
        ASSERT_TRUE(nf_test::wait_tcp_listening(7828));
        ASSERT_TRUE(nf_test::wait_tcp_listening(6061));
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto r = caller_.exchange(call("sip:nobody@" + kDomain), true);
                return r && code(*r) == 404;
            },
            20s))
            << "the I-CSCF never got an answer from the HSS";
    }
};

TEST_F(IcscfCall, RingsAndIsAnswered) {
    Peer scscf(25481);
    caller_.to_icscf(call("sip:+999700000000101@" + kDomain + ";user=phone"));
    const auto invite = scscf.next();
    ASSERT_TRUE(invite);
    EXPECT_EQ(invite->header(resip::h_RequestLine).uri().toString(), "tel:+999700000000101");
    EXPECT_EQ(invite->header(resip::h_Routes).front().uri().toString(),
              resip::Data(std::string(kName) + ";lr"));
    EXPECT_EQ(invite->header(resip::h_Vias).size(), 2u);
    scscf.reply(*invite, 180);
    EXPECT_EQ(code(*caller_.next()), 180);
    scscf.reply(*invite, 200);
    EXPECT_EQ(code(*caller_.next()), 200);
}

TEST_F(IcscfCall, IsCancelledByTheCaller) {
    Peer scscf(25481);
    auto request = call(kImpu);
    const resip::Data id =
        request->header(resip::h_Vias).front().param(resip::p_branch).getTransactionId();
    caller_.to_icscf(std::move(request));
    const auto invite = scscf.next();
    ASSERT_TRUE(invite);
    scscf.reply(*invite, 180);
    EXPECT_EQ(code(*caller_.next()), 180);
    caller_.cancel(id);
    const auto cancel = scscf.next();
    ASSERT_TRUE(cancel);
    EXPECT_EQ(cancel->method(), resip::CANCEL);
    scscf.reply(*cancel, 200);
    scscf.reply(*invite, 487);
    auto last = caller_.next();
    if (last && last->method() == resip::CANCEL) { // the I-CSCF's 200 to the CANCEL
        last = caller_.next();
    }
    ASSERT_TRUE(last);
    EXPECT_EQ(code(*last), 487);
}

TEST_F(IcscfCall, GetsAnAnswerWhenTheOnlyScscfIsDown) {
    const auto r = caller_.exchange(call(kImpu), true);
    ASSERT_TRUE(r);
    EXPECT_EQ(code(*r), 504);
}

} // namespace
