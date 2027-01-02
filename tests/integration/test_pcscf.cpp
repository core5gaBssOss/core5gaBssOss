// ADR-0831, ADR-0835: a phone registers, registers again and leaves, and two phones call each
// other, through real pcscf, icscf, scscf, hss and nrf processes, over UDP and TCP. ADR-0838: a
// call gets its QoS flows from a real PCF, found through a real BSF, and is released with the PDU
// session; a scripted SMF takes the PCF's policy updates. ADR-0920: an AF is told, through a real
// NEF, HSS and IMS AS, that a call has a data channel.
//
// Here the P-CSCF runs with ipsec "off": IPsec needs CAP_NET_ADMIN and two network stacks. With
// PCSCF_TEST_GM_ADDRESS and PCSCF_TEST_UE_ADDRESS set, the test starts no process, talks to a
// P-CSCF at the first address and protects its own side with the kernel's IPsec
// (tests/integration/run_pcscf_ipsec.sh).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <resip/stack/GenericContents.hxx>
#include <resip/stack/OctetContents.hxx>
#include <set>
#include <thread>

#include "data_channel/engine.hpp"
#include "enabler_peers.hpp"
#include "pcscf_test_ue.hpp"
#include "sms_routing/sms_routing.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
using namespace pcscf;
using namespace pcscf_test;
using scscf_test::code;

std::string env(const char* name, const char* otherwise) {
    const char* value = std::getenv(name);
    return value != nullptr ? value : otherwise;
}

const bool kRemote = std::getenv("PCSCF_TEST_GM_ADDRESS") != nullptr;
const std::string kGm = env("PCSCF_TEST_GM_ADDRESS", "127.0.0.1");
const std::string kUe = env("PCSCF_TEST_UE_ADDRESS", "127.0.0.1");
constexpr std::uint16_t kGmPort = 5060;

class Network { // the IMS core, unless it runs elsewhere
public:
    // `qos`: with a BSF and a PCF. `data_channels`: with an IMS AS on ISC, a DCSF and a
    // NEF.
    // `told`: the P-CSCF's setting told_parameters (ADR-1047).
    explicit Network(bool qos = false, bool data_channels = false, const json& told = nullptr) {
        if (kRemote) {
            return;
        }
        const auto path = std::filesystem::path(::testing::TempDir()) / "pcscf-test.json";
        std::ifstream in(CONFIG_DIR "/pcscf.json");
        auto config = json::parse(in);
        config["ipsec"] = "off";
        if (told.is_object()) {
            config["told_parameters"] = told;
        }
        std::ofstream(path) << config.dump();
        setenv("PCSCF_CONFIG_FILE", path.c_str(), 1);
        // The lab's shared filter set 1 sends every originating INVITE through the IMS-GWF
        // (ADR-0841), which these tests do not run (it has its own, imsgwf_tests and
        // ChfRoCharging): without it the S-CSCF would end each call (SESSION_TERMINATED).
        const auto scscf_path =
            std::filesystem::path(::testing::TempDir()) / "pcscf-test-scscf.json";
        std::ifstream scscf_in(CONFIG_DIR "/scscf.json");
        auto scscf_config = json::parse(scscf_in);
        auto& shared_sets = scscf_config["shared_ifc_sets"];
        for (auto it = shared_sets.begin(); it != shared_sets.end();) {
            it = data_channels && it->at("id") != 1 ? std::next(it) : shared_sets.erase(it);
        }
        std::ofstream(scscf_path) << scscf_config.dump();
        setenv("SCSCF_CONFIG_FILE", scscf_path.c_str(), 1);
        std::vector<const char*> programs{NRF_PATH, HSS_PATH, SCSCF_PATH, ICSCF_PATH, PCSCF_PATH};
        std::vector<std::uint16_t> ports{7777, 7828, 6060, 6061, 6062, 5060, 7831};
        if (qos) {
            programs.insert(programs.end(), {BSF_PATH, PCF_PATH});
            ports.insert(ports.end(), {7789, 7783});
        }
        if (data_channels) {
            programs.insert(programs.end(), {IMSAS_PATH, NEF_PATH, DCSF_PATH, MF_PATH});
            ports.insert(ports.end(), {7842, 7790, 7843, 7865});
        }
        for (const auto* program : programs) {
            processes_.push_back(std::make_unique<nf_test::SpawnedProcess>(program));
        }
        unsetenv("PCSCF_CONFIG_FILE");
        unsetenv("SCSCF_CONFIG_FILE");
        for (const auto port : ports) {
            EXPECT_TRUE(nf_test::wait_tcp_listening(port)) << port;
        }
        if (qos) {
            // The PCF needs a token for the BSF when the PDU session starts.
            EXPECT_TRUE(nf_test::wait_registered("BSF", "nbsf-management"))
                << "the BSF never registered";
        }
        if (data_channels) {
            EXPECT_TRUE(nf_test::wait_registered("IMS_AS", "nimsas-ee"));
            EXPECT_TRUE(nf_test::wait_registered("HSS", "nhss-ims-ee"));
            EXPECT_TRUE(nf_test::wait_until_ready([] { return dcsf_is_known(); }, 15s))
                << "the DCSF never registered";
        }
    }

private:
    // It offers no service, so the NRF has no token to give for it.
    static bool dcsf_is_known() {
        sbi_core::http2::Client client(
            sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                       .key_path = CERTS_DIR "/af/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt"});
        nf_test::attach_test_tokens(client);
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = std::string(nf_test::kTestNrfBase) +
                  "/nnrf-disc/v1/nf-instances?target-nf-type=DCSF&requester-nf-type=AF";
        const auto resp = client.send(req);
        return resp && resp->status == 200 &&
               resp->body.find("DC_SESSION_EVENT_NOTIFICATION") != std::string::npos;
    }

    std::vector<std::unique_ptr<nf_test::SpawnedProcess>> processes_;
};

class Phone {
    std::string ue_; // first: the others use it

public:
    // `ports`: the first of the phone's own; two phones here differ in that and in their user.
    Phone(bool tcp,
          const Algorithms& algorithms,
          std::uint16_t ports = 7100,
          const std::string& user = "999700000000101",
          const std::string& ue = kUe)
        : ue_(ue), tcp_(tcp), algorithms_(algorithms), base_(ports),
          server_port_(static_cast<std::uint16_t>(ports + 50)) {
        state_.impi = user + "@" + scscf_test::kDomain;
        state_.impu = "sip:" + state_.impi;
        state_.call_id = "register-" + user;
        state_.contact = "sip:ue@" + ue_ + ":" + std::to_string(server_port_);
        if (kRemote) {
            std::vector<std::uint16_t> all{server_port_};
            for (int i = 0; i < 4; ++i) {
                all.push_back(static_cast<std::uint16_t>(base_ + i));
            }
            ipsec_ = make_kernel_ipsec(ue_, all);
        }
        server_ = std::make_unique<Socket>(ue_, server_port_, tcp);
        if (tcp) {
            server_->listen();
            state_.contact += ";transport=TCP";
        }
    }

    // The challenge to an unprotected REGISTER; nullptr if there is none.
    Message challenge() {
        fresh_ports();
        Socket plain(ue_, 0, tcp_);
        auto m = state_.request("");
        dress(*m, ue_, 5060, list(), tcp_);
        m->header(resip::h_Vias).front().param(resip::p_rport);
        if (!plain.send(encoded(*m), kGm, kGmPort)) {
            return nullptr;
        }
        auto answer = plain.receive(10s);
        return answer ? std::move(answer->message) : nullptr;
    }
    // Over the associations in use, offering new ones.
    Message protected_register() {
        auto* connection = current_.get();
        const auto through = pcscf_;
        fresh_ports();
        auto m = state_.request("");
        dress(*m, ue_, server_port_, list(), tcp_);
        return exchange(*connection, *m, through);
    }
    // Sets up the associations of a challenge, then answers it over them.
    Message answer(const resip::SipMessage& challenge) {
        const auto servers = parse_mechanisms(challenge.header(resip::h_SecurityServers));
        const auto agreed = agree({algorithms_}, servers);
        if (!agreed) {
            ADD_FAILURE() << "no Security-Server with our algorithms";
            return nullptr;
        }
        const auto secrets = usim(challenge);
        if (ipsec_) {
            protect(agreed->ue, secrets.ck, secrets.ik);
        }
        auto m = state_.answer(
            challenge, {secrets.res.begin(), secrets.res.end()}, secrets.ik, secrets.ck);
        dress(*m, ue_, server_port_, list(), tcp_);
        for (const auto& server : challenge.header(resip::h_SecurityServers)) {
            m->header(resip::h_SecurityVerifies).push_back(server);
        }
        auto fresh = std::make_unique<Socket>(ue_, ports_.port_client, tcp_);
        auto result = exchange(*fresh, *m, agreed->ue);
        current_ = std::move(fresh);
        pcscf_ = agreed->ue;
        return result;
    }
    // Sends to the protected port from a port without associations. True if anything comes back.
    bool answered_without_association() {
        Socket other(ue_, 7200, false);
        auto m = state_.request("");
        dress(*m, ue_, 7200, list());
        other.send(encoded(*m), kGm, 5062);
        return other.receive(2s).has_value();
    }
    void leave() { state_.expires = 0; }
    const SaEnd& pcscf() const { return pcscf_; }

    const std::string& user() const { return state_.impu; }
    const std::string& contact() const { return state_.contact; }
    void enroll() {
        Message first;
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] {
                first = challenge();
                return first && code(*first) == 401;
            },
            30s));
        auto ok = answer(*first);
        ASSERT_TRUE(ok);
        ASSERT_EQ(code(*ok), 200);
        service_route_ = ok->header(resip::h_ServiceRoutes);
        verify_ = first->header(resip::h_SecurityServers);
    }
    // A request over the associations in use (TS 24.229 5.1.1.5.1, 5.1.2A.1).
    Message request(resip::MethodTypes method, const std::string& to) {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(method);
        m->header(resip::h_RequestLine).uri() = resip::Uri(resip::Data(to));
        m->header(resip::h_From) = resip::NameAddr(resip::Data("<" + user() + ">"));
        m->header(resip::h_From).param(resip::p_tag) = resip::Helper::computeTag(8);
        m->header(resip::h_To) = resip::NameAddr(resip::Data("<" + to + ">"));
        m->header(resip::h_CallId).value() = resip::Helper::computeCallId();
        m->header(resip::h_CSeq).method() = method;
        m->header(resip::h_CSeq).sequence() = ++cseq_;
        m->header(resip::h_MaxForwards).value() = 70;
        m->header(resip::h_Contacts).push_back(resip::NameAddr(resip::Data("<" + contact() + ">")));
        m->header(resip::h_Routes) = service_route_;
        resip::NameAddr pcscf;
        pcscf.uri().scheme() = "sip";
        pcscf.uri().host() = resip::Data(kGm);
        pcscf.uri().port() = 5062;
        pcscf.uri().param(resip::p_lr);
        m->header(resip::h_Routes).push_front(pcscf);
        finish(*m);
        return m;
    }
    // A request in the dialog made by `invite` and its `ok`, sent by the caller or the callee.
    Message later(resip::MethodTypes method,
                  const resip::SipMessage& invite,
                  const resip::SipMessage& ok,
                  bool caller) {
        auto m = request(method, "sip:unused");
        const auto& other = caller ? ok : invite;
        m->header(resip::h_RequestLine).uri() = other.header(resip::h_Contacts).front().uri();
        const auto& from = ok.header(resip::h_From);
        const auto& to = ok.header(resip::h_To);
        m->header(resip::h_From) = caller ? from : to;
        m->header(resip::h_To) = caller ? to : from;
        m->header(resip::h_CallId) = invite.header(resip::h_CallId);
        if (method == resip::ACK) {
            m->header(resip::h_CSeq).sequence() = invite.header(resip::h_CSeq).sequence();
        }
        m->header(resip::h_Routes).clear();
        for (const auto& hop : other.header(resip::h_RecordRoutes)) {
            if (caller) {
                m->header(resip::h_Routes).push_front(hop);
            } else {
                m->header(resip::h_Routes).push_back(hop);
            }
        }
        return m;
    }
    void send(const resip::SipMessage& m) {
        EXPECT_TRUE(current_->send(encoded(m), kGm, pcscf_.port_server));
    }
    void reply(const resip::SipMessage& request, int status, const std::string& sdp = "") {
        const Message m(resip::Helper::makeResponse(request, status));
        if (!sdp.empty()) {
            m->setContents(std::make_unique<resip::GenericContents>(
                resip::Data(sdp), resip::Mime("application", "sdp")));
        }
        if (request.method() == resip::INVITE) {
            m->header(resip::h_To).param(resip::p_tag) = "callee";
            m->remove(resip::h_Contacts);
            m->header(resip::h_Contacts)
                .push_back(resip::NameAddr(resip::Data("<" + contact() + ">")));
            m->header(resip::h_RecordRoutes) = request.header(resip::h_RecordRoutes);
        }
        if (tcp_) { // on the connection of the request
            EXPECT_TRUE(incoming_ && incoming_->send(encoded(*m), kGm, 0));
        } else {
            send(*m);
        }
    }
    // The next request of this method, or final or ringing answer with this code; what is repeated
    // or provisional meanwhile is passed over.
    // `must`: a failure if nothing comes.
    Message wait_for(resip::MethodTypes method, int status = 0, bool must = true) {
        const auto end = std::chrono::steady_clock::now() + 10s;
        std::string other;
        while (std::chrono::steady_clock::now() < end) {
            if (tcp_ && !incoming_ && !(incoming_ = server_->accept(1s))) {
                continue;
            }
            auto got = (tcp_ ? *incoming_ : *server_).receive(1s);
            if (!got || !got->message) {
                continue;
            }
            // 33.203 7.1: whatever comes from the P-CSCF here leaves its client port.
            EXPECT_EQ(got->from_port, pcscf_.port_client);
            auto& m = *got->message;
            other = m.isResponse() ? std::to_string(code(m)) : m.methodStr().c_str();
            if (status == 0 ? m.isRequest() && m.method() == method
                            : m.isResponse() && code(m) == status && m.method() == method) {
                return std::move(got->message);
            }
        }
        if (!must) {
            return nullptr;
        }
        ADD_FAILURE() << user() << " never got " << resip::getMethodName(method) << ' ' << status
                      << "; the last that came: " << other;
        return nullptr;
    }

private:
    void finish(resip::SipMessage& m) {
        resip::Via via;
        via.transport() = tcp_ ? "TCP" : "UDP";
        via.sentHost() = resip::Data(ue_);
        via.sentPort() = server_port_;
        static_cast<void>(via.param(resip::p_branch).getTransactionId());
        m.header(resip::h_Vias).push_back(via);
        m.header(resip::h_SecurityVerifies) = verify_;
        m.header(resip::h_Requires).push_back(resip::Token("sec-agree"));
        m.header(resip::h_ProxyRequires).push_back(resip::Token("sec-agree"));
    }

    Mechanisms list() const { return {offer(ports_, algorithms_)}; }
    void fresh_ports() {
        ++round_;
        ports_ = {.spi_client = (0x100U * base_) + (round_ * 2),
                  .spi_server = (0x100U * base_) + 1U + (round_ * 2),
                  .port_client = static_cast<std::uint16_t>(base_ + (round_ % 4)),
                  .port_server = server_port_};
    }
    // 33.203 7.1: over UDP the answer comes from the P-CSCF's client port to our server port, over
    // TCP on the same connection.
    Message exchange(Socket& from, const resip::SipMessage& m, const SaEnd& pcscf) {
        if (!from.send(encoded(m), kGm, pcscf.port_server)) {
            return nullptr;
        }
        auto got = (tcp_ ? from : *server_).receive(10s);
        if (!got) {
            return nullptr;
        }
        EXPECT_EQ(got->from_port, tcp_ ? pcscf.port_server : pcscf.port_client);
        return std::move(got->message);
    }
    void protect(const SaEnd& pcscf, const Key128& ck, const Key128& ik) {
        const auto add = [&](bool to_us, bool from_server) {
            const auto& sender = to_us ? pcscf : ports_;
            const auto& receiver = to_us ? ports_ : pcscf;
            // Always between a client and a server port.
            const auto from = from_server ? sender.port_server : sender.port_client;
            const auto to = from_server ? receiver.port_client : receiver.port_server;
            EXPECT_TRUE(
                ipsec_->add({.from = {.ip = to_us ? kGm : ue_, .port = from},
                             .to = {.ip = to_us ? ue_ : kGm, .port = to},
                             .spi = from_server ? receiver.spi_client : receiver.spi_server,
                             .inbound = to_us,
                             .algorithms = algorithms_,
                             .keys = esp_keys(algorithms_, ck, ik, to_us, from_server).value()}));
        };
        add(false, false);
        add(false, true);
        add(true, false);
        add(true, true);
    }

    bool tcp_;
    Algorithms algorithms_;
    std::uint16_t base_;
    std::uint16_t server_port_;
    resip::NameAddrs service_route_;
    resip::Tokens verify_;
    std::uint32_t cseq_ = 0;
    scscf_test::Ue state_;
    std::unique_ptr<Ipsec> ipsec_;
    std::unique_ptr<Socket> server_;
    std::unique_ptr<Socket> current_;
    std::unique_ptr<Socket> incoming_; // the P-CSCF's connection to server_
    SaEnd ports_;
    SaEnd pcscf_;
    unsigned int round_ = 0;
};

struct Case {
    const char* name;
    bool tcp;
    Algorithms algorithms;
};

class PcscfRegistration : public ::testing::TestWithParam<Case> {};

TEST_P(PcscfRegistration, APhoneRegistersAgainAndLeaves) {
    const Network network;
    Phone phone(GetParam().tcp, GetParam().algorithms);
    Message challenge;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            challenge = phone.challenge();
            return challenge && code(*challenge) == 401;
        },
        30s))
        << "never challenged: the CSCFs get their tokens from the NRF first";
    EXPECT_FALSE(challenge->header(resip::h_WWWAuthenticates)
                     .front()
                     .exists(resip::ExtensionParameter("ck")));

    auto ok = phone.answer(*challenge);
    ASSERT_TRUE(ok);
    ASSERT_EQ(code(*ok), 200);
    EXPECT_TRUE(ok->exists(resip::h_ServiceRoutes));
    EXPECT_TRUE(ok->exists(resip::h_PAssociatedUris));
    const auto first = phone.pcscf();

    // The S-CSCF accepts a protected REGISTER as it is, or challenges it.
    auto again = phone.protected_register();
    ASSERT_TRUE(again);
    if (code(*again) == 401) {
        again = phone.answer(*again);
        ASSERT_TRUE(again);
        EXPECT_EQ(phone.pcscf().port_server, first.port_server);
        EXPECT_NE(phone.pcscf().port_client, first.port_client);
    }
    EXPECT_EQ(code(*again), 200);

    EXPECT_FALSE(phone.answered_without_association());

    phone.leave();
    auto gone = phone.protected_register();
    ASSERT_TRUE(gone);
    if (code(*gone) == 401) {
        gone = phone.answer(*gone);
        ASSERT_TRUE(gone);
    }
    EXPECT_EQ(code(*gone), 200);
}

INSTANTIATE_TEST_SUITE_P(
    Gm,
    PcscfRegistration,
    ::testing::Values(
        Case{"UdpGcm", false, {.integrity = "null", .encryption = "aes-gcm-us"}},
        Case{"TcpGcm", true, {.integrity = "null", .encryption = "aes-gcm-us"}},
        Case{"UdpSha2", false, {.integrity = "hmac-sha2-256-128", .encryption = "null"}},
        Case{"UdpGmac", false, {.integrity = "aes-gmac-us", .encryption = "null"}},
        Case{"UdpSha1Cbc", false, {.integrity = "hmac-sha-1-96", .encryption = "aes-cbc"}}),
    [](const auto& i) { return i.param.name; });

// ADR-1047: what the phones say in SIP decides a price, each for its own customer.
TEST(PcscfToldMessages, ThePriceKnowsTheCellAndTheKindOfACall) {
    if (kRemote) {
        GTEST_SKIP() << "the P-CSCF runs elsewhere";
    }
    nf_test::Peers chf;
    const auto rule = [](const char* message, const char* parameter, const char* fact) {
        return json{{"operation", std::string("SIP ") + message},
                    {"parameter", std::string("message:/") + parameter},
                    {"subject", "ue"},
                    {"fact", fact}};
    };
    const Network network(false,
                          false,
                          {{"chf_base_url", chf.base()},
                           {"rules",
                            {rule("INVITE", "P-Access-Network-Info/utran-cell-id-3gpp", "cell"),
                             rule("INVITE", "sdp/video/codec", "video"),
                             rule("INVITE-response", "status", "answer")}}});
    ASSERT_TRUE(nf_test::wait_until_ready([] { return nf_test::register_chf(); }, 20s));
    const Algorithms gcm{.integrity = "null", .encryption = "aes-gcm-us"};
    Phone alice(false, gcm);
    Phone bob(false, gcm, 7300, "999700000000102");
    ASSERT_NO_FATAL_FAILURE(alice.enroll());
    ASSERT_NO_FATAL_FAILURE(bob.enroll());

    const auto invite = alice.request(resip::INVITE, bob.user());
    invite->header(resip::h_PAccessNetworkInfos)
        .push_back(resip::Token("3GPP-NR-FDD;utran-cell-id-3gpp=99970000001000000010"));
    invite->setContents(std::make_unique<resip::GenericContents>(
        resip::Data("v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nc=IN IP4 127.0.0.1\r\nt=0 0\r\n"
                    "m=audio 5000 RTP/AVP 96\r\na=rtpmap:96 AMR-WB/16000\r\n"
                    "m=video 5002 RTP/AVP 98\r\na=rtpmap:98 H265/90000\r\n"),
        resip::Mime("application", "sdp")));
    alice.send(*invite);
    const auto ringing = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(ringing);
    bob.reply(*ringing, 486);
    EXPECT_TRUE(alice.wait_for(resip::INVITE, 486));

    const auto last = [&](const std::string& user, const char* fact) {
        nf_test::wait_until_ready([&] { return !chf.facts("imsi-" + user, fact).empty(); }, 10s);
        const auto all = chf.facts("imsi-" + user, fact);
        return all.empty() ? json() : all.back();
    };
    EXPECT_EQ(last("999700000000101", "cell"), "99970000001000000010");
    EXPECT_EQ(last("999700000000101", "video"), "H265");
    EXPECT_EQ(last("999700000000102", "answer"), 486) << "what the called phone said";
    EXPECT_EQ(last("999700000000102", "video"), "H265") << "what the called phone was asked";
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto all = chf.facts("imsi-999700000000101", "answer");
            return !all.empty() && all.back() == 486;
        },
        10s));
}

// ADR-0835: two phones behind one P-CSCF, served by one S-CSCF, so each request passes both twice.
TEST(PcscfCall, TwoPhonesCallEachOther) {
    const Network network;
    const Algorithms gcm{.integrity = "null", .encryption = "aes-gcm-us"};
    Phone alice(false, gcm);
    Phone bob(false, gcm, 7300, "999700000000102");
    ASSERT_NO_FATAL_FAILURE(alice.enroll());
    ASSERT_NO_FATAL_FAILURE(bob.enroll());

    const auto call = [&](const std::string& number) -> std::pair<Message, Message> {
        const auto invite = alice.request(resip::INVITE, number);
        alice.send(*invite);
        auto ringing = bob.wait_for(resip::INVITE);
        if (!ringing) {
            return {};
        }
        EXPECT_EQ(ringing->header(resip::h_PAssertedIdentities).front().uri().toString(),
                  alice.user().c_str());
        EXPECT_EQ(ringing->header(resip::h_RequestLine).uri().toString(), bob.contact().c_str());
        EXPECT_EQ(ringing->header(resip::h_RecordRoutes).size(), 4u);
        bob.reply(*ringing, 180);
        EXPECT_TRUE(alice.wait_for(resip::INVITE, 180));
        bob.reply(*ringing, 200);
        auto ok = alice.wait_for(resip::INVITE, 200);
        if (!ok) {
            return {};
        }
        EXPECT_EQ(ok->header(resip::h_PAssertedIdentities).front().uri().toString(),
                  bob.user().c_str());
        auto ack = alice.later(resip::ACK, *invite, *ok, true);
        ack->header(resip::h_CSeq).sequence() = invite->header(resip::h_CSeq).sequence();
        alice.send(*ack);
        EXPECT_TRUE(bob.wait_for(resip::ACK));
        return {std::move(ringing), std::move(ok)};
    };

    { // ringing, answer, and the called phone hangs up
        const auto [invite, ok] = call(bob.user());
        ASSERT_TRUE(invite && ok);
        Message answered(resip::Helper::makeResponse(*invite, 200));
        answered->header(resip::h_To).param(resip::p_tag) = "callee";
        bob.send(*bob.later(resip::BYE, *invite, *answered, false));
        const auto bye = alice.wait_for(resip::BYE);
        ASSERT_TRUE(bye);
        alice.reply(*bye, 200);
        EXPECT_TRUE(bob.wait_for(resip::BYE, 200));
    }
    { // the caller gives up while it rings
        const auto invite = alice.request(resip::INVITE, "tel:+999700000000102");
        alice.send(*invite);
        const auto ringing = bob.wait_for(resip::INVITE);
        ASSERT_TRUE(ringing);
        bob.reply(*ringing, 180);
        ASSERT_TRUE(alice.wait_for(resip::INVITE, 180));
        auto cancel = std::make_unique<resip::SipMessage>(*invite);
        cancel->header(resip::h_RequestLine).method() = resip::CANCEL;
        cancel->header(resip::h_CSeq).method() = resip::CANCEL;
        alice.send(*cancel);
        EXPECT_TRUE(alice.wait_for(resip::CANCEL, 200));
        const auto cancelled = bob.wait_for(resip::CANCEL);
        ASSERT_TRUE(cancelled);
        bob.reply(*cancelled, 200);
        bob.reply(*ringing, 487);
        EXPECT_TRUE(bob.wait_for(resip::ACK));
        const auto over = alice.wait_for(resip::INVITE, 487);
        ASSERT_TRUE(over);
        auto ack = std::make_unique<resip::SipMessage>(*invite); // in the same transaction
        ack->header(resip::h_RequestLine).method() = resip::ACK;
        ack->header(resip::h_CSeq).method() = resip::ACK;
        ack->header(resip::h_To) = over->header(resip::h_To);
        alice.send(*ack);
    }
    if (kRemote) {
        return; // the HSS is out of reach
    }
    { // the network ends a registration during a call
        const auto [invite, ok] = call(bob.user());
        ASSERT_TRUE(invite && ok);
        sbi_core::http2::Client hss(
            sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/hss/cert.pem",
                                       .key_path = CERTS_DIR "/hss/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt"});
        sbi_core::http2::ClientRequest note;
        note.method = "POST";
        note.url = "https://127.0.0.1:7829/callbacks/ims-deregistration";
        note.headers.emplace("content-type", "application/json");
        note.body =
            json{{"deregReason", {{"reasonCode", "PERMANENT_TERMINATION"}, {"reasonText", "test"}}},
                 {"impi", alice.user().substr(4)}}
                .dump();
        const auto accepted = hss.send(note);
        ASSERT_TRUE(accepted);
        EXPECT_EQ(accepted->status, 204);
        for (auto* phone : {&alice, &bob}) {
            const auto bye = phone->wait_for(resip::BYE);
            ASSERT_TRUE(bye);
            phone->reply(*bye, 200);
        }
        // The P-CSCF heard of it by its own subscription.
        const auto refused = [&] {
            alice.send(*alice.request(resip::MESSAGE, bob.user()));
            return alice.wait_for(resip::MESSAGE, 403) != nullptr;
        };
        EXPECT_TRUE(refused());
    }
}

std::string audio(const std::string& address, int port) {
    return "v=0\r\no=- 1 1 IN IP4 " + address + "\r\ns=-\r\nc=IN IP4 " + address +
           "\r\nt=0 0\r\nm=audio " + std::to_string(port) +
           " RTP/AVP 96\r\na=rtpmap:96 AMR-WB/16000\r\n";
}

// The SMF's part of N7: it takes the PCF's policy updates.
class ScriptedSmf {
public:
    ScriptedSmf()
        : server_(ioc_,
                  "127.0.0.1",
                  7779,
                  sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                             .key_path = CERTS_DIR "/hello-nf/key.pem",
                                             .ca_path = CERTS_DIR "/ca/ca.crt",
                                             .verify = {}}) {
        server_.add_route("POST", "/policy/update", [this](const sbi_core::http2::Request& req) {
            const std::scoped_lock lock(mutex_);
            updates_.push_back(json::parse(req.body).at("smPolicyDecision"));
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
        server_.start();
        thread_ = std::jthread([this] { ioc_.run(); });
    }
    ~ScriptedSmf() { ioc_.stop(); }
    ScriptedSmf(const ScriptedSmf&) = delete;
    ScriptedSmf& operator=(const ScriptedSmf&) = delete;

    // The PCC rules of the updates so far, null for those taken away.
    json rules() const {
        const std::scoped_lock lock(mutex_);
        json out = json::object();
        for (const auto& update : updates_) {
            for (const auto& [id, rule] : update.value("pccRules", json::object()).items()) {
                out[id] = rule;
            }
        }
        return out;
    }
    std::size_t updates() const {
        const std::scoped_lock lock(mutex_);
        return updates_.size();
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    mutable std::mutex mutex_;
    std::vector<json> updates_;
    std::jthread thread_;
};

// An AF's notifications, by their notifCorrelationId.
class Af {
public:
    static constexpr std::uint16_t kPort = 17842;
    Af()
        : server_(ioc_,
                  "127.0.0.1",
                  kPort,
                  sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                             .key_path = CERTS_DIR "/hello-nf/key.pem",
                                             .ca_path = CERTS_DIR "/ca/ca.crt"}) {
        server_.add_route("POST", "/ims-events", [this](const sbi_core::http2::Request& req) {
            {
                const std::scoped_lock lock(mutex_);
                got_.push_back(json::parse(req.body));
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
        server_.add_route("POST", "/ims-sessions", [this](const sbi_core::http2::Request& req) {
            const std::scoped_lock lock(mutex_);
            of_sessions_.push_back(json::parse(req.body));
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
        server_.add_route("POST", "/dc-media", [this](const sbi_core::http2::Request& req) {
            const std::scoped_lock lock(mutex_); // DcMediaNotifyReq, ADR-1108
            const auto body = json::parse(req.body);
            of_sessions_.push_back(body.at("mediaResourceInfo"));
            return sbi_core::http2::Response::json(
                200, json{{"sessionId", body.at("sessionId")}, {"result", "SUCCESS"}}.dump());
        });
        server_.start();
        thread_ = std::jthread([this] { ioc_.run(); });
    }
    ~Af() { ioc_.stop(); }
    // "<user> <event>" of each report of one subscription.
    std::set<std::string> told(const std::string& correlation) {
        const std::scoped_lock lock(mutex_);
        std::set<std::string> out;
        for (const auto& body : got_) {
            for (const auto& report : body.at("reports")) {
                if (body.at("notifCorrelationId") == correlation) {
                    out.insert(body.at("tgtUeId").get<std::string>() + " " +
                               report.at("imsEvent").get<std::string>());
                }
            }
        }
        return out;
    }
    // The session of this user, from an IMS event.
    std::string session_of(const std::string& user) {
        const std::scoped_lock lock(mutex_);
        for (const auto& body : got_) {
            if (body.at("tgtUeId") == user) {
                return body.value("sessionId", "");
            }
        }
        return {};
    }
    // The news of this kind about a session, ImsSessionEventNotification; waits for it.
    json news(const std::string& event) {
        json out;
        nf_test::wait_until_ready(
            [&] {
                const std::scoped_lock lock(mutex_);
                const auto it = std::ranges::find_if(
                    of_sessions_, [&](const json& one) { return one.at("eventType") == event; });
                out = it == of_sessions_.end() ? json() : *it;
                return !out.is_null();
            },
            10s);
        return out;
    }
    json first() {
        const std::scoped_lock lock(mutex_);
        return got_.empty() ? json() : got_.front();
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::mutex mutex_;
    std::vector<json> got_;
    std::vector<json> of_sessions_;
    std::jthread thread_;
};

// TS 23.228 AD.3, TS 29.522 4.4.47. One subscription for Alice, made before she registers, so the
// HSS hands it to the IMS AS that registers for her (N71, N91); one for any UE at the IMS AS (N92).
TEST(PcscfCall, AnAfIsToldOfADataChannelInACall) {
    if (kRemote) {
        GTEST_SKIP() << "the IMS core runs elsewhere";
    }
    Af af;
    const Network network(false, true);
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                                              .key_path = CERTS_DIR "/af/key.pem",
                                                              .ca_path = CERTS_DIR "/ca/ca.crt"});
    nf_test::attach_test_tokens(client);
    const Algorithms gcm{.integrity = "null", .encryption = "aes-gcm-us"};
    Phone alice(false, gcm);
    Phone bob(false, gcm, 7300, "999700000000102");

    const auto send = [&](const std::string& method, const std::string& url, const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto r = client.send(req);
        return r ? *r : sbi_core::http2::ClientResponse{};
    };
    const auto subscribe = [&](json body, const char* type, const std::string& correlation) {
        body["eventReqs"] = json::array();
        for (const char* event : {"ADC_ESTABLISHMENT", "ADC_RELEASE"}) {
            body["eventReqs"].push_back(
                {{"imsEventType", type}, {"imsEventConfig", {{"imsEvent", event}}}});
        }
        body["imsReptReq"] = {{"reportMode", "ON_EVENT_DETECTION"}};
        body["notifUri"] = "https://127.0.0.1:" + std::to_string(Af::kPort) + "/ims-events";
        body["notifCorrelationId"] = correlation;
        sbi_core::http2::ClientResponse made;
        // Until the NEF has its tokens.
        nf_test::wait_until_ready(
            [&] {
                made =
                    send("POST", "https://127.0.0.1:7790/3gpp-ims-ee/v1/af-1/subscriptions", body);
                return made.status != 500 && made.status != 0 && made.status != 401;
            },
            15s);
        EXPECT_EQ(made.status, 201) << made.body;
        const auto at = made.headers.find("location");
        return at == made.headers.end() ? std::string{} : at->second;
    };
    const auto of_alice =
        subscribe({{"tgtUeIds", json::array({alice.user()})}}, "SUBSCRIBER_SPECIFIC", "alice");
    const auto of_all = subscribe({{"anyUeInd", true}}, "NON_SUBSCRIBER_SPECIFIC", "all");
    ASSERT_FALSE(of_alice.empty() || of_all.empty());

    ASSERT_NO_FATAL_FAILURE(alice.enroll());
    ASSERT_NO_FATAL_FAILURE(bob.enroll());
    const auto serving = [&](const Phone& phone) {
        const auto r = send("GET",
                            "https://127.0.0.1:7828/nhss-ims-uecm/v1/impu-" + phone.user() +
                                "/imsas-registrations",
                            nullptr);
        return r.status == 200;
    };
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return serving(alice) && serving(bob); }, 10s))
        << "the IMS AS never registered at the HSS";

    const std::string sdp = "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nc=IN IP4 127.0.0.1\r\n"
                            "t=0 0\r\nm=audio 5000 RTP/AVP 96\r\na=rtpmap:96 AMR/8000\r\n"
                            "m=application 5004 UDP/DTLS/SCTP webrtc-datachannel\r\n"
                            "a=sctp-port:5001\r\na=dcmap:1000 subprotocol=\"game\"\r\n"
                            "a=3gpp-req-app:\"game-1\"\r\n";
    const auto invite = alice.request(resip::INVITE, bob.user());
    invite->setContents(std::make_unique<resip::GenericContents>(
        resip::Data(sdp), resip::Mime("application", "sdp")));
    alice.send(*invite);
    const auto ringing = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(ringing);
    EXPECT_EQ(ringing->header(resip::h_RecordRoutes).size(), 8U)
        << "the IMS AS is in the path once for each of them, and the S-CSCF on both sides of it";
    bob.reply(*ringing, 200, sdp);
    const auto ok = alice.wait_for(resip::INVITE, 200);
    ASSERT_TRUE(ok);
    alice.send(*alice.later(resip::ACK, *invite, *ok, true));
    ASSERT_TRUE(bob.wait_for(resip::ACK));

    const std::set<std::string> alice_up{alice.user() + " ADC_ESTABLISHMENT"};
    auto both_up = alice_up;
    both_up.insert(bob.user() + " ADC_ESTABLISHMENT");
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return af.told("alice") == alice_up && af.told("all") == both_up; }, 10s))
        << af.told("alice").size() << " and " << af.told("all").size();
    const auto first = af.first();
    ASSERT_TRUE(first.is_object());
    EXPECT_FALSE(first.value("sessionId", "").empty());

    EXPECT_EQ(send("DELETE", of_all, nullptr).status, 204);
    alice.send(*alice.later(resip::BYE, *invite, *ok, true));
    const auto bye = bob.wait_for(resip::BYE);
    ASSERT_TRUE(bye);
    bob.reply(*bye, 200);
    EXPECT_TRUE(alice.wait_for(resip::BYE, 200));
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return af.told("alice").contains(alice.user() + " ADC_RELEASE"); }, 10s));
    EXPECT_EQ(af.told("all"), both_up) << "that subscription was deleted before the call ended";
    EXPECT_EQ(send("DELETE", of_alice, nullptr).status, 204);
    EXPECT_EQ(send("GET", of_alice, nullptr).status, 404);
}

// ADR-0925: TS 23.228 AC.7.1 over real processes: each side's IMS AS asks the DCSF, which reads the
// user's data at the HSS (N72) and has the media that they do not cover removed (DC1).
TEST(PcscfCall, TheDcsfDecidesByTheUsersDataWhichDataChannelsACallMayHave) {
    if (kRemote) {
        GTEST_SKIP() << "the IMS core runs elsewhere";
    }
    const Network network(false, true);
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                                              .key_path = CERTS_DIR "/af/key.pem",
                                                              .ca_path = CERTS_DIR "/ca/ca.crt"});
    nf_test::attach_test_tokens(client);
    const Algorithms gcm{.integrity = "null", .encryption = "aes-gcm-us"};
    Phone alice(false, gcm);
    Phone bob(false, gcm, 7300, "999700000000102");
    ASSERT_NO_FATAL_FAILURE(alice.enroll());
    ASSERT_NO_FATAL_FAILURE(bob.enroll());

    const auto sdp = [](const std::string& game, const std::string& chat) {
        const auto channel = [](const std::string& port, const std::string& application) {
            return "m=application " + port +
                   " UDP/DTLS/SCTP webrtc-datachannel\r\na=sctp-port:5001\r\n"
                   "a=dcmap:1000 subprotocol=\"x\"\r\na=3gpp-req-app:\"" +
                   application + "\"\r\n";
        };
        return audio(kUe, 50000) + channel(game, "game-1") + channel(chat, "chat-1");
    };
    // The offer that reaches Bob when Alice makes this one.
    const auto offered = [&](const std::string& offer) {
        const auto invite = alice.request(resip::INVITE, bob.user());
        invite->setContents(std::make_unique<resip::GenericContents>(
            resip::Data(offer), resip::Mime("application", "sdp")));
        alice.send(*invite);
        const auto ringing = bob.wait_for(resip::INVITE);
        if (!ringing) {
            return std::string("nothing came");
        }
        bob.reply(*ringing, 486);
        EXPECT_TRUE(alice.wait_for(resip::INVITE, 486));
        const auto body = ringing->getContents()->getBodyData();
        return std::string(body.data(), body.size());
    };
    const auto data_of = [&](const Phone& phone, const std::string& method, const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = "https://127.0.0.1:7828/nhss-ims-sdm/v1/impu-" + phone.user() +
                  "/repository-data/data-channel";
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto r = client.send(req);
        return r ? r->status : 0;
    };

    // The DCSF gets its first token a moment after its registration.
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] { return offered(sdp("5004", "5006")) == sdp("5004", "0"); }, 15s))
        << "Alice may have game-1 only";

    // The operator changes her data: every application (base64 of {"allApplications":true}).
    ASSERT_EQ(data_of(alice,
                      "PUT",
                      {{"sequenceNumber", 1}, {"serviceData", "eyJhbGxBcHBsaWNhdGlvbnMiOnRydWV9"}}),
              200);
    EXPECT_EQ(offered(sdp("5004", "5006")), sdp("5004", "5006"));

    // The called user counts as well.
    ASSERT_EQ(data_of(bob, "DELETE", nullptr), 204);
    EXPECT_EQ(offered(sdp("5004", "5006")), sdp("0", "0")) << "the call itself goes on";
}

// What an offer of the network says about its data channel.
struct Offered {
    std::uint16_t port = 0;
    std::uint16_t sctp_port = 0;
    std::string fingerprint; // "SHA-256 AA:.."
    std::string text;
};
Offered offered_channel(const resip::SipMessage& offer) {
    Offered out;
    const auto body = offer.getContents()->getBodyData();
    const std::string all(body.data(), body.size());
    const auto from = all.rfind("m=application ");
    if (from == std::string::npos) {
        ADD_FAILURE() << "no data channel: " << all;
        return out;
    }
    out.text = all.substr(from);
    const auto after = [&](const std::string& what) {
        const auto at = out.text.find(what);
        return at == std::string::npos
                   ? std::string("0")
                   : out.text.substr(at + what.size(),
                                     out.text.find("\r\n", at) - at - what.size());
    };
    out.port = static_cast<std::uint16_t>(std::stoi(after("m=application ")));
    out.sctp_port = static_cast<std::uint16_t>(std::stoi(after("a=sctp-port:")));
    out.fingerprint = after("a=fingerprint:");
    return out;
}

// The end of a data channel in a phone or at a company.
class ChannelEnd {
public:
    explicit ChannelEnd(std::uint16_t port) : port_(port) {
        id_ = engine()
                  .open({"127.0.0.1", port},
                        5000,
                        {.message =
                             [heard = heard_](const data_channel::Message& message) {
                                 const std::scoped_lock lock(heard->mutex);
                                 heard->text += message.data;
                             },
                         .state = [](data_channel::State) {}})
                  .value();
    }
    ~ChannelEnd() { engine().close(id_); }
    ChannelEnd(const ChannelEnd&) = delete;
    ChannelEnd& operator=(const ChannelEnd&) = delete;
    void meet(std::uint16_t port, std::uint16_t sctp, const std::string& fingerprint, bool active) {
        engine().connect(
            id_,
            {.at = {"127.0.0.1", port}, .sctp_port = sctp, .fingerprints = {fingerprint}},
            active);
    }
    void say(std::uint16_t stream, const std::string& text) {
        engine().send(id_,
                      {.stream = stream,
                       .kind = static_cast<std::uint32_t>(data_channel::Kind::Text),
                       .data = text});
    }
    bool hears(const std::string& text) {
        return nf_test::wait_until_ready([&] { return heard().contains(text); }, 10s);
    }
    std::string heard() {
        const std::scoped_lock lock(heard_->mutex);
        return heard_->text;
    }
    const std::string& fingerprint() const { return certificate().fingerprint(); }
    // The answer of a phone to an offer that ends with this channel.
    std::string media(const Offered& offer) const {
        auto out = offer.text;
        const auto put = [&](const std::string& what, const std::string& value) {
            const auto at = out.find(what) + what.size();
            out.replace(at, out.find_first_of(" \r", at) - at, value);
        };
        put("m=application ", std::to_string(port_));
        put("a=setup:", "active");
        const auto at = out.find("a=fingerprint:") + 14;
        out.replace(at, out.find("\r\n", at) - at, fingerprint());
        return out;
    }

private:
    struct Heard {
        std::mutex mutex;
        std::string text;
    };
    static data_channel::Certificate& certificate() {
        static data_channel::Certificate one;
        return one;
    }
    static data_channel::Engine& engine() { // a process has one
        static data_channel::Engine one(certificate());
        return one;
    }

    std::uint16_t port_;
    std::shared_ptr<Heard> heard_ = std::make_shared<Heard>();
    data_channel::Engine::Id id_ = 0;
};

// ADR-1105, TS 23.228 AG.2.1.1 over real processes: a company puts its application into a running
// call for one of the two phones, both talk, and it takes it away again. The other phone hears
// nothing of it.
TEST(PcscfCall, ACompanyBringsItsApplicationIntoACall) {
    if (kRemote) {
        GTEST_SKIP() << "the IMS core runs elsewhere";
    }
    Af af;
    const Network network(false, true);
    ASSERT_TRUE(nf_test::wait_registered("IMS_AS", "nimsas-ism"));
    ASSERT_TRUE(nf_test::wait_registered("MF", "nmf-mrm"));
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                                              .key_path = CERTS_DIR "/af/key.pem",
                                                              .ca_path = CERTS_DIR "/ca/ca.crt"});
    nf_test::attach_test_tokens(client);
    const auto send = [&](const std::string& method,
                          const std::string& url,
                          const json& body = nullptr,
                          const char* type = "application/json") {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto r = client.send(req);
        return r ? *r : sbi_core::http2::ClientResponse{};
    };
    const std::string news_at = "https://127.0.0.1:" + std::to_string(Af::kPort);
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            return send("POST",
                        "https://127.0.0.1:7790/3gpp-ims-ee/v1/shop/subscriptions",
                        {{"anyUeInd", true},
                         {"eventReqs",
                          json::array({{{"imsEventType", "NON_SUBSCRIBER_SPECIFIC"},
                                        {"imsEventConfig", {{"imsEvent", "BDC_ESTABLISHMENT"}}}}})},
                         {"imsReptReq", {{"reportMode", "ON_EVENT_DETECTION"}}},
                         {"notifUri", news_at + "/ims-events"},
                         {"notifCorrelationId", "calls"}})
                       .status == 201;
        },
        15s));
    const Algorithms gcm{.integrity = "null", .encryption = "aes-gcm-us"};
    Phone alice(false, gcm);
    Phone bob(false, gcm, 7300, "999700000000102");
    ASSERT_NO_FATAL_FAILURE(alice.enroll());
    ASSERT_NO_FATAL_FAILURE(bob.enroll());

    const auto voice = audio(kUe, 50000);
    const std::string bootstrap = "m=application 5004 UDP/DTLS/SCTP webrtc-datachannel\r\n"
                                  "a=sctp-port:5001\r\na=dcmap:0 subprotocol=\"http\"\r\n";
    const auto invite = alice.request(resip::INVITE, bob.user());
    invite->setContents(std::make_unique<resip::GenericContents>(
        resip::Data(voice + bootstrap), resip::Mime("application", "sdp")));
    alice.send(*invite);
    const auto ringing = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(ringing);
    bob.reply(*ringing, 200, voice + bootstrap);
    const auto ok = alice.wait_for(resip::INVITE, 200);
    ASSERT_TRUE(ok);
    alice.send(*alice.later(resip::ACK, *invite, *ok, true));
    ASSERT_TRUE(bob.wait_for(resip::ACK));
    std::string session;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] { return !(session = af.session_of(bob.user())).empty(); }, 10s));

    ChannelEnd shop(42311);
    ChannelEnd screen(42312);
    json media{{"mediaType", "DC"},
               {"mediaCorrectionId", "counter"},
               {"dcMediaParas",
                json::array({{{"dcType", "ADC"},
                              {"adcType", "P2A"},
                              {"appBindingInfo", {{"applicationId", "shop-counter"}}},
                              {"targetIds", json::array({{{"calledIdentity", bob.user()}}})},
                              {"mdc2EndpointInfo",
                               {{"mdc2Protocol", "UDP/DTLS/SCTP"},
                                {"mdc2EndpointDcAs",
                                 {{"ip", {{"ipv4Addr", "127.0.0.1"}}},
                                  {"portNumber", 42311},
                                  {"sctpPort", 5000},
                                  {"fingerprints", json::array({shop.fingerprint()})},
                                  {"securitySetup", "PASSIVE"}}}}}}})}};
    const json wanted{{"afId", "shop"},
                      {"imsSessionInfo",
                       {{"sessionInfo", {{"callingId", alice.user()}, {"calledId", bob.user()}}},
                        {"mediaInfoSet", json::array({media})},
                        {"notifUri", news_at + "/ims-sessions"},
                        {"notifCorrelationId", "c-1"}}}};
    const auto at = "https://127.0.0.1:7790/3gpp-ims-sm/v1/ims-sessions/" + session;
    const auto done = send("PUT", at, wanted);
    ASSERT_EQ(done.status, 200) << done.body;
    const auto offer = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(offer);
    const auto channel = offered_channel(*offer);
    EXPECT_TRUE(channel.text.contains("a=3gpp-req-app:\"shop-counter\"")) << channel.text;
    bob.reply(*offer, 200, voice + bootstrap + screen.media(channel));
    ASSERT_TRUE(bob.wait_for(resip::ACK));
    screen.meet(channel.port, channel.sctp_port, channel.fingerprint, true);

    const auto success = af.news("MEDIA_CHANGE_SUCCESS");
    ASSERT_TRUE(success.is_object()) << af.news("MEDIA_CHANGE_FAILURE");
    EXPECT_EQ(success.at("notifCorrelationId"), "c-1");
    const auto& mf = success.at("mediaInfoSet")
                         .at(0)
                         .at("dcMediaParas")
                         .at(0)
                         .at("mdc2EndpointInfo")
                         .at("mdc2EndpointMf");
    shop.meet(mf.at("portNumber"),
              mf.value("sctpPort", std::uint16_t{5000}),
              mf.at("fingerprints").at(0),
              false);
    screen.say(1000, "two coffees");
    EXPECT_TRUE(shop.hears("two coffees"));
    shop.say(1000, "ready in 5 minutes");
    EXPECT_TRUE(screen.hears("ready in 5 minutes"));

    // It takes it away.
    const auto less =
        send("PATCH",
             at,
             json::array({{{"op", "remove"}, {"path", "/imsSessionInfo/mediaInfoSet/0"}}}),
             "application/json-patch+json");
    EXPECT_EQ(less.status, 200) << less.body;
    const auto end = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(end);
    EXPECT_EQ(offered_channel(*end).port, 0);
    bob.reply(
        *end, 200, voice + bootstrap + "m=application 0 UDP/DTLS/SCTP webrtc-datachannel\r\n");
    ASSERT_TRUE(bob.wait_for(resip::ACK));
    EXPECT_EQ(send("DELETE", at).status, 403) << "a call of two people";

    alice.send(*alice.later(resip::BYE, *invite, *ok, true));
    const auto bye = bob.wait_for(resip::BYE);
    ASSERT_TRUE(bye);
    bob.reply(*bye, 200);
    EXPECT_TRUE(alice.wait_for(resip::BYE, 200)) << "she heard of nothing else";
    EXPECT_TRUE(af.news("SESSION_TERMINATION").is_object());
    EXPECT_EQ(send("GET", at).status, 404);

    // AG.2.2.1: a call that is only the way to the applications of its user (MDC1 of the DCSF).
    ChannelEnd menu(42313);
    auto alone = wanted;
    alone["imsSessionInfo"]["sessionInfo"] = {{"callingId", bob.user()},
                                              {"calledId", alice.user()}};
    alone["imsSessionInfo"]["mediaInfoSet"] = json::array(
        {{{"mediaType", "DC"},
          {"mediaCorrectionId", "x"},
          {"dcMediaParas",
           json::array({{{"dcType", "BDC"},
                         {"targetIds", json::array({{{"calledIdentity", alice.user()}}})}}})}}});
    const auto made = send("POST", "https://127.0.0.1:7790/3gpp-ims-sm/v1/ims-sessions", alone);
    ASSERT_EQ(made.status, 201) << made.body;
    const auto call = alice.wait_for(resip::INVITE);
    ASSERT_TRUE(call);
    const auto way = offered_channel(*call);
    EXPECT_TRUE(way.text.contains("a=dcmap:0 subprotocol=\"http\"")) << way.text;
    alice.reply(*call,
                200,
                "v=0\r\no=- 9 1 IN IP4 127.0.0.1\r\ns=-\r\nc=IN IP4 127.0.0.1\r\nt=0 0\r\n" +
                    menu.media(way));
    ASSERT_TRUE(alice.wait_for(resip::ACK));
    EXPECT_TRUE(af.news("SESSION_ESTABLISHMENT_SUCCESS").is_object());
    menu.meet(way.port, way.sctp_port, way.fingerprint, true);
    menu.say(0, "GET / HTTP/1.1\r\nHost: dc\r\n\r\n");
    EXPECT_TRUE(menu.hears("applications/game-1")) << menu.heard();
    EXPECT_TRUE(menu.heard().starts_with("HTTP/1.1 200")) << menu.heard();
    const auto made_at = made.headers.find("location");
    ASSERT_NE(made_at, made.headers.end());
    EXPECT_EQ(send("DELETE", made_at->second).status, 204);
    const auto over = alice.wait_for(resip::BYE);
    ASSERT_TRUE(over);
    alice.reply(*over, 200);
}

// ADR-1108, TS 29.392 5.2 and 5.3, TS 23.228 AG.2: a company gives its application to the MMTel
// enabler server and calls a phone. The phone loads it in the call, and then talks to it.
TEST(PcscfCall, AnApplicationCallsAPhoneThroughTheEnablerServer) {
    if (kRemote) {
        GTEST_SKIP() << "the IMS core runs elsewhere";
    }
    ChannelEnd shop(42321);
    const auto settings = [](const std::string& name, const json& more) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + name + ".json");
        auto config = json::parse(in);
        config.merge_patch(more);
        const auto path = std::filesystem::path(::testing::TempDir()) / (name + "-calls.json");
        std::ofstream(path) << config.dump();
        return path.string();
    };
    const auto state = "mmtel-test-" + std::to_string(::getpid());
    setenv("DCSF_CONFIG_FILE",
           settings("dcsf",
                    {{"application_repository_url", "https://127.0.0.1:7871/mmtel-packages/v1"}})
               .c_str(),
           1);
    setenv("MMTEL_CONFIG_FILE",
           settings("mmtel",
                    {{"state_name", state},
                     {"application_servers",
                      json::array({{{"server_id", "shop"},
                                    {"caller", nf_test::kTestAfInstanceId},
                                    {"calls", true},
                                    {"applications", true},
                                    {"identity", ""},
                                    {"event_uri", ""},
                                    {"data_channel_end",
                                     {{"address", "127.0.0.1"},
                                      {"port", 42321},
                                      {"sctp_port", 5000},
                                      {"fingerprint", shop.fingerprint()}}}}})}})
               .c_str(),
           1);
    Af af;
    const Network network(false, true);
    unsetenv("DCSF_CONFIG_FILE");
    const nf_test::SpawnedProcess enabler(MMTEL_PATH);
    unsetenv("MMTEL_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_registered("IMS_AS", "nimsas-ism"));
    ASSERT_TRUE(nf_test::wait_registered("MF", "nmf-mrm"));
    ASSERT_TRUE(nf_test::wait_registered("AF", "mmtel-dcappcall"));
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                                              .key_path = CERTS_DIR "/af/key.pem",
                                                              .ca_path = CERTS_DIR "/ca/ca.crt"});
    nf_test::attach_test_tokens(client);
    std::string token; // for the enabler server, NF type AF
    {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" +
                   std::string(nf_test::kTestAfInstanceId) +
                   "&scope=mmtel-callcontrol%20mmtel-dcappcall%20mmtel-dcappmgmt&targetNfType=AF";
        const auto resp = client.send(req);
        ASSERT_TRUE(resp && resp->status == 200);
        token = json::parse(resp->body).at("access_token");
    }
    const auto send = [&](const std::string& method, const std::string& path, const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = "https://127.0.0.1:7871" + path;
        req.headers.emplace("authorization", "Bearer " + token);
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        const auto r = client.send(req);
        return r ? *r : sbi_core::http2::ClientResponse{};
    };
    const auto given = send("POST",
                            "/mmtel-dcappmgmt/v1/dcapps/configure",
                            {{"reqId", "shop"},
                             {"dcAppNum", 1},
                             {"dcAppConfigParamList",
                              json::array({{{"appIndex", "1"},
                                            {"appName", "Counter"},
                                            // <h1>Counter</h1>
                                            {"appPkg", "PGgxPkNvdW50ZXI8L2gxPg=="}}})}});
    ASSERT_EQ(given.status, 200) << given.body;
    const auto application =
        json::parse(given.body).at("dcAppConfigRespList").at(0).at("appId").get<std::string>();

    Phone bob(false, // he may have every application
              {.integrity = "null", .encryption = "aes-gcm-us"},
              7300,
              "999700000000102");
    ASSERT_NO_FATAL_FAILURE(bob.enroll());
    const std::string news = "https://127.0.0.1:" + std::to_string(Af::kPort) + "/dc-media";
    const auto wrong = send("POST",
                            "/mmtel-dcappcall/v1/dccall",
                            {{"terminatingId", bob.user()},
                             {"originatingId", "sip:shop@" + std::string(scscf_test::kDomain)},
                             {"notificationInfo", news},
                             {"callType", "A2P"}});
    ASSERT_EQ(wrong.status, 200) << wrong.body;
    EXPECT_EQ(json::parse(wrong.body).at("callResult"), "FAILED") << "voice alone";

    const auto made = send("POST",
                           "/mmtel-dcappcall/v1/dccall",
                           {{"terminatingId", bob.user()},
                            {"originatingId", "sip:shop@" + std::string(scscf_test::kDomain)},
                            {"dcMediaInfo", true},
                            {"notificationInfo", news},
                            {"callType", "A2P"}});
    ASSERT_EQ(made.status, 200) << made.body;
    const auto call = json::parse(made.body);
    ASSERT_EQ(call.at("callResult"), "SUCCESS") << call;
    const auto session = call.at("sessionId").get<std::string>();
    const auto invite = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(invite);
    const auto way = offered_channel(*invite);
    ChannelEnd menu(42322);
    const std::string start =
        "v=0\r\no=- 9 1 IN IP4 127.0.0.1\r\ns=-\r\nc=IN IP4 127.0.0.1\r\nt=0 0\r\n";
    bob.reply(*invite, 200, start + menu.media(way));
    ASSERT_TRUE(bob.wait_for(resip::ACK));
    EXPECT_TRUE(af.news("SESSION_ESTABLISHMENT_SUCCESS").is_object());
    menu.meet(way.port, way.sctp_port, way.fingerprint, true);
    menu.say(0, "GET /applications/" + application + " HTTP/1.1\r\nHost: dc\r\n\r\n");
    EXPECT_TRUE(menu.hears("<h1>Counter</h1>")) << menu.heard();

    // The application itself comes into the call.
    const auto added =
        send("POST",
             "/mmtel-dcappcall/v1/update-dc-media",
             {{"dcAppId", application}, {"sessionId", session}, {"notificationInfo", news}});
    ASSERT_EQ(added.status, 200) << added.body;
    ASSERT_EQ(json::parse(added.body).at("result"), "SUCCESS") << added.body;
    const auto offer = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(offer);
    const auto channel = offered_channel(*offer);
    EXPECT_TRUE(channel.text.contains("a=3gpp-req-app:\"" + application + "\"")) << channel.text;
    ChannelEnd screen(42323);
    bob.reply(*offer, 200, start + menu.media(way) + screen.media(channel));
    ASSERT_TRUE(bob.wait_for(resip::ACK));
    screen.meet(channel.port, channel.sctp_port, channel.fingerprint, true);
    const auto success = af.news("MEDIA_CHANGE_SUCCESS");
    ASSERT_TRUE(success.is_object()) << af.news("MEDIA_CHANGE_FAILURE");
    json mf;
    for (const auto& media : success.at("mediaInfoSet")) {
        const auto& para = media.at("dcMediaParas").at(0);
        if (para.at("dcType") == "ADC") {
            mf = para.at("mdc2EndpointInfo").at("mdc2EndpointMf");
        }
    }
    ASSERT_TRUE(mf.is_object()) << success;
    shop.meet(mf.at("portNumber"),
              mf.value("sctpPort", std::uint16_t{5000}),
              mf.at("fingerprints").at(0),
              false);
    shop.say(1000, "your table is ready");
    EXPECT_TRUE(screen.hears("your table is ready"));

    EXPECT_EQ(send("DELETE", "/mmtel-callcontrol/v1/ims-sessions/" + session, nullptr).status, 204);
    const auto over = bob.wait_for(resip::BYE);
    ASSERT_TRUE(over);
    bob.reply(*over, 200);
    EXPECT_TRUE(af.news("SESSION_TERMINATION").is_object());
    EXPECT_EQ(send("DELETE", "/mmtel-callcontrol/v1/ims-sessions/" + session, nullptr).status, 404);
}

// ADR-1106, TS 23.540 5.1.4 with TS 24.341 5.3.3: an SMS reaches a phone in the IMS as a MESSAGE,
// and its report goes back. A phone that refuses it, and one that left, do not have it.
TEST(PcscfCall, AnSmsReachesAPhoneInTheIms) {
    if (kRemote) {
        GTEST_SKIP() << "the IMS core runs elsewhere";
    }
    const Network network(false, true);
    const nf_test::SpawnedProcess udm(UDM_PATH);
    const nf_test::SpawnedProcess gateway(IPSMGW_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7780));
    ASSERT_TRUE(nf_test::wait_registered("UDM", "nudm-uecm"));
    ASSERT_TRUE(nf_test::wait_registered("IP_SM_GW", "nipsmgw-smservice"));
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                                              .key_path = CERTS_DIR "/af/key.pem",
                                                              .ca_path = CERTS_DIR "/ca/ca.crt"});
    nf_test::attach_test_tokens(client);
    Phone phone(false, {.integrity = "null", .encryption = "aes-gcm-us"});
    ASSERT_NO_FATAL_FAILURE(phone.enroll());
    const auto at_udm = [&] {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7780/nudm-uecm/v1/imsi-999700000000101/registrations/ip-sm-gw";
        const auto r = client.send(req);
        return r ? r->status : 0;
    };
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return at_udm() == 200; }, 15s))
        << "the UDM did not hear of the phone";

    // RP-DATA from the SMS centre with an SMS-DELIVER, in CP-DATA.
    sms_core::RpMessage data;
    data.mti = sms_core::RpMti::DataNetworkToMs;
    data.message_reference = 0x42;
    data.originator_address = {0x91, 0x99, 0x79, 0x00, 0x00, 0x00, 0xF0};
    data.user_data = sms_core::Bytes{0x04,
                                     0x04,
                                     0x91,
                                     0x99,
                                     0x79,
                                     0x00,
                                     0x00,
                                     0x72,
                                     0x10,
                                     0x20,
                                     0x00,
                                     0x00,
                                     0x00,
                                     0x00,
                                     0x02,
                                     0xE8,
                                     0x34};
    sms_core::CpMessage cp;
    cp.rpdu = sms_core::encode_rp(data);
    const auto sms = [&] {
        return std::async(std::launch::async, [&] {
            const auto r = client.send(sms_routing::sms_request(
                "https://127.0.0.1:7868/nipsmgw-smservice/v1/mt-sm-infos/msisdn-999700000000101/"
                "sendsms",
                sms_core::encode_cp(cp)));
            return r ? *r : sbi_core::http2::ClientResponse{};
        });
    };
    auto sent = sms();
    const auto message = phone.wait_for(resip::MESSAGE);
    ASSERT_TRUE(message);
    const auto& raw = message->getRawBody();
    EXPECT_EQ(std::string(raw.getBuffer(), raw.getLength()),
              std::string(cp.rpdu.begin(), cp.rpdu.end()));
    EXPECT_EQ(message->header(resip::h_ContentType).subType(), "vnd.3gpp.sms");
    EXPECT_TRUE(message->exists(resip::h_AcceptContacts));
    phone.reply(*message, 200);

    const auto report = [&](const resip::SipMessage& about, std::uint8_t reference) {
        sms_core::RpMessage ack;
        ack.mti = sms_core::RpMti::AckMsToNetwork;
        ack.message_reference = reference;
        const auto octets = sms_core::encode_rp(ack);
        const auto uri = about.header(resip::h_PAssertedIdentities).front().uri();
        const auto m = phone.request(resip::MESSAGE, uri.toString().c_str());
        m->header(resip::h_InReplyTo) = about.header(resip::h_CallId);
        const resip::OctetContents body(
            resip::Data(reinterpret_cast<const char*>(octets.data()),
                        static_cast<resip::Data::size_type>(octets.size())),
            resip::Mime("application", "vnd.3gpp.sms"));
        m->setContents(&body);
        phone.send(*m);
    };
    report(*message, 0x43);
    EXPECT_TRUE(phone.wait_for(resip::MESSAGE, 488)) << "that is another SMS";
    report(*message, 0x42);
    EXPECT_TRUE(phone.wait_for(resip::MESSAGE, 202));
    const auto done = sent.get();
    ASSERT_EQ(done.status, 200) << done.body;
    EXPECT_TRUE(sms_routing::acknowledged(*sms_routing::read_report(done)));

    sent = sms();
    const auto again = phone.wait_for(resip::MESSAGE);
    ASSERT_TRUE(again);
    phone.reply(*again, 480);
    EXPECT_EQ(sent.get().status, 504) << "not now, and no SMSF has the user";
}

// ADR-1102: TS 23.228 AF.4 and AF.3 over real processes: a company gives its card to the NEF, which
// gives it to the IMS AS, which keeps it at the HSS. Bob's phone gets it with Alice's call.
TEST(PcscfCall, TheCalledPhoneSeesTheCardOfTheCompany) {
    if (kRemote) {
        GTEST_SKIP() << "the IMS core runs elsewhere";
    }
    const Network network(false, true);
    ASSERT_TRUE(nf_test::wait_registered("IMS_AS", "nimsas-ipp"));
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                                              .key_path = CERTS_DIR "/af/key.pem",
                                                              .ca_path = CERTS_DIR "/ca/ca.crt"});
    nf_test::attach_test_tokens(client);
    const Algorithms gcm{.integrity = "null", .encryption = "aes-gcm-us"};
    Phone alice(false, gcm);
    Phone bob(false, gcm, 7300, "999700000000102");
    ASSERT_NO_FATAL_FAILURE(alice.enroll());
    ASSERT_NO_FATAL_FAILURE(bob.enroll());
    const auto send = [&](const std::string& method,
                          const std::string& url,
                          const json& body = nullptr,
                          const char* type = "application/json") {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto r = client.send(req);
        return r ? *r : sbi_core::http2::ClientResponse{};
    };
    const auto card_of_a_call = [&]() -> std::string {
        const auto invite = alice.request(resip::INVITE, bob.user());
        alice.send(*invite);
        const auto ringing = bob.wait_for(resip::INVITE);
        if (!ringing) {
            return "nothing came";
        }
        bob.reply(*ringing, 486);
        EXPECT_TRUE(alice.wait_for(resip::INVITE, 486));
        return ringing->exists(resip::h_CallInfos)
                   ? ringing->header(resip::h_CallInfos).front().uri().c_str()
                   : "";
    };
    EXPECT_EQ(card_of_a_call(), "");

    const std::string all = "https://127.0.0.1:7790/3gpp-ims-pp/v1/pp";
    const auto wanted = [&](const std::string& user, const std::string& url) {
        return json{{"afId", "shop"},
                    {"imsData", {{"tgtUeId", user}, {"rcdPropData", {{"rcdUrl", url}}}}}};
    };
    sbi_core::http2::ClientResponse made;
    nf_test::wait_until_ready(
        [&] {
            made = send("POST", all, wanted(alice.user(), "https://shop.example/1"));
            return made.status == 201; // until the NEF and the IMS AS have their tokens
        },
        15s);
    ASSERT_EQ(made.status, 201) << made.body;
    const auto at = made.headers.find("location")->second;
    EXPECT_EQ(card_of_a_call(), "https://shop.example/1");
    EXPECT_EQ(send("POST", all, wanted(alice.user(), "https://shop.example/2")).status, 403);
    EXPECT_EQ(send("POST", all, wanted("sip:nobody@ims.test", "https://shop.example/1")).status,
              404);
    EXPECT_EQ(send("PUT", at, wanted(alice.user(), "http://shop.example/")).status, 400);
    const auto patched = send("PATCH",
                              at,
                              json::array({{{"op", "replace"},
                                            {"path", "/imsData/rcdPropData/rcdUrl"},
                                            {"value", "https://shop.example/3"}}}),
                              "application/json-patch+json");
    EXPECT_EQ(patched.status, 200) << patched.body;
    EXPECT_EQ(card_of_a_call(), "https://shop.example/3");
    EXPECT_EQ(json::parse(send("GET", all).body).size(), 1U);
    EXPECT_EQ(send("DELETE", at).status, 204);
    EXPECT_EQ(card_of_a_call(), "");
    EXPECT_EQ(send("GET", at).status, 404);
}

// TS 33.203 7.1, TCP case: requests to a phone whose contact says TCP come on a connection from the
// P-CSCF's client port to the phone's server port.
TEST(PcscfCall, APhoneOnTcpIsCalledOverTcp) {
    const Network network;
    const Algorithms gcm{.integrity = "null", .encryption = "aes-gcm-us"};
    Phone alice(false, gcm);
    Phone bob(true, gcm, 7300, "999700000000102");
    ASSERT_NO_FATAL_FAILURE(alice.enroll());
    ASSERT_NO_FATAL_FAILURE(bob.enroll());

    const auto invite = alice.request(resip::INVITE, bob.user());
    alice.send(*invite);
    const auto ringing = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(ringing);
    EXPECT_EQ(ringing->header(resip::h_Vias).front().transport(), "TCP");
    const auto& route = ringing->header(resip::h_RecordRoutes).front().uri();
    ASSERT_TRUE(route.exists(resip::p_transport));
    EXPECT_EQ(route.param(resip::p_transport), "tcp");
    bob.reply(*ringing, 200);
    const auto ok = alice.wait_for(resip::INVITE, 200);
    ASSERT_TRUE(ok);
    alice.send(*alice.later(resip::ACK, *invite, *ok, true));
    ASSERT_TRUE(bob.wait_for(resip::ACK));
    alice.send(*alice.later(resip::BYE, *invite, *ok, true));
    const auto bye = bob.wait_for(resip::BYE);
    ASSERT_TRUE(bye);
    bob.reply(*bye, 200);
    EXPECT_TRUE(alice.wait_for(resip::BYE, 200));
}

TEST(PcscfCall, ACallGetsItsQosFlowsAndIsReleasedWithThePduSession) {
    if (kRemote) {
        GTEST_SKIP() << "needs a PCF and a BSF of its own";
    }
    const ScriptedSmf smf;
    const Network network(true);
    const Algorithms gcm{.integrity = "null", .encryption = "aes-gcm-us"};
    Phone alice(false, gcm);
    Phone bob(false, gcm, 7300, "999700000000102", "127.0.0.2");
    ASSERT_NO_FATAL_FAILURE(alice.enroll());
    ASSERT_NO_FATAL_FAILURE(bob.enroll());

    // Alice's IMS PDU session. Bob has none: the BSF knows no PCF for him, and his leg of the call
    // goes on without a QoS flow of its own ("call_without_qos").
    sbi_core::http2::Client client(
        sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                   .key_path = CERTS_DIR "/hello-nf/key.pem",
                                   .ca_path = CERTS_DIR "/ca/ca.crt"});
    sbi_core::http2::ClientRequest token;
    token.method = "POST";
    token.url = "https://127.0.0.1:7777/oauth2/token";
    token.headers.emplace("content-type", "application/x-www-form-urlencoded");
    token.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=npcf-smpolicycontrol&targetNfType=PCF";
    const auto granted = nf_test::send_token_request(token);
    ASSERT_TRUE(granted && granted->status == 200);
    sbi_core::http2::ClientRequest create;
    create.method = "POST";
    create.url = "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies";
    create.headers.emplace("content-type", "application/json");
    create.headers.emplace("authorization",
                           "Bearer " +
                               json::parse(granted->body).at("access_token").get<std::string>());
    create.body = json{
        {"supi", "imsi-999700000000101"},
        {"pduSessionId", 5},
        {"pduSessionType", "IPV4"},
        {"dnn", "ims"},
        {"notificationUri", "https://127.0.0.1:7779/policy"},
        {"sliceInfo", {{"sst", 1}}},
        {"ipv4Address",
         kUe}}.dump();
    const auto policy = client.send(create);
    ASSERT_TRUE(policy && policy->status == 201) << (policy ? policy->body : policy.error());

    const auto invite = alice.request(resip::INVITE, bob.user());
    invite->setContents(std::make_unique<resip::GenericContents>(
        resip::Data(audio(kUe, 50000)), resip::Mime("application", "sdp")));
    alice.send(*invite);
    const auto ringing = bob.wait_for(resip::INVITE);
    ASSERT_TRUE(ringing);
    bob.reply(*ringing, 200, audio("127.0.0.2", 52000));
    const auto ok = alice.wait_for(resip::INVITE, 200);
    ASSERT_TRUE(ok);
    auto ack = alice.later(resip::ACK, *invite, *ok, true);
    ack->header(resip::h_CSeq).sequence() = invite->header(resip::h_CSeq).sequence();
    alice.send(*ack);

    // Alice's leg asks; the PCF gives the PDU session a rule for the call.
    const auto active = [&] {
        std::vector<json> out;
        for (const auto& [id, rule] : smf.rules().items()) {
            if (!rule.is_null() && id.starts_with("af-")) {
                out.push_back(rule);
            }
        }
        return out;
    };
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return active().size() == 1; }, 10s))
        << smf.rules().dump(1);
    std::set<std::string> filters;
    for (const auto& info : active().front().at("flowInfos")) {
        filters.insert(info.at("flowDescription").get<std::string>());
    }
    EXPECT_EQ(filters,
              (std::set<std::string>{"permit out 17 from 127.0.0.2 to assigned 50000",
                                     "permit out 17 from 127.0.0.2 52000 to assigned",
                                     "permit out 17 from 127.0.0.2 to assigned 50001",
                                     "permit out 17 from 127.0.0.2 52001 to assigned"}))
        << "RTP and RTCP, each way";

    // Alice's PDU session ends: the PCF asks the P-CSCF to end the application session, which
    // releases the call towards Bob (TS 24.229 5.2.8.1.2); Alice cannot be reached.
    sbi_core::http2::ClientRequest remove;
    remove.method = "POST";
    remove.url = "https://127.0.0.1:7783" +
                 policy->headers.find("location")
                     ->second.substr(
                         policy->headers.find("location")->second.find("/npcf-smpolicycontrol")) +
                 "/delete";
    remove.headers = create.headers;
    remove.body = "{}";
    const auto removed = client.send(remove);
    ASSERT_TRUE(removed && removed->status == 204) << (removed ? removed->body : removed.error());
    const auto bye = bob.wait_for(resip::BYE);
    ASSERT_TRUE(bye);
    EXPECT_EQ(bye->header(resip::h_Reasons).front().param(resip::p_cause), 503U);
    bob.reply(*bye, 200);
    EXPECT_FALSE(alice.wait_for(resip::BYE, 0, false));
    // Both application sessions are deleted at the PCF (TS 29.514 4.2.5.3).
    token.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=npcf-policyauthorization&targetNfType=PCF";
    const auto af = nf_test::send_token_request(token);
    ASSERT_TRUE(af && af->status == 200);
    for (const auto& [id, rule] : smf.rules().items()) {
        if (!id.starts_with("af-")) {
            continue;
        }
        const auto session = id.substr(3, id.rfind('-') - 3);
        EXPECT_TRUE(nf_test::wait_until_ready(
            [&] {
                sbi_core::http2::ClientRequest probe;
                probe.method = "GET";
                probe.url =
                    "https://127.0.0.1:7783/npcf-policyauthorization/v1/app-sessions/" + session;
                probe.headers.emplace(
                    "authorization",
                    "Bearer " + json::parse(af->body).at("access_token").get<std::string>());
                const auto r = client.send(probe);
                return r && r->status == 404;
            },
            5s))
            << session;
    }
}

} // namespace
