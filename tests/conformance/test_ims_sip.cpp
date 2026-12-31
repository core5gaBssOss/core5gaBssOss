// ADR-0823: libs/ims-sip, the SIP layer of the CSCFs. The expected digests were computed with
// Python's hashlib and hmac from the formulas of RFC 3310 3.3, RFC 4169 2.1 and RFC 7616 3.4.1.

#include <nlohmann/json.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <numeric>
#include <resip/stack/ExtensionParameter.hxx>
#include <resip/stack/Helper.hxx>
#include <resip/stack/SipMessage.hxx>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "ims_sip/charging_vector.hpp"
#include "ims_sip/digest_aka.hpp"
#include "ims_sip/endpoint.hpp"
#include "ims_sip/sip_json.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

ims_sip::Key128 counting_key(std::uint8_t first) {
    ims_sip::Key128 key{};
    std::iota(key.begin(), key.end(), first);
    return key;
}

const ims_sip::Key128 kIk = counting_key(0x00);
const ims_sip::Key128 kCk = counting_key(0x10);
const ims_sip::Key128 kRand = counting_key(0x20);
const ims_sip::Key128 kAutn = counting_key(0x30);
// Holds NUL octets, which a text password could not carry.
const std::vector<std::uint8_t> kRes{0x01, 0x00, 0xff, 0x22, 0x33, 0x00, 0x55, 0x66};

ims_sip::DigestFields register_fields() {
    return {.username = "user@ims.test",
            .realm = "ims.test",
            .uri = "sip:ims.test",
            .nonce = ims_sip::make_aka_nonce(kRand, kAutn),
            .method = "REGISTER",
            .qop = "auth",
            .nonce_count = "00000001",
            .cnonce = "0a4f113b"};
}

// ADR-1047.
TEST(ImsSipParameters, AMessageHasItsParametersByName) {
    const std::string sdp =
        "v=0\r\no=- 1 1 IN IP4 192.0.2.1\r\ns=-\r\nc=IN IP4 192.0.2.1\r\nb=AS:9\r\n"
        "t=0 0\r\nm=audio 5000 RTP/AVP 96 97\r\nb=AS:49\r\n"
        "a=rtpmap:97 AMR/8000\r\na=rtpmap:96 AMR-WB/16000/1\r\n"
        "m=video 5002 RTP/AVP 98\r\na=rtpmap:98 H265/90000\r\n";
    const std::string text =
        "INVITE tel:+99970;phone-context=ims.test SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 192.0.2.1:5060;branch=z9hG4bKa\r\n"
        "From: \"Doe; A, B\" <sip:a;x=1@ims.test>;tag=1\r\nTo: <tel:+99970>\r\n"
        "Call-ID: c1\r\nCSeq: 1 INVITE\r\nMax-Forwards: 70\r\n"
        "p-access-network-info: 3GPP-NR-FDD;UTRAN-Cell-ID-3GPP=\"99970000001000000010\", "
        "IEEE-802.11\r\n"
        "Session-ID: ab12;remote=cd34;logme\r\n"
        "User-Agent: Phone 1; big, blue\r\n"
        "Authorization: Digest username=\"a@ims.test\",response=\"secret\"\r\n"
        "X-Unknown: 1\r\n"
        "Content-Type: application/sdp\r\nContent-Length: " +
        std::to_string(sdp.size()) + "\r\n\r\n" + sdp;
    const std::unique_ptr<resip::SipMessage> message(
        resip::SipMessage::make(resip::Data(text), true));
    ASSERT_NE(message, nullptr);
    EXPECT_EQ(ims_sip::message_name(*message), "INVITE");
    const auto j = ims_sip::message_json(*message);
    EXPECT_EQ(j.at("method"), "INVITE");
    EXPECT_EQ(j.at("requestUri"), "tel:+99970;phone-context=ims.test");
    EXPECT_EQ(
        j.at("P-Access-Network-Info"),
        (nlohmann::json{{"value", "3GPP-NR-FDD"}, {"utran-cell-id-3gpp", "99970000001000000010"}}));
    EXPECT_EQ(j.at("From"),
              (nlohmann::json{{"value", "\"Doe; A, B\" <sip:a;x=1@ims.test>"}, {"tag", "1"}}));
    EXPECT_EQ(j.at("Session-ID"),
              (nlohmann::json{{"value", "ab12"}, {"remote", "cd34"}, {"logme", true}}));
    EXPECT_EQ(j.at("User-Agent").at("value"), "Phone 1; big, blue");
    EXPECT_EQ(j.at("sdp"),
              (nlohmann::json{{"audio", {{"port", 5000}, {"codec", "AMR-WB"}, {"bandwidth", 49}}},
                              {"video", {{"port", 5002}, {"codec", "H265"}}}}));
    EXPECT_FALSE(j.dump().contains("secret"));
    EXPECT_FALSE(j.contains("X-Unknown"));

    const std::unique_ptr<resip::SipMessage> answer(resip::Helper::makeResponse(*message, 486));
    EXPECT_EQ(ims_sip::message_name(*answer), "INVITE-response");
    EXPECT_EQ(ims_sip::message_json(*answer).at("status"), 486);
}

TEST(ImsSipParameters, WhatDoesNotExistOrIsSecretIsRefused) {
    const auto refused = [](const char* message, const char* pointer) {
        return ims_sip::unknown_parameter(message, pointer).has_value();
    };
    for (const char* good : {"/requestUri",
                             "/P-Access-Network-Info/value",
                             "/Priority/value",
                             "/Cellular-Network-Info/utran-cell-id-3gpp",
                             "/sdp/video/codec"}) {
        EXPECT_FALSE(refused("INVITE", good)) << good;
    }
    EXPECT_FALSE(refused("INVITE-response", "/status"));
    for (const char* bad : {"/status",
                            "/requestUri/x",
                            "/P-Acces-Network-Info/value",
                            "/Priority",
                            "/priority/value",
                            "/sdp/audio",
                            "/sdp/sound/codec",
                            "/sdp/audio/colour",
                            "/Authorization/response",
                            "/Security-Client/spi-c"}) {
        EXPECT_TRUE(refused("INVITE", bad)) << bad;
    }
    EXPECT_TRUE(refused("CALL", "/method"));
    EXPECT_TRUE(refused("ACK-response", "/status"));
}

TEST(ImsSipDigestAka, AkaV1Md5MatchesAnIndependentCalculation) {
    auto fields = register_fields();
    EXPECT_EQ(
        ims_sip::aka_digest_response(ims_sip::AkaAlgorithm::kAkaV1Md5, kRes, kIk, kCk, fields),
        "9892349d024bef86b87179ef70eafa31");
    fields.qop.clear();
    EXPECT_EQ(
        ims_sip::aka_digest_response(ims_sip::AkaAlgorithm::kAkaV1Md5, kRes, kIk, kCk, fields),
        "b6d81335abb512ec245f1cb9f5c16801");
}

TEST(ImsSipDigestAka, AkaV2Sha256MatchesAnIndependentCalculation) {
    EXPECT_EQ(ims_sip::aka_digest_response(
                  ims_sip::AkaAlgorithm::kAkaV2Sha256, kRes, kIk, kCk, register_fields()),
              "f42d058cf118f5eec47ce9340c130b4507e05becf2bb811a64bd0d39697a6824");
}

TEST(ImsSipDigestAka, ASynchronisationFailureUsesAnEmptyPassword) {
    EXPECT_EQ(ims_sip::aka_digest_response(
                  ims_sip::AkaAlgorithm::kAkaV1Md5, {}, kIk, kCk, register_fields()),
              "3c5997f8b2b5fd536f8cb1addb884714");
}

TEST(ImsSipDigestAka, VerificationRejectsAnyDifference) {
    const auto algorithm = ims_sip::AkaAlgorithm::kAkaV1Md5;
    const auto fields = register_fields();
    const std::string good = "9892349D024BEF86B87179EF70EAFA31"; // hex in either case
    EXPECT_TRUE(ims_sip::verify_aka_digest_response(algorithm, kRes, kIk, kCk, fields, good));
    EXPECT_FALSE(ims_sip::verify_aka_digest_response(
        algorithm, kRes, kIk, kCk, fields, good.substr(0, 31) + "2"));
    EXPECT_FALSE(
        ims_sip::verify_aka_digest_response(algorithm, kRes, kIk, kCk, fields, good.substr(0, 31)));
    EXPECT_FALSE(ims_sip::verify_aka_digest_response(algorithm, kRes, kIk, kCk, fields, ""));
    auto other = fields;
    other.method = "INVITE";
    EXPECT_FALSE(ims_sip::verify_aka_digest_response(algorithm, kRes, kIk, kCk, other, good));
}

TEST(ImsSipDigestAka, UnsupportedQopIsRefused) {
    auto fields = register_fields();
    fields.qop = "auth-int";
    EXPECT_FALSE(
        ims_sip::aka_digest_response(ims_sip::AkaAlgorithm::kAkaV1Md5, kRes, kIk, kCk, fields));
    fields.qop = "auth";
    fields.cnonce.clear();
    EXPECT_FALSE(
        ims_sip::aka_digest_response(ims_sip::AkaAlgorithm::kAkaV1Md5, kRes, kIk, kCk, fields));
}

TEST(ImsSipDigestAka, NonceAutsAndAlgorithmNames) {
    const auto text = ims_sip::make_aka_nonce(kRand, kAutn);
    EXPECT_EQ(text, "ICEiIyQlJicoKSorLC0uLzAxMjM0NTY3ODk6Ozw9Pj8=");
    const auto nonce = ims_sip::parse_aka_nonce(text);
    ASSERT_TRUE(nonce);
    EXPECT_EQ(nonce->rand, kRand);
    EXPECT_EQ(nonce->autn, kAutn);
    EXPECT_FALSE(ims_sip::parse_aka_nonce("AAECAw=="));
    EXPECT_FALSE(ims_sip::parse_aka_nonce("not base64!"));

    ims_sip::Auts auts{};
    std::iota(auts.begin(), auts.end(), std::uint8_t{0});
    EXPECT_EQ(ims_sip::format_auts(auts), "AAECAwQFBgcICQoLDA0=");
    EXPECT_EQ(ims_sip::parse_auts("AAECAwQFBgcICQoLDA0="), auts);
    EXPECT_FALSE(ims_sip::parse_auts("AAECAw=="));

    EXPECT_EQ(ims_sip::parse_aka_algorithm("akav1-md5"), ims_sip::AkaAlgorithm::kAkaV1Md5);
    EXPECT_EQ(ims_sip::parse_aka_algorithm("AKAv2-SHA-256"), ims_sip::AkaAlgorithm::kAkaV2Sha256);
    EXPECT_FALSE(ims_sip::parse_aka_algorithm("MD5"));
    EXPECT_FALSE(ims_sip::parse_aka_algorithm(""));
}

std::unique_ptr<resip::SipMessage> parse(const std::string& text) {
    return std::unique_ptr<resip::SipMessage>(resip::SipMessage::make(resip::Data(text)));
}

std::string register_text(const std::string& branch, int local_port, int port, bool tcp = false) {
    const std::string local = "127.0.0.1:" + std::to_string(local_port);
    return "REGISTER sip:127.0.0.1:" + std::to_string(port) + (tcp ? ";transport=tcp" : "") +
           " SIP/2.0\r\nVia: SIP/2.0/" + (tcp ? "TCP " : "UDP ") + local + ";branch=z9hG4bK" +
           branch +
           ";rport\r\nMax-Forwards: 70\r\nFrom: <sip:user@ims.test>;tag=1\r\n"
           "To: <sip:user@ims.test>\r\nCall-ID: " +
           branch + "\r\nCSeq: 1 REGISTER\r\nContact: <sip:" + local +
           ">\r\nPath: <sip:term@pcscf.ims.test;lr>\r\n"
           "P-Visited-Network-ID: \"visited.test\"\r\n"
           "P-Charging-Vector: icid-value=\"icid-1\";orig-ioi=visited.test\r\n"
           "Security-Client: ipsec-3gpp;alg=hmac-sha-1-96;spi-c=111;spi-s=222;port-c=1;port-s=2\r\n"
           "Content-Length: 0\r\n\r\n";
}

TEST(ImsSipChargingVector, ReadsAndWritesTheIcid) {
    const auto message = parse(register_text("cv", 1, 2));
    ASSERT_TRUE(message);
    const auto& received = message->header(resip::h_PChargingVector);
    EXPECT_EQ(ims_sip::icid_value(received), "icid-1");
    EXPECT_EQ(received.param(resip::p_origIoi), "visited.test");

    const auto made = ims_sip::make_charging_vector("a1b2", "192.0.2.1", "home.test");
    ASSERT_TRUE(made);
    EXPECT_EQ(ims_sip::icid_value(*made), "a1b2");
    resip::SipMessage out;
    out.header(resip::h_PChargingVector) = *made;
    EXPECT_EQ(std::string(resip::Data::from(out.header(resip::h_PChargingVector)).c_str()),
              "icid-value=\"a1b2\";icid-generated-at=192.0.2.1;orig-ioi=home.test");

    EXPECT_FALSE(ims_sip::make_charging_vector("", "", ""));
    EXPECT_FALSE(ims_sip::make_charging_vector("a\"b", "", ""));
    EXPECT_FALSE(ims_sip::make_charging_vector("a\r\nEvil: 1", "", ""));
    EXPECT_FALSE(ims_sip::icid_value(resip::Token()));
}

// Messages an endpoint's handler received.
class Inbox {
public:
    ims_sip::Endpoint::Handler handler() {
        return [this](std::unique_ptr<resip::SipMessage> message) {
            const std::scoped_lock lock(mutex_);
            messages_.push_back(std::move(message));
            arrived_.notify_all();
        };
    }
    std::unique_ptr<resip::SipMessage> next() {
        std::unique_lock lock(mutex_);
        if (!arrived_.wait_for(lock, 5s, [this] { return !messages_.empty(); })) {
            return nullptr;
        }
        auto message = std::move(messages_.front());
        messages_.pop_front();
        return message;
    }

private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::deque<std::unique_ptr<resip::SipMessage>> messages_;
};

// ctest runs each test in a process of its own, several at once: each has its own ports, below
// those that the system gives out.
const std::uint16_t kUePort = static_cast<std::uint16_t>(25470 + ::getpid() % 700 * 10);
const std::uint16_t kCscfPort = kUePort + 1;
const std::uint16_t kClosedPort = kUePort + 9;

ims_sip::EndpointConfig loopback(const std::string& name, std::uint16_t port) {
    return {.name = name, .address = "127.0.0.1", .port = port};
}

void register_and_challenge(bool tcp) {
    Inbox ue_inbox;
    Inbox cscf_inbox;
    ims_sip::Endpoint ue(loopback("ue", kUePort), ue_inbox.handler());
    ims_sip::Endpoint cscf(loopback("cscf", kCscfPort), cscf_inbox.handler());

    ue.send(parse(register_text(tcp ? "tcp" : "udp", kUePort, kCscfPort, tcp)));
    const auto request = cscf_inbox.next();
    ASSERT_TRUE(request);
    ASSERT_TRUE(request->isRequest());
    EXPECT_EQ(request->method(), resip::REGISTER);
    EXPECT_EQ(request->header(resip::h_Paths).front().uri().host(), "pcscf.ims.test");
    EXPECT_EQ(request->header(resip::h_PVisitedNetworkIDs).front().value(), "visited.test");
    EXPECT_EQ(ims_sip::icid_value(request->header(resip::h_PChargingVector)), "icid-1");
    const resip::ExtensionParameter spi_c("spi-c");
    EXPECT_EQ(request->header(resip::h_SecurityClients).front().param(spi_c), "111");

    // TS 24.229 5.4.1.2.1A: the challenge, with IK and CK for the P-CSCF.
    const resip::ExtensionParameter ik("ik");
    const resip::ExtensionParameter ck("ck");
    auto challenge = std::unique_ptr<resip::SipMessage>(resip::Helper::makeResponse(*request, 401));
    resip::Auth auth;
    auth.scheme() = "Digest";
    auth.param(resip::p_realm) = "ims.test";
    auth.param(resip::p_nonce) = resip::Data(ims_sip::make_aka_nonce(kRand, kAutn));
    auth.param(resip::p_algorithm) = "AKAv1-MD5";
    auth.param(ik) = "000102030405060708090a0b0c0d0e0f";
    auth.param(ck) = "101112131415161718191a1b1c1d1e1f";
    challenge->header(resip::h_WWWAuthenticates).push_back(auth);
    cscf.send(std::move(challenge));

    const auto response = ue_inbox.next();
    ASSERT_TRUE(response);
    ASSERT_TRUE(response->isResponse());
    EXPECT_EQ(response->header(resip::h_StatusLine).statusCode(), 401);
    auto& received = response->header(resip::h_WWWAuthenticates).front();
    const auto nonce = ims_sip::parse_aka_nonce(received.param(resip::p_nonce).c_str());
    ASSERT_TRUE(nonce);
    EXPECT_EQ(nonce->rand, kRand);
    EXPECT_EQ(received.param(ik), "000102030405060708090a0b0c0d0e0f");
    // TS 24.229 5.2.2.2: the P-CSCF removes both before the challenge goes to the UE.
    received.remove(ik);
    received.remove(ck);
    EXPECT_FALSE(received.exists(ik));
    EXPECT_FALSE(received.exists(ck));
}

TEST(ImsSipEndpoint, RegisterAndChallengeOverUdp) {
    register_and_challenge(false);
}

TEST(ImsSipEndpoint, RegisterAndChallengeOverTcp) {
    register_and_challenge(true);
}

TEST(ImsSipEndpoint, AnUnreachableNextHopGivesAnErrorResponse) {
    Inbox inbox;
    ims_sip::Endpoint ue(loopback("ue", kUePort), inbox.handler());
    // Nothing listens on that TCP port.
    ue.send(parse(register_text("dead", kUePort, kClosedPort, true)));
    const auto response = inbox.next();
    ASSERT_TRUE(response);
    ASSERT_TRUE(response->isResponse());
    EXPECT_EQ(response->header(resip::h_StatusLine).statusCode(), 503);
}

TEST(ImsSipEndpoint, AnAddressInUseIsReportedAtStart) {
    Inbox inbox;
    const ims_sip::Endpoint first(loopback("first", kCscfPort), inbox.handler());
    EXPECT_THROW(ims_sip::Endpoint(loopback("second", kCscfPort), inbox.handler()),
                 std::runtime_error);
    auto none = loopback("none", kUePort);
    none.udp = none.tcp = false;
    EXPECT_THROW(ims_sip::Endpoint(none, inbox.handler()), std::runtime_error);
}

// A plain UDP socket, to send what a SIP stack would not.
class RawUdp {
public:
    RawUdp() : fd_(::socket(AF_INET, SOCK_DGRAM, 0)) {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(fd_, reinterpret_cast<const sockaddr*>(&local), sizeof(local));
        socklen_t length = sizeof(local);
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&local), &length);
        port_ = ntohs(local.sin_port);
        const timeval timeout{.tv_sec = 2, .tv_usec = 0};
        ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    }
    ~RawUdp() { ::close(fd_); }
    RawUdp(const RawUdp&) = delete;
    RawUdp& operator=(const RawUdp&) = delete;

    int port() const { return port_; }
    void send(const std::string& text) const {
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(kCscfPort);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::sendto(
            fd_, text.data(), text.size(), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    }
    std::string receive() const {
        std::string buffer(65'536, '\0');
        const auto length = ::recv(fd_, buffer.data(), buffer.size(), 0);
        buffer.resize(length > 0 ? static_cast<std::size_t>(length) : 0);
        return buffer;
    }

private:
    int fd_;
    int port_ = 0;
};

TEST(ImsSipEndpoint, MalformedDatagramsDoNotStopIt) {
    Inbox inbox;
    ims_sip::Endpoint cscf(loopback("cscf", kCscfPort), inbox.handler());
    const RawUdp client;
    client.send("not SIP at all");
    client.send(std::string(2000, '\0'));
    client.send("REGISTER sip:x SIP/2.0\r\n\r\n");
    client.send("SIP/2.0 999999 x\r\nVia: ;;;\r\n\r\n");
    client.send(register_text("good", client.port(), kCscfPort));
    for (int i = 0; i < 5; ++i) {
        const auto message = inbox.next();
        ASSERT_TRUE(message) << "the endpoint stopped delivering requests";
        if (message->header(resip::h_CallId).value() == "good") {
            return;
        }
    }
    FAIL() << "the well-formed request did not arrive";
}

TEST(ImsSipEndpoint, ASlowHandlerMakesTheStackRefuseNewRequests) {
    std::atomic<int> handled = 0;
    std::atomic<bool> blocked = true;
    auto config = loopback("cscf", kCscfPort);
    config.max_queued_messages = 20;
    ims_sip::Endpoint cscf(config, [&](std::unique_ptr<resip::SipMessage>) {
        ++handled;
        while (blocked) {
            std::this_thread::sleep_for(1ms);
        }
    });
    const RawUdp client;
    constexpr int kSent = 200;
    for (int i = 0; i < kSent; ++i) {
        client.send(register_text("load" + std::to_string(i), client.port(), kCscfPort));
        std::this_thread::sleep_for(1ms);
    }
    const std::string refusal = client.receive();
    EXPECT_TRUE(refusal.starts_with("SIP/2.0 503")) << refusal;
    EXPECT_NE(refusal.find("Retry-After"), std::string::npos) << refusal;
    blocked = false;
    std::this_thread::sleep_for(300ms);
    EXPECT_LT(handled, kSent / 2); // the queue stayed near its limit
}

} // namespace
