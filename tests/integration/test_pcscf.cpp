// ADR-0831, ADR-0835: a phone registers, registers again and leaves, and two phones call each
// other, through real pcscf, icscf, scscf, hss and nrf processes, over UDP and TCP.
//
// Here the P-CSCF runs with ipsec "off": IPsec needs CAP_NET_ADMIN and two network stacks. With
// PCSCF_TEST_GM_ADDRESS and PCSCF_TEST_UE_ADDRESS set, the test starts no process, talks to a
// P-CSCF at the first address and protects its own side with the kernel's IPsec
// (tests/integration/run_pcscf_ipsec.sh).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "pcscf_test_ue.hpp"
#include "spawn_guard.hpp"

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
    Network() {
        if (kRemote) {
            return;
        }
        const auto path = std::filesystem::path(::testing::TempDir()) / "pcscf-test.json";
        std::ifstream in(CONFIG_DIR "/pcscf.json");
        auto config = json::parse(in);
        config["ipsec"] = "off";
        std::ofstream(path) << config.dump();
        setenv("PCSCF_CONFIG_FILE", path.c_str(), 1);
        for (const auto* program : {NRF_PATH, HSS_PATH, SCSCF_PATH, ICSCF_PATH, PCSCF_PATH}) {
            processes_.push_back(std::make_unique<nf_test::SpawnedProcess>(program));
        }
        unsetenv("PCSCF_CONFIG_FILE");
        for (const std::uint16_t port :
             std::array<std::uint16_t, 6>{7777, 7828, 6060, 6061, 6062, 5060}) {
            EXPECT_TRUE(nf_test::wait_tcp_listening(port)) << port;
        }
    }

private:
    std::vector<std::unique_ptr<nf_test::SpawnedProcess>> processes_;
};

class Phone {
public:
    // `ports`: the first of the phone's own; two phones here differ in that and in their user.
    Phone(bool tcp,
          const Algorithms& algorithms,
          std::uint16_t ports = 7100,
          const std::string& user = "999700000000101")
        : tcp_(tcp), algorithms_(algorithms), base_(ports),
          server_port_(static_cast<std::uint16_t>(ports + 50)) {
        state_.impi = user + "@" + scscf_test::kDomain;
        state_.impu = "sip:" + state_.impi;
        state_.call_id = "register-" + user;
        state_.contact = "sip:ue@" + kUe + ":" + std::to_string(server_port_);
        if (kRemote) {
            std::vector<std::uint16_t> all{server_port_};
            for (int i = 0; i < 4; ++i) {
                all.push_back(static_cast<std::uint16_t>(base_ + i));
            }
            ipsec_ = make_kernel_ipsec(kUe, all);
        }
        if (!tcp) {
            server_ = std::make_unique<Socket>(kUe, server_port_, false);
        }
    }

    // The challenge to an unprotected REGISTER; nullptr if there is none.
    Message challenge() {
        fresh_ports();
        Socket plain(kUe, 0, tcp_);
        auto m = state_.request("");
        dress(*m, kUe, 5060, list(), tcp_);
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
        dress(*m, kUe, server_port_, list(), tcp_);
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
        dress(*m, kUe, server_port_, list(), tcp_);
        for (const auto& server : challenge.header(resip::h_SecurityServers)) {
            m->header(resip::h_SecurityVerifies).push_back(server);
        }
        auto fresh = std::make_unique<Socket>(kUe, ports_.port_client, tcp_);
        auto result = exchange(*fresh, *m, agreed->ue);
        current_ = std::move(fresh);
        pcscf_ = agreed->ue;
        return result;
    }
    // Sends to the protected port from a port without associations. True if anything comes back.
    bool answered_without_association() {
        Socket other(kUe, 7200, false);
        auto m = state_.request("");
        dress(*m, kUe, 7200, list());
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
    void reply(const resip::SipMessage& request, int status) {
        const Message m(resip::Helper::makeResponse(request, status));
        if (request.method() == resip::INVITE) {
            m->header(resip::h_To).param(resip::p_tag) = "callee";
            m->remove(resip::h_Contacts);
            m->header(resip::h_Contacts)
                .push_back(resip::NameAddr(resip::Data("<" + contact() + ">")));
            m->header(resip::h_RecordRoutes) = request.header(resip::h_RecordRoutes);
        }
        send(*m);
    }
    // The next request of this method, or final or ringing answer with this code; what is repeated
    // or provisional meanwhile is passed over.
    Message wait_for(resip::MethodTypes method, int status = 0) {
        const auto end = std::chrono::steady_clock::now() + 10s;
        while (std::chrono::steady_clock::now() < end) {
            auto got = server_->receive(1s);
            if (!got || !got->message) {
                continue;
            }
            // 33.203 7.1: whatever comes from the P-CSCF over UDP leaves its client port.
            EXPECT_EQ(got->from_port, pcscf_.port_client);
            auto& m = *got->message;
            if (status == 0 ? m.isRequest() && m.method() == method
                            : m.isResponse() && code(m) == status && m.method() == method) {
                return std::move(got->message);
            }
        }
        ADD_FAILURE() << user() << " never got " << resip::getMethodName(method) << ' ' << status;
        return nullptr;
    }

private:
    void finish(resip::SipMessage& m) {
        resip::Via via;
        via.transport() = "UDP";
        via.sentHost() = resip::Data(kUe);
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
                ipsec_->add({.from = {.ip = to_us ? kGm : kUe, .port = from},
                             .to = {.ip = to_us ? kUe : kGm, .port = to},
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

} // namespace
