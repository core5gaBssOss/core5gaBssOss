// ADR-0912: the NSWOF: identities (TS 23.003 28.7), the messages of SWa' (TS 29.273, RFC 6733,
// RFC 4072), the course of a login (TS 33.501 S.3.2) and the Diameter peers.

#include "sbi_core/http2_client.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>

#include "ausf_client.hpp"
#include "diameter_core/dictionary.hpp"
#include "logins.hpp"
#include "swa_listener.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using namespace nswof;
namespace dict = diameter_core::dictionary;

const std::vector<Plmn> kHome{{"234", "15"}, {"999", "070"}};

TEST(NswoIdentity, IsTheSuciOfTs23003) {
    // The examples of 28.7.9.2.
    EXPECT_EQ(suci_of("type0.rid678.schid0.userid0999999999@5gc-nswo.mnc015.mcc234."
                      "3gppnetwork.org",
                      kHome),
              "suci-0-234-15-678-0-0-0999999999");
    EXPECT_EQ(suci_of("5gc-nswo.mnc015.mcc234.3gppnetwork.org!type0.rid678.schid0."
                      "userid0999999999@5gc-nswo.mnc071.mcc610.3gppnetwork.org",
                      kHome),
              "suci-0-234-15-678-0-0-0999999999");
    const std::string point(64, 'a');
    EXPECT_EQ(suci_of("type0.rid0.schid1.hnkey27.ecckey" + point +
                          ".cip0123456789.mac0011223344556677@5GC-NSWO.mnc070.mcc999."
                          "3gppnetwork.org",
                      kHome),
              "suci-0-999-070-0-1-27-" + point + "01234567890011223344556677");
}

TEST(NswoIdentity, OthersHaveNoBusinessHere) {
    for (const std::string nai : {
             "",
             "0234150999999999@wlan.mnc015.mcc234.3gppnetwork.org", // EPS NSWO
             "type0.rid678.schid0.userid0999999999@5gc.mnc015.mcc234.3gppnetwork.org",
             "type0.rid678.schid0.userid0999999999@5gc-nswo.mnc016.mcc234.3gppnetwork.org",
             "type1.rid678.schid0.useridanonymous@5gc-nswo.mnc015.mcc234.3gppnetwork.org",
             "type0.rid678.schid0.userid09/../99@5gc-nswo.mnc015.mcc234.3gppnetwork.org",
             "@5gc-nswo.mnc015.mcc234.3gppnetwork.org",
         }) {
        EXPECT_FALSE(suci_of(nai, kHome).has_value()) << nai;
    }
}

const Identity kSelf{"nswof.test", "test", 0x7F000001};

diameter_core::Avp avp(std::uint32_t code, Bytes data) {
    diameter_core::Avp out;
    out.code = code;
    out.flags = diameter_core::AvpFlag::kMandatory;
    out.data = std::move(data);
    return out;
}
diameter_core::Avp avp(std::uint32_t code, const std::string& text) {
    return avp(code, Bytes(text.begin(), text.end()));
}
diameter_core::Avp avp(std::uint32_t code, std::uint32_t number) {
    return avp(code, diameter_core::encode_unsigned32(number));
}

Message request(std::uint32_t command, std::uint32_t application = 0) {
    Message out;
    out.header.flags =
        diameter_core::CommandFlag::kRequest | diameter_core::CommandFlag::kProxiable;
    out.header.command_code = command;
    out.header.application_id = application;
    out.header.hop_by_hop_id = 7;
    out.header.end_to_end_id = 9;
    return out;
}

Message eap_request(const std::string& session, const Bytes& eap) {
    auto out = request(kEapCommand, kSwaApplication);
    out.avps = {avp(dict::Avp::kSessionId, session),
                avp(dict::Avp::kAuthApplicationId, kSwaApplication),
                avp(dict::Avp::kOriginHost, std::string("wlan.test")),
                avp(dict::Avp::kOriginRealm, std::string("test")),
                avp(274, 3U),
                avp(462, eap)};
    return out;
}

TEST(NswoSwa, AnswersAreThoseOfTheRfcs) {
    const Bytes eap{2, 1, 0, 5, 1};
    const auto asked = eap_request("s;1", eap);
    Unusable why;
    const auto got = eap_request_of(asked, why);
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(got->session_id, "s;1");
    EXPECT_EQ(got->eap, eap);

    const auto answer = decode(encode(eap_answer(asked,
                                                 kSelf,
                                                 {.result = result::kSuccess,
                                                  .eap = {3, 1, 0, 4},
                                                  .msk = Bytes(64, 0x5A),
                                                  .user_name = "u",
                                                  .session_seconds = 60})));
    ASSERT_TRUE(answer.has_value());
    EXPECT_FALSE(answer->is_request());
    EXPECT_EQ(answer->header.flags, diameter_core::CommandFlag::kProxiable);
    EXPECT_EQ(answer->header.hop_by_hop_id, 7U);
    EXPECT_EQ(answer->header.end_to_end_id, 9U);
    ASSERT_FALSE(answer->avps.empty());
    EXPECT_EQ(answer->avps.front().code, 263U) << "the Session-Id is first (RFC 6733 8.8)";
    EXPECT_EQ(answer->number(268), 2001U);
    EXPECT_EQ(answer->number(258), 16777250U);
    EXPECT_EQ(answer->number(274), 3U);
    EXPECT_EQ(answer->text(1), "u");
    EXPECT_EQ(answer->number(27), 60U);
    EXPECT_EQ(answer->text(464), std::string(64, 'Z'));
    const auto* trusted = diameter_core::find_avp(answer->avps, 1503, 10415);
    ASSERT_NE(trusted, nullptr);
    EXPECT_EQ(trusted->data, (Bytes{0, 0, 0, 1})); // UNTRUSTED

    const auto refused = eap_answer(
        asked,
        kSelf,
        {.result = result::kAuthenticationRejected, .eap = {4, 1, 0, 4}, .msk = Bytes(64, 1)});
    EXPECT_EQ(diameter_core::find_avp(refused.avps, 464), nullptr) << "no key without a login";
    const auto busy = eap_answer(asked, kSelf, {.result = result::kTooBusy});
    EXPECT_NE(busy.header.flags & diameter_core::CommandFlag::kError, 0);
}

TEST(NswoSwa, WhatIsMissingIsNamed) {
    auto asked = eap_request("s", {2, 1, 0, 5, 1});
    asked.avps.pop_back();
    Unusable why;
    EXPECT_FALSE(eap_request_of(asked, why).has_value());
    EXPECT_EQ(why.result, result::kMissingAvp);
    EXPECT_EQ(why.missing_avp, 462U);
    const auto answer = missing_avp(asked, kSelf, why.missing_avp);
    const auto* failed = diameter_core::find_avp(answer.avps, 279);
    ASSERT_NE(failed, nullptr);
    const auto inner = diameter_core::decode_avps(failed->data);
    ASSERT_TRUE(inner.has_value() && inner->size() == 1);
    EXPECT_EQ(inner->front().code, 462U);

    asked = eap_request("s", {2, 1, 0, 5, 1});
    asked.avps[4] = avp(274, 1U); // AUTHENTICATE_ONLY
    EXPECT_FALSE(eap_request_of(asked, why).has_value());
    EXPECT_EQ(why.result, result::kInvalidAvpValue);
}

class FakeAusf : public Ausf {
public:
    tl::expected<Step, Error> begin(const std::string& suci) override {
        begun.push_back(suci);
        if (down) {
            return tl::make_unexpected(Error::Unavailable);
        }
        return Step{
            .session = "ctx-" + std::to_string(begun.size()), .eap = {1, 5, 0, 4}, .msk = {}};
    }
    tl::expected<Step, Error> go_on(const std::string& session, const Bytes& eap) override {
        answered.push_back(session);
        if (eap.at(4) == 9) { // "wrong"
            return Step{.session = {}, .eap = {4, 5, 0, 4}, .msk = {}};
        }
        if (eap.at(4) == 8) { // "once more"
            return Step{.session = session, .eap = {1, 6, 0, 4}, .msk = {}};
        }
        return Step{.session = {}, .eap = {3, 5, 0, 4}, .msk = Bytes(64, 7)};
    }
    std::vector<std::string> begun;
    std::vector<std::string> answered;
    bool down = false;
};

EapRequest identity(const std::string& session) {
    const std::string nai =
        "type0.rid0.schid0.userid0999999999@5gc-nswo.mnc015.mcc234.3gppnetwork.org";
    Bytes eap{2, 1, 0, static_cast<std::uint8_t>(5 + nai.size()), 1};
    eap.insert(eap.end(), nai.begin(), nai.end());
    return {.session_id = session, .user_name = nai, .eap = eap};
}
EapRequest response(const std::string& session, std::uint8_t type) {
    return {.session_id = session, .user_name = {}, .eap = {2, 5, 0, 5, type}};
}

TEST(NswoLogins, GiveTheWlanAKeyWhenTheUeIsKnown) {
    FakeAusf ausf;
    Logins logins({.home = kHome, .session_seconds = 3600}, ausf);
    const auto now = Clock::now();
    const auto challenge = logins.handle("ap", identity("s"), now);
    EXPECT_EQ(challenge.result, result::kMultiRoundAuth);
    EXPECT_EQ(challenge.eap, (Bytes{1, 5, 0, 4}));
    EXPECT_TRUE(challenge.msk.empty());
    EXPECT_EQ(ausf.begun, std::vector<std::string>{"suci-0-234-15-0-0-0-0999999999"});

    EXPECT_EQ(logins.handle("ap", response("s", 8), now).result, result::kMultiRoundAuth);
    const auto done = logins.handle("ap", response("s", 50), now);
    EXPECT_EQ(done.result, result::kSuccess);
    EXPECT_EQ(done.msk, Bytes(64, 7));
    EXPECT_EQ(done.session_seconds, 3600U);
    EXPECT_EQ(done.user_name, identity("s").user_name);
    EXPECT_EQ(ausf.answered, (std::vector<std::string>{"ctx-1", "ctx-1"}));
    EXPECT_EQ(logins.open(), 0U);
    EXPECT_EQ(logins.handle("ap", response("s", 50), now).result, result::kUnknownSession);
}

TEST(NswoLogins, FollowTheSettings) {
    FakeAusf ausf;
    Logins logins({.home = {{.mcc = "001", .mnc = "01"}}, .most_logins = 1}, ausf);
    const auto now = Clock::now();
    EXPECT_EQ(logins.handle("ap", identity("s"), now).result, result::kAuthenticationRejected);
    logins.set({.home = kHome, .login_time = 5s, .most_logins = 1, .session_seconds = 60});
    EXPECT_EQ(logins.handle("ap", identity("s"), now).result, result::kMultiRoundAuth);
    EXPECT_EQ(logins.handle("ap", identity("t"), now).result, result::kTooBusy);
    logins.set({.home = kHome, .login_time = 5s, .most_logins = 2, .session_seconds = 60});
    EXPECT_EQ(logins.handle("ap", identity("t"), now).result, result::kMultiRoundAuth);
    EXPECT_EQ(logins.handle("ap", response("s", 50), now).session_seconds, 60U);
    EXPECT_EQ(logins.handle("ap", response("t", 50), now + 6s).result, result::kUnknownSession);
}

TEST(NswoLogins, EndWithoutAKeyOtherwise) {
    FakeAusf ausf;
    Logins logins({.home = kHome, .login_time = 30s, .most_logins = 1}, ausf);
    const auto now = Clock::now();
    ASSERT_EQ(logins.handle("ap", identity("s"), now).result, result::kMultiRoundAuth);
    EXPECT_EQ(logins.handle("other", response("s", 50), now).result, result::kUnknownSession)
        << "a session belongs to its access network";
    EXPECT_EQ(logins.handle("ap", identity("t"), now).result, result::kTooBusy);
    const auto wrong = logins.handle("ap", response("s", 9), now);
    EXPECT_EQ(wrong.result, result::kAuthenticationRejected);
    EXPECT_EQ(wrong.eap, (Bytes{4, 5, 0, 4}));
    EXPECT_TRUE(wrong.msk.empty());

    ASSERT_EQ(logins.handle("ap", identity("s"), now).result, result::kMultiRoundAuth);
    EXPECT_EQ(logins.handle("ap", response("s", 50), now + 31s).result, result::kUnknownSession);
    ausf.down = true;
    EXPECT_EQ(logins.handle("ap", identity("s"), now).result, result::kUnableToComply);
    auto foreign = identity("s");
    foreign.eap.back() = 'x';
    EXPECT_EQ(logins.handle("ap", foreign, now).result, result::kAuthenticationRejected);
    EXPECT_EQ(logins.handle("ap", {.session_id = "s", .user_name = {}, .eap = {1, 1, 0, 5, 1}}, now)
                  .result,
              result::kInvalidAvpValue)
        << "a WLAN does not send EAP requests";
}

TEST(NswoLogins, TroubleOfOursIsNotThatOfThePhone) {
    const auto problem = [](const std::string& cause) { return R"({"cause":")" + cause + "\"}"; };
    EXPECT_EQ(error_of(403, problem("AUTHENTICATION_REJECTED")), Ausf::Error::Rejected);
    EXPECT_EQ(error_of(404, problem("USER_NOT_FOUND")), Ausf::Error::Rejected);
    // The NRF does not know us yet, or the token is not for this service.
    EXPECT_EQ(error_of(401, ""), Ausf::Error::Unavailable);
    EXPECT_EQ(error_of(403, ""), Ausf::Error::Unavailable);
    EXPECT_EQ(error_of(403, R"({"cause":5})"), Ausf::Error::Unavailable);
    EXPECT_EQ(error_of(500, problem("SYSTEM_FAILURE")), Ausf::Error::Unavailable);
}

class Peer {
public:
    explicit Peer(unsigned short port) : socket_(ioc_) {
        socket_.connect({boost::asio::ip::make_address("127.0.0.1"), port});
        timeval limit{.tv_sec = 5, .tv_usec = 0};
        ::setsockopt(socket_.native_handle(), SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    }
    void send(const Message& message) { send(encode(message)); }
    void send(const Bytes& bytes) { boost::asio::write(socket_, boost::asio::buffer(bytes)); }
    std::optional<Message> read() { // nullopt: closed
        Bytes bytes(20);
        if (!fill(bytes, 0)) {
            return std::nullopt;
        }
        bytes.resize(static_cast<std::size_t>(bytes[2]) << 8 | bytes[3]);
        return fill(bytes, 20) ? decode(bytes) : std::nullopt;
    }
    std::uint32_t open(const std::string& host, std::uint32_t application = kSwaApplication) {
        auto cer = request(dict::Command::kCapabilitiesExchange);
        cer.avps = {avp(dict::Avp::kOriginHost, host),
                    avp(dict::Avp::kOriginRealm, std::string("test")),
                    avp(dict::Avp::kAuthApplicationId, application)};
        send(cer);
        const auto cea = read();
        return cea.has_value() ? cea->number(268).value_or(0) : 0;
    }

private:
    bool fill(Bytes& bytes, std::size_t from) {
        while (from < bytes.size()) {
            const auto got = ::recv(socket_.native_handle(), &bytes[from], bytes.size() - from, 0);
            if (got <= 0) {
                return false;
            }
            from += static_cast<std::size_t>(got);
        }
        return true;
    }
    boost::asio::io_context ioc_;
    boost::asio::ip::tcp::socket socket_;
};

SwaListener::Config listener_config() {
    SwaListener::Config out;
    out.address = "127.0.0.1";
    out.self = kSelf;
    out.peers = {"wlan.test"};
    return out;
}

TEST(NswoPeers, OnlyKnownOnesGetIn) {
    const SwaListener listener(listener_config(),
                               [](const std::string&, const EapRequest&) { return EapAnswer{}; });
    Peer known(listener.port());
    EXPECT_EQ(known.open("wlan.test"), result::kSuccess);
    Peer stranger(listener.port());
    EXPECT_EQ(stranger.open("evil.test"), result::kUnknownPeer);
    EXPECT_FALSE(stranger.read().has_value()) << "closed";
    Peer other(listener.port());
    EXPECT_EQ(other.open("wlan.test", 4), result::kNoCommonApplication);
    Peer hasty(listener.port());
    hasty.send(eap_request("s", {2, 1, 0, 5, 1}));
    EXPECT_FALSE(hasty.read().has_value());
    Peer noise(listener.port());
    noise.send(Bytes(40, 'G'));
    EXPECT_FALSE(noise.read().has_value());
}

TEST(NswoPeers, TheOperatorChangesWhoGetsIn) {
    SwaListener listener(listener_config(),
                         [](const std::string&, const EapRequest&) { return EapAnswer{}; });
    Peer before(listener.port());
    ASSERT_EQ(before.open("wlan.test"), result::kSuccess);
    listener.allow({"new.test"});
    Peer added(listener.port());
    EXPECT_EQ(added.open("new.test"), result::kSuccess);
    Peer removed(listener.port());
    EXPECT_EQ(removed.open("wlan.test"), result::kUnknownPeer);
    before.send(eap_request("s", {2, 1, 0, 5, 1}));
    EXPECT_TRUE(before.read().has_value()) << "an open connection stays";
}

TEST(NswoPeers, OneSlowLoginDoesNotHoldTheOthers) {
    std::atomic<bool> go{false};
    const SwaListener listener(
        listener_config(), [&](const std::string& peer, const EapRequest& asked) {
            while (asked.session_id == "slow" && !go) {
                std::this_thread::sleep_for(1ms);
            }
            return EapAnswer{
                .result = result::kMultiRoundAuth, .eap = asked.eap, .user_name = peer};
        });
    Peer wlan(listener.port());
    ASSERT_EQ(wlan.open("wlan.test"), result::kSuccess);
    wlan.send(eap_request("slow", {2, 1, 0, 5, 1}));
    wlan.send(eap_request("fast", {2, 1, 0, 5, 1}));
    wlan.send(request(dict::Command::kDeviceWatchdog));
    wlan.send(request(dict::Command::kReAuth));
    int seen = 0;
    for (int i = 0; i < 3; ++i) {
        const auto got = wlan.read();
        ASSERT_TRUE(got.has_value());
        if (got->header.command_code == kEapCommand) {
            EXPECT_EQ(got->text(263), "fast");
            EXPECT_EQ(got->text(1), "wlan.test");
        } else if (got->header.command_code == dict::Command::kReAuth) {
            EXPECT_EQ(got->number(268), result::kCommandUnsupported);
        } else {
            EXPECT_EQ(got->number(268), result::kSuccess);
        }
        ++seen;
    }
    EXPECT_EQ(seen, 3);
    go = true;
    const auto late = wlan.read();
    ASSERT_TRUE(late.has_value());
    EXPECT_EQ(late->text(263), "slow");
    wlan.send(request(dict::Command::kDisconnectPeer));
    EXPECT_EQ(wlan.read().value_or(Message{}).number(268), result::kSuccess);
    EXPECT_FALSE(wlan.read().has_value());
}

TEST(NswoPeers, SilenceEndsAConnection) {
    auto config = listener_config();
    config.watchdog = 100ms;
    const SwaListener listener(std::move(config),
                               [](const std::string&, const EapRequest&) { return EapAnswer{}; });
    Peer wlan(listener.port());
    ASSERT_EQ(wlan.open("wlan.test"), result::kSuccess);
    const Peer mute(listener.port());
    const auto asked = wlan.read();
    ASSERT_TRUE(asked.has_value());
    EXPECT_TRUE(asked->is_request());
    EXPECT_EQ(asked->header.command_code, dict::Command::kDeviceWatchdog);
    EXPECT_FALSE(wlan.read().has_value()) << "nobody answered the watchdog";
    for (int i = 0; i < 200 && listener.connections() > 0; ++i) {
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_EQ(listener.connections(), 0U);
}

} // namespace
