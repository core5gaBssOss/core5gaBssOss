// ADR-0920: the IMS AS without sockets: the data channels of a session description (TS 26.114
// 6.2.10.1), the subscriptions of Nimsas_ImsEE (TS 29.175 5.5) and a call through it. ADR-0925: the
// DCSF's consent (TS 23.228 AC.7.1, TS 29.175 5.2 and 5.3) and what the DCSF makes of a user's
// data.

#include "sbi_core/uri.hpp"

#include <deque>
#include <functional>
#include <map>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/GenericContents.hxx>
#include <resip/stack/GenericUri.hxx>
#include <resip/stack/Helper.hxx>
#include <resip/stack/PrivacyCategory.hxx>

#include "TS29175_Nimsas_ImsSessionManagement_grp.hpp" // and TS 29.176
#include "aka_crypto/eap_aka_prime.hpp"
#include "applications.hpp"
#include "caller_cards.hpp"
#include "calls.hpp"
#include "channels.hpp"
#include "control.hpp"
#include "dcsf_client.hpp"
#include "events.hpp"
#include "external.hpp"
#include "rights.hpp"
#include "sessions.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using imsas::Channel;
using nlohmann::json;

constexpr const char* kAlice = "sip:alice@ims.test";
constexpr const char* kBob = "tel:+15550100";

const std::string kVoice = "v=0\r\no=- 1 1 IN IP4 192.0.2.10\r\ns=-\r\nc=IN IP4 192.0.2.10\r\n"
                           "t=0 0\r\nm=audio 5000 RTP/AVP 96\r\na=rtpmap:96 AMR/8000\r\n";
const std::string kBootstrap = "m=application 5002 UDP/DTLS/SCTP webrtc-datachannel\r\n"
                               "a=sctp-port:5000\r\n"
                               "a=dcmap:0 subprotocol=\"http\"\r\n"
                               "a=dcmap:100 subprotocol=\"http\"\r\n";
const std::string kGame = "m=application 5004 UDP/DTLS/SCTP webrtc-datachannel\r\n"
                          "a=sctp-port:5001\r\n"
                          "a=dcmap:1000 subprotocol=\"game\"\r\n"
                          "a=3gpp-req-app:\"game-1\"\r\n";

TEST(ImsChannels, StreamsBelow1000WithHttpAreBootstrapAndThoseFrom1000Application) {
    const auto channels = imsas::channels_of(kVoice + kBootstrap + kGame);
    EXPECT_EQ(channels,
              (std::set<Channel>{
                  {.stream = 0, .bootstrap = true, .used_by = "", .application = ""},
                  {.stream = 100, .bootstrap = true, .used_by = "", .application = ""},
                  {.stream = 1000, .bootstrap = false, .used_by = "", .application = "game-1"}}));
    EXPECT_TRUE(imsas::channels_of(kVoice).empty());
}

TEST(ImsChannels, ARefusedMediaDescriptionHasNoChannels) {
    auto refused = kVoice + kBootstrap;
    refused.replace(refused.find("m=application 5002"), 18, "m=application 0");
    EXPECT_TRUE(imsas::channels_of(refused).empty());
}

TEST(ImsChannels, GarbageIsNoChannel) {
    EXPECT_TRUE(imsas::channels_of("").empty());
    EXPECT_TRUE(imsas::channels_of("a=dcmap:0 subprotocol=\"http\"\r\n").empty());
    EXPECT_TRUE(imsas::channels_of("m=application 5 UDP/DTLS/SCTP webrtc-datachannel\r\n"
                                   "a=dcmap:x subprotocol=\"http\"\r\na=dcmap:\r\n")
                    .empty());
}

TEST(ImsChannels, ARefusedMediaDescriptionStaysInItsPlaceWithPort0) {
    const auto sdp = kVoice + kBootstrap + kGame;
    const auto media = imsas::data_media(sdp);
    ASSERT_EQ(media.size(), 2U);
    EXPECT_EQ(media[0].index, 1U);
    EXPECT_EQ(media[1].index, 2U);
    EXPECT_TRUE(media[0].understood && media[1].understood);
    EXPECT_EQ(media[1].sctp_port, 5001U);
    auto expected = sdp;
    expected.replace(expected.find("m=application 5004"), 18, "m=application 0");
    EXPECT_EQ(imsas::without_media(sdp, {2}), expected);
    EXPECT_EQ(imsas::data_media(expected).size(), 1U);
    EXPECT_EQ(imsas::without_media(sdp, {}), sdp);
    // Without a line end at the end, and with too many spaces.
    EXPECT_EQ(imsas::without_media("m=application  5004 X/SCTP y", {0}),
              "m=application  0 X/SCTP y");
}

TEST(ImsChannels, WhatIsNoImsDataChannelIsSeenButNotUnderstood) {
    const std::string line = "m=application 5004 UDP/DTLS/SCTP webrtc-datachannel\r\n";
    for (const std::string sdp : {line, // no stream is named
                                  line + "a=dcmap:7 subprotocol=\"chat\"\r\n",
                                  line + "a=dcmap:x subprotocol=\"http\"\r\n",
                                  kGame + "a=dcmap:7 subprotocol=\"chat\"\r\n",
                                  std::string("m=application 5004 tcp/dtls/sctp other\r\n"),
                                  std::string("m=application x UDP/DTLS/SCTP "
                                              "webrtc-datachannel\r\n")}) {
        const auto media = imsas::data_media(kVoice + sdp);
        ASSERT_EQ(media.size(), 1U) << sdp;
        EXPECT_FALSE(media[0].understood) << sdp;
    }
}

class ImsEvents : public ::testing::Test {
protected:
    struct Sent {
        std::string id;
        std::string url;
        json body;
    };
    imsas::Events::Clock::time_point now = std::chrono::sys_days{std::chrono::January / 1 / 2027};
    std::vector<Sent> sent;
    std::vector<imsas::Happening> open;
    imsas::Events events{{.limits = {.max_entries = 3, .max_per_consumer = 2}, .max_lifetime = 1h},
                         [this](const std::string& id, const std::string& url, const json& body) {
                             sent.push_back({id, url, body});
                         },
                         [this](const std::optional<std::string>&) { return open; },
                         [this] { return now; }};

    static json subscription(json options = json::object(), const std::string& correlation = "c1") {
        return {{"eventList", {{"1", {{"imsEvent", "ADC_ESTABLISHMENT"}}}}},
                {"subscriberId", kAlice},
                {"imsReportingOptions", std::move(options)},
                {"notificationURI", "https://nef.test/notify"},
                {"notificationCorrelationId", correlation}};
    }
    static imsas::Happening established(const std::string& user = kAlice) {
        return {.event = "ADC_ESTABLISHMENT",
                .user = user,
                .calling = kAlice,
                .called = kBob,
                .session = "s1",
                .applications = {"game-1"}};
    }
};

TEST_F(ImsEvents, OnlyTheUsersOwnEventIsReported) {
    const auto made = events.create("hss", subscription());
    ASSERT_TRUE(made);
    events.happened(established("sip:carol@ims.test"));
    auto other = established();
    other.event = "ADC_RELEASE";
    events.happened(other);
    EXPECT_TRUE(sent.empty());
    events.happened(established());
    ASSERT_EQ(sent.size(), 1U);
    EXPECT_EQ(sent[0].id, made->id);
    EXPECT_EQ(sent[0].url, "https://nef.test/notify");
    EXPECT_EQ(sent[0].body["notificationCorrelationId"], "c1");
    const auto& event = sent[0].body["eventNotifications"][0];
    EXPECT_EQ(event["event"], "ADC_ESTABLISHMENT");
    EXPECT_EQ(event["subscriberId"], kAlice);
    EXPECT_EQ(event["sessionId"], "s1");
    EXPECT_EQ(event["referenceId"], 1);
}

TEST_F(ImsEvents, TheSamePairReplacesTheSubscriptionAndKeepsItsCount) {
    const auto first = events.create("hss", subscription({{"maxNumOfReports", 2}}));
    ASSERT_TRUE(first);
    events.happened(established());
    const auto again = events.create("hss", subscription({{"maxNumOfReports", 2}}));
    ASSERT_TRUE(again);
    EXPECT_EQ(again->id, first->id);
    EXPECT_EQ(events.size(), 1U);
    events.happened(established());
    events.happened(established());
    EXPECT_EQ(sent.size(), 2U) << "the hand-over must not start the count again";
}

TEST_F(ImsEvents, ASubscriptionThatMadeItsLastReportSaysSoAndStaysSilent) {
    ASSERT_TRUE(events.create("hss", subscription({{"oneTimeNotification", true}})));
    events.happened(established());
    events.happened(established());
    EXPECT_EQ(sent.size(), 1U);
    const auto again = events.create("hss", subscription({{"oneTimeNotification", true}}));
    ASSERT_TRUE(again);
    EXPECT_EQ(again->subscription["imsReportingOptions"]["expiry"], "2027-01-01T00:00:00.000Z");
    events.happened(established());
    EXPECT_EQ(sent.size(), 1U);
}

TEST_F(ImsEvents, PeriodicReportsGoOutTogether) {
    ASSERT_TRUE(events.create(
        "hss",
        subscription({{"reportMode", "PERIODIC"}, {"reportPeriod", 60}, {"maxNumOfReports", 5}})));
    events.happened(established());
    events.happened(established());
    now += 59s;
    events.tick();
    EXPECT_TRUE(sent.empty());
    now += 1s;
    events.tick();
    ASSERT_EQ(sent.size(), 1U);
    EXPECT_EQ(sent[0].body["eventNotifications"].size(), 2U);
}

TEST_F(ImsEvents, ItEndsAtItsExpiryWhichIsBounded) {
    const auto made = events.create("hss", subscription());
    ASSERT_TRUE(made);
    // Up to a tenth earlier, so that not all expire together.
    const auto expiry = made->subscription["imsReportingOptions"]["expiry"].get<std::string>();
    EXPECT_GE(expiry, "2027-01-01T00:54:00.000Z");
    EXPECT_LE(expiry, "2027-01-01T01:00:00.000Z");
    now += 1h;
    events.tick();
    EXPECT_EQ(events.size(), 0U);
    events.happened(established());
    EXPECT_TRUE(sent.empty());
}

TEST_F(ImsEvents, ThePresentStateComesWithTheAnswer) {
    open = {established()};
    auto body = subscription();
    EXPECT_TRUE(events.create("hss", body)->reports.empty()) << "it was not asked for";
    body["eventList"]["1"]["reqCurrentStatus"] = true;
    const auto made = events.create("hss", body);
    ASSERT_TRUE(made);
    ASSERT_EQ(made->reports.size(), 1U);
    EXPECT_EQ(made->reports[0]["imsEvent"], "ADC_ESTABLISHMENT");
}

TEST_F(ImsEvents, WhatItCannotDoIsRefused) {
    auto body = subscription();
    body["eventList"]["1"]["imsEvent"] = "ADC_IWK_ESTABLISHMENT";
    EXPECT_FALSE(events.create("hss", body));
    body = subscription();
    body.erase("subscriberId");
    EXPECT_FALSE(events.create("hss", body)) << "neither a user nor any UE";
    EXPECT_FALSE(events.replace("none", subscription()));
    EXPECT_FALSE(events.remove("none"));
}

TEST_F(ImsEvents, AConsumerThatHasItsShareIsRefusedAndTheOthersAreNot) {
    ASSERT_TRUE(events.create("a", subscription(json::object(), "c1")));
    ASSERT_TRUE(events.create("a", subscription(json::object(), "c2")));
    EXPECT_FALSE(events.create("a", subscription(json::object(), "c3")));
    const auto other = events.create("b", subscription(json::object(), "c4"));
    ASSERT_TRUE(other);
    ASSERT_TRUE(events.replace(other->id, subscription(json::object(), "c5")));
    EXPECT_TRUE(events.remove(other->id));
    EXPECT_TRUE(events.create("b", subscription(json::object(), "c6")))
        << "the place is free again";
}

std::unique_ptr<resip::SipMessage> parse(const resip::SipMessage& m) {
    return std::unique_ptr<resip::SipMessage>(
        resip::SipMessage::make(resip::Data(resip::Data::from(m).c_str()), true));
}

int code(const resip::SipMessage& m) {
    return m.isResponse() ? m.header(resip::h_StatusLine).statusCode() : 0;
}

using imsas::sdp_of;
using imsas::set_sdp;

class ImsCalls : public ::testing::Test, public imsas::Sip {
protected:
    void send(Message m) override {
        if (m->isRequest()) {
            m->header(resip::h_Vias).front().transport() = "UDP";
            m->header(resip::h_Vias).front().sentHost() = "127.0.0.1";
        }
        sent.push_back(std::move(m));
    }
    void cancel(const resip::Data&, const resip::Tokens*) override {}

    std::vector<imsas::Happening> happened;
    std::deque<Message> sent;
    ims_sip::Relay::Clock::time_point now{1h};
    imsas::Calls calls{{.route_uri = "sip:127.0.0.1:6071", .max_calls = 2},
                       *this,
                       [this](const imsas::Happening& what) { happened.push_back(what); },
                       [this] { return now; }};

    static Message
    request(resip::MethodTypes method, unsigned sequence, const std::string& call = "call-1") {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(method);
        m->header(resip::h_RequestLine).uri() = resip::Uri(kBob);
        m->header(resip::h_From) = resip::NameAddr("<sip:alice@ims.test>;tag=caller");
        m->header(resip::h_To) = resip::NameAddr("<tel:+15550100>");
        m->header(resip::h_CallId).value() = resip::Data(call);
        m->header(resip::h_CSeq).method() = method;
        m->header(resip::h_CSeq).sequence() = sequence;
        m->header(resip::h_MaxForwards).value() = 70;
        resip::Via via;
        via.transport() = "UDP";
        via.sentHost() = "scscf.test";
        m->header(resip::h_Vias).push_back(via);
        m->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:ue@192.0.2.10:5090>"));
        return m;
    }
    static Message invite(const std::string& sdp, const std::string& call = "call-1") {
        auto m = request(resip::INVITE, 1, call);
        m->header(resip::h_Routes).push_back(resip::NameAddr("<sip:127.0.0.1:6071;lr>"));
        m->header(resip::h_Routes).push_back(resip::NameAddr("<sip:odi-1@scscf.test;lr>"));
        m->header(resip::h_PAssertedIdentities).push_back(resip::NameAddr("<sip:alice@ims.test>"));
        m->header(resip::ExtensionHeader("P-Served-User"))
            .push_back(resip::StringCategory("<sip:alice@ims.test>;sescase=orig;regstate=reg"));
        if (!sdp.empty()) {
            set_sdp(*m, sdp);
        }
        return m;
    }
    Message in_dialog(resip::MethodTypes method,
                      unsigned sequence,
                      const resip::NameAddr& route,
                      const std::string& sdp = {}) {
        auto m = request(method, sequence);
        m->header(resip::h_To).param(resip::p_tag) = "callee";
        m->header(resip::h_Routes).push_back(route);
        if (!sdp.empty()) {
            set_sdp(*m, sdp);
        }
        return m;
    }
    // The last request sent on.
    Message on() {
        while (!sent.empty()) {
            auto m = std::move(sent.front());
            sent.pop_front();
            if (m->isRequest()) {
                return m;
            }
        }
        ADD_FAILURE() << "nothing was sent on";
        return std::make_unique<resip::SipMessage>();
    }
    void answer(const resip::SipMessage& to, int status, const std::string& sdp = {}) {
        const std::unique_ptr<resip::SipMessage> m(resip::Helper::makeResponse(to, status));
        m->header(resip::h_To).param(resip::p_tag) = "callee";
        if (!sdp.empty()) {
            set_sdp(*m, sdp);
        }
        EXPECT_TRUE(calls.response(*parse(*m)));
    }
    std::vector<std::string> events_seen() {
        std::vector<std::string> out;
        for (const auto& what : std::exchange(happened, {})) {
            out.push_back(what.event);
        }
        return out;
    }
};

using Seen = std::vector<std::string>;

TEST_F(ImsCalls, ChannelsOpenWithTheAnswerChangeWithAReInviteAndCloseWithTheCall) {
    calls.request(parse(*invite(kVoice + kBootstrap)));
    auto first = on();
    const auto route = first->header(resip::h_RecordRoutes).front();
    EXPECT_EQ(route.uri().host(), "127.0.0.1") << "it stays in the path";
    EXPECT_EQ(first->header(resip::h_Routes).front().uri().user(), "odi-1");
    answer(*first, 183, kVoice + kBootstrap);
    EXPECT_TRUE(happened.empty()) << "nobody answered yet";
    answer(*first, 200);
    ASSERT_EQ(happened.size(), 1U);
    EXPECT_EQ(happened[0].user, kAlice);
    EXPECT_EQ(happened[0].calling, kAlice);
    EXPECT_EQ(happened[0].called, kBob);
    EXPECT_FALSE(happened[0].session.empty());
    EXPECT_EQ(events_seen(), Seen{"BDC_ESTABLISHMENT"});

    calls.request(parse(*in_dialog(resip::INVITE, 2, route, kVoice + kBootstrap + kGame)));
    answer(*on(), 200, kVoice + kBootstrap + kGame);
    ASSERT_EQ(happened.size(), 1U);
    EXPECT_EQ(happened[0].applications, std::set<std::string>{"game-1"});
    EXPECT_EQ(events_seen(), Seen{"ADC_ESTABLISHMENT"});
    EXPECT_EQ(calls.open(kAlice).size(), 2U);
    EXPECT_EQ(calls.open("sip:carol@ims.test").size(), 0U);

    calls.request(parse(*in_dialog(resip::BYE, 3, route)));
    EXPECT_EQ(events_seen(), (Seen{"BDC_RELEASE", "ADC_RELEASE"}));
    EXPECT_EQ(on()->method(), resip::BYE);
    EXPECT_EQ(calls.size(), 0U);
}

TEST_F(ImsCalls, ARefusedReInviteChangesNothing) {
    calls.request(parse(*invite(kVoice + kBootstrap)));
    auto first = on();
    answer(*first, 200, kVoice + kBootstrap);
    events_seen();
    const auto route = first->header(resip::h_RecordRoutes).front();
    calls.request(parse(*in_dialog(resip::INVITE, 2, route, kVoice)));
    answer(*on(), 488);
    EXPECT_TRUE(happened.empty());
    EXPECT_EQ(calls.open(kAlice).size(), 1U);
}

TEST_F(ImsCalls, WhenTheCalleeOffersTheAckHasTheAnswer) {
    calls.request(parse(*invite("")));
    auto first = on();
    answer(*first, 200, kVoice + kBootstrap);
    EXPECT_TRUE(happened.empty()) << "that was an offer";
    const auto route = first->header(resip::h_RecordRoutes).front();
    calls.request(parse(*in_dialog(resip::ACK, 1, route, kVoice + kBootstrap)));
    EXPECT_EQ(events_seen(), Seen{"BDC_ESTABLISHMENT"});
}

TEST_F(ImsCalls, AnUnansweredCallIsForgottenWithoutAnEvent) {
    calls.request(parse(*invite(kVoice + kBootstrap)));
    auto first = on();
    answer(*first, 183, kVoice + kBootstrap);
    answer(*first, 486);
    EXPECT_TRUE(happened.empty());
    EXPECT_EQ(calls.size(), 0U);
}

// ADR-1105, TS 23.228 AG.2.1.1: an application gets a channel to one side of a running call.
TEST_F(ImsCalls, GetsAChannelOfTheNetworkOnOneSideOnly) {
    std::vector<imsas::Calls::Ended> ended;
    calls.on_ended([&](const imsas::Calls::Ended& what) { ended.push_back(what); });
    calls.request(parse(*invite(kVoice)));
    auto first = on();
    const auto session = first->header(resip::h_RecordRoutes).front().uri().user();
    const auto route = first->header(resip::h_RecordRoutes).front();
    const std::string id(session.data(), session.size());
    std::optional<imsas::Calls::Outcome> outcome;
    const auto done = [&](const imsas::Calls::Outcome& what) { outcome = what; };
    const auto code_of = [&] { return outcome ? std::exchange(outcome, {})->code : 0; };
    calls.offer(id, false, {{"app", kGame}}, done);
    EXPECT_EQ(code_of(), 481) << "nobody has answered";
    answer(*first, 200, kVoice);
    calls.offer(id, false, {{"app", kGame}}, done);
    EXPECT_EQ(code_of(), 491) << "the ACK has not come";
    calls.request(parse(*in_dialog(resip::ACK, 1, route)));
    sent.clear();

    // To the other side: as if alice had asked.
    calls.offer(id, false, {{"app", kGame}}, done);
    const auto own = on();
    EXPECT_EQ(own->method(), resip::INVITE);
    EXPECT_EQ(own->header(resip::h_CSeq).sequence(), 2U);
    EXPECT_EQ(own->header(resip::h_From).param(resip::p_tag), "caller");
    EXPECT_EQ(own->header(resip::h_To).param(resip::p_tag), "callee");
    EXPECT_EQ(own->header(resip::h_Contacts).front().uri().user(), "ue") << "alice's";
    EXPECT_TRUE(sdp_of(*own)->ends_with(kGame));
    EXPECT_TRUE(sdp_of(*own)->contains("o=- 1 2 "));
    calls.request(parse(*in_dialog(resip::INVITE, 2, route, kVoice)));
    EXPECT_EQ(code(*sent.back()), 491) << "one offer at a time";
    sent.clear();
    EXPECT_EQ(code_of(), 0);
    auto theirs = kGame;
    theirs.replace(theirs.find("5004"), 4, "7004");
    answer(*own, 200, kVoice + theirs);
    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->media.at("app"), theirs);
    EXPECT_EQ(code_of(), 200);
    const auto ack = on();
    EXPECT_EQ(ack->method(), resip::ACK);
    EXPECT_EQ(ack->header(resip::h_CSeq).sequence(), 2U);
    EXPECT_EQ(events_seen(), Seen{"ADC_ESTABLISHMENT"});
    answer(*own, 200, kVoice + theirs); // once more: the ACK was lost
    EXPECT_EQ(on()->method(), resip::ACK);
    EXPECT_EQ(code_of(), 0);

    // Alice changes the call: bob must see a CSeq that goes up, and his channel.
    calls.request(parse(*in_dialog(resip::INVITE, 3, route, kVoice)));
    const auto passed = on();
    EXPECT_EQ(passed->header(resip::h_CSeq).sequence(), 4U);
    EXPECT_TRUE(sdp_of(*passed)->ends_with(kGame));
    answer(*passed, 200, kVoice + theirs);
    const auto back = std::move(sent.back());
    EXPECT_EQ(back->header(resip::h_CSeq).sequence(), 3U);
    EXPECT_EQ(sdp_of(*back), kVoice) << "alice knows of no channel";
    calls.request(parse(*in_dialog(resip::ACK, 3, route)));
    EXPECT_TRUE(happened.empty());

    // Bob closes it in an offer of his own; alice's side sees nothing of it.
    sent.clear();
    auto from_bob = in_dialog(resip::UPDATE, 1, route);
    from_bob->header(resip::h_From).param(resip::p_tag) = "callee";
    from_bob->header(resip::h_To).param(resip::p_tag) = "caller";
    auto closed = theirs;
    closed.replace(closed.find("7004"), 4, "0");
    set_sdp(*from_bob, kVoice + closed);
    calls.request(parse(*from_bob));
    const auto to_alice = on();
    EXPECT_EQ(to_alice->header(resip::h_CSeq).sequence(), 1U) << "nothing was sent to her";
    EXPECT_EQ(sdp_of(*to_alice), kVoice);
    answer(*to_alice, 200, kVoice);
    EXPECT_TRUE(sdp_of(*sent.back())->contains("m=application 0 "));
    ASSERT_EQ(ended.size(), 1U);
    EXPECT_EQ(ended[0].media, "app");
    EXPECT_FALSE(ended[0].by_served);
    EXPECT_EQ(events_seen(), Seen{"ADC_RELEASE"});

    calls.request(parse(*in_dialog(resip::BYE, 4, route)));
    EXPECT_EQ(on()->header(resip::h_CSeq).sequence(), 5U);
    ASSERT_EQ(ended.size(), 2U);
    EXPECT_EQ(ended[1].session, id);
    EXPECT_EQ(ended[1].media, "");
}

TEST_F(ImsCalls, GoesOnWhenThePhoneWantsNoApplication) {
    calls.request(parse(*invite(kVoice)));
    auto first = on();
    const auto route = first->header(resip::h_RecordRoutes).front();
    answer(*first, 200, kVoice);
    calls.request(parse(*in_dialog(resip::ACK, 1, route)));
    sent.clear();
    int code = 0;
    const auto id = std::string(route.uri().user().c_str());
    calls.offer(id, true, {{"app", kGame}}, [&](const auto& what) { code = what.code; });
    const auto own = on();
    EXPECT_EQ(own->header(resip::h_From).param(resip::p_tag), "callee") << "to alice herself";
    answer(*own, 488);
    EXPECT_EQ(code, 488);
    EXPECT_TRUE(happened.empty());
    calls.request(parse(*in_dialog(resip::INVITE, 2, route, kVoice)));
    EXPECT_EQ(sdp_of(*on()), kVoice);
}

// TS 23.228 AG.2.2.2 and AG.2.3: a call with nothing but a channel, from the network.
TEST_F(ImsCalls, StartsAndEndsACallItself) {
    std::vector<imsas::Calls::Ended> ended;
    calls.on_ended([&](const imsas::Calls::Ended& what) { ended.push_back(what); });
    int code_seen = 0;
    const auto done = [&](const imsas::Calls::Outcome& what) { code_seen = what.code; };
    const resip::Uri scscf("sip:scscf.test:6060");
    calls.start("s-1", kBob, kAlice, scscf, {{"app", kGame}}, done);
    const auto first = on();
    EXPECT_EQ(first->header(resip::h_RequestLine).uri().user(), "alice");
    EXPECT_EQ(first->header(resip::h_Routes).front().uri().host(), "scscf.test");
    EXPECT_TRUE(sdp_of(*first)->ends_with("t=0 0\r\n" + kGame)) << *sdp_of(*first);
    answer(*first, 180);
    EXPECT_EQ(code_seen, 0);
    answer(*first, 200, "v=0\r\no=u 1 1 IN IP4 1.1.1.1\r\ns=-\r\nt=0 0\r\n" + kGame);
    EXPECT_EQ(code_seen, 200);
    EXPECT_EQ(on()->method(), resip::ACK);
    EXPECT_EQ(events_seen(), Seen{"ADC_ESTABLISHMENT"});
    EXPECT_TRUE(calls.stop("s-1"));
    EXPECT_EQ(on()->method(), resip::BYE);
    EXPECT_EQ(events_seen(), Seen{"ADC_RELEASE"});
    EXPECT_FALSE(calls.stop("s-1"));
    EXPECT_EQ(ended.size(), 1U);

    // This time the phone hangs up: to the Contact that it got.
    calls.start("s-2", kBob, kAlice, scscf, {{"app", kGame}}, done);
    const auto second = on();
    answer(*second, 200, "v=0\r\no=u 1 1 IN IP4 1.1.1.1\r\ns=-\r\nt=0 0\r\n" + kGame);
    sent.clear();
    auto bye = request(resip::BYE, 9);
    bye->header(resip::h_To).param(resip::p_tag) = "x";
    bye->header(resip::h_RequestLine).uri() = second->header(resip::h_Contacts).front().uri();
    calls.request(parse(*bye));
    EXPECT_EQ(code(*sent.back()), 200);
    EXPECT_EQ(ended.size(), 2U);
    EXPECT_EQ(calls.size(), 0U);

    calls.start("s-3", kBob, kAlice, scscf, {{"app", kGame}}, done);
    answer(*on(), 486);
    EXPECT_EQ(code_seen, 486);
    EXPECT_EQ(calls.size(), 0U);
}

TEST_F(ImsCalls, ACallBeyondTheLimitGoesOnUnobserved) {
    for (const char* id : {"a", "b", "c"}) {
        calls.request(parse(*invite(kVoice + kBootstrap, id)));
        auto out = on();
        EXPECT_EQ(out->exists(resip::h_RecordRoutes), std::string(id) != "c");
    }
    EXPECT_EQ(calls.size(), 2U);
}

// The IMS AS with a DCSF: `dcsf` decides, jobs wait until run().
class ImsControl : public ImsCalls {
protected:
    imsas::Calls controlled{{.route_uri = "sip:127.0.0.1:6071", .controlled = true},
                            *this,
                            [this](const imsas::Happening& what) { happened.push_back(what); },
                            [this] { return now; }};
    std::vector<json> asked;
    std::vector<std::string> users;
    std::function<bool(const json&)> dcsf = [](const json&) { return true; };
    std::deque<std::function<void()>> jobs;
    bool room = true;
    imsas::Control control{controlled,
                           *this,
                           [this](const std::string& user, const json& notification) {
                               users.push_back(user);
                               asked.push_back(notification);
                               return dcsf(notification);
                           },
                           [this](std::function<void()> job) {
                               if (room) {
                                   jobs.push_back(std::move(job));
                               }
                               return room;
                           }};

    void run() {
        while (!jobs.empty()) {
            const auto job = std::move(jobs.front());
            jobs.pop_front();
            job();
        }
    }
    std::optional<imsas::Refusal> reject(const json& notification,
                                         const std::string& media,
                                         const std::string& what = "REJECT_MEDIA") {
        const auto session = notification.at("sessionId").get<std::string>();
        return control.instruct(
            session,
            {{"sessionId", session},
             {"mediaInstructionSet",
              {{media,
                {{"mediaId", media}, {"mediaResourceType", "DC"}, {"mediaInstruction", what}}}}}});
    }
    std::vector<int> codes() {
        std::vector<int> out;
        for (const auto& m : std::exchange(sent, {})) {
            out.push_back(code(*m));
        }
        return out;
    }
    void answer_on(const resip::SipMessage& to, int status, const std::string& sdp = {}) {
        const std::unique_ptr<resip::SipMessage> m(resip::Helper::makeResponse(to, status));
        m->header(resip::h_To).param(resip::p_tag) = "callee";
        if (!sdp.empty()) {
            set_sdp(*m, sdp);
        }
        EXPECT_TRUE(controlled.response(*parse(*m)));
    }
    static std::string refused(std::string sdp, const std::string& media) {
        const auto at = sdp.find(media);
        return sdp.replace(at, media.size(), "m=application 0");
    }
};

TEST_F(ImsControl, AnOfferWaitsForTheDcsfWhichIsToldWhoOffersWhat) {
    control.request(parse(*invite(kVoice + kBootstrap + kGame)));
    EXPECT_EQ(codes(), std::vector<int>{100}) << "nothing goes on before the DCSF has answered";
    run();
    ASSERT_EQ(asked.size(), 1U);
    EXPECT_EQ(users, std::vector<std::string>{kAlice});
    const auto& event = asked[0];
    EXPECT_EQ(event["notificationEvent"]["eventType"], "SESSION_ESTABLISHMENT_REQUEST");
    EXPECT_EQ(event["sessionInfo"],
              (json{{"callingIdentity", kAlice},
                    {"calledIdentity", kBob},
                    {"sessionCase", "ORIGINATING_IMS_SESSION"}}));
    ASSERT_EQ(event["mediaInfoList"].size(), 2U);
    const auto& game = event["mediaInfoList"]["2"];
    EXPECT_EQ(game["mediaId"], "2");
    EXPECT_EQ(game["mediaType"], "DC");
    EXPECT_EQ(game["dcMediaSpec"],
              (json{{"streams", {{"1000", json::object()}}},
                    {"receivedDcEndpoint", {{"sctpPort", 5001}}},
                    {"appBindingInfo",
                     {{"applicationId", "game-1"},
                      {"appDcInfoList", json::array({{{"streamId", 1000}}})}}}}));
    auto out = on();
    EXPECT_EQ(sdp_of(*out), kVoice + kBootstrap + kGame);

    answer_on(*out, 200, kVoice + kBootstrap + kGame);
    ASSERT_EQ(happened.size(), 2U);
    EXPECT_EQ(happened[0].session, event["sessionId"].get<std::string>())
        << "one session ID for both services";
}

TEST_F(ImsControl, ARejectedMediaDescriptionGoesOnWithPort0AndTheRestOfTheCallWithIt) {
    dcsf = [this](const json& event) { return !reject(event, "2").has_value(); };
    control.request(parse(*invite(kVoice + kBootstrap + kGame)));
    run();
    EXPECT_EQ(sdp_of(*on()), refused(kVoice + kBootstrap + kGame, "m=application 5004"));
}

TEST_F(ImsControl, WithoutTheDcsfsYesTheCallGoesOnWithoutDataChannels) {
    const auto voice_only =
        refused(refused(kVoice + kBootstrap + kGame, "m=application 5002"), "m=application 5004");
    dcsf = [](const json&) { return false; };
    control.request(parse(*invite(kVoice + kBootstrap + kGame, "a")));
    run();
    EXPECT_EQ(sdp_of(*on()), voice_only);

    dcsf = [](const json&) -> bool { throw std::runtime_error("no"); };
    control.request(parse(*invite(kVoice + kBootstrap + kGame, "b")));
    run();
    EXPECT_EQ(sdp_of(*on()), voice_only);

    room = false; // too much work: the DCSF is not asked
    control.request(parse(*invite(kVoice + kBootstrap + kGame, "c")));
    EXPECT_EQ(sdp_of(*on()), voice_only);
    EXPECT_EQ(asked.size(), 2U);
}

TEST_F(ImsControl, ACallWithoutDataChannelsDoesNotWait) {
    control.request(parse(*invite(kVoice)));
    EXPECT_EQ(sdp_of(*on()), kVoice);
    EXPECT_TRUE(asked.empty());
}

TEST_F(ImsControl, WhatNobodyCanJudgeIsRefusedWithoutAsking) {
    const std::string strange = "m=application 5006 UDP/DTLS/SCTP webrtc-datachannel\r\n";
    control.request(parse(*invite(kVoice + strange)));
    EXPECT_EQ(sdp_of(*on()), refused(kVoice + strange, "m=application 5006"));
    EXPECT_TRUE(asked.empty());

    // Hidden in a multipart body.
    auto m = invite("");
    resip::Mime mixed("multipart", "mixed");
    mixed.param(resip::p_boundary) = "x";
    m->setContents(std::make_unique<resip::GenericContents>(
        resip::Data("--x\r\nContent-Type: application/sdp\r\n\r\n" + kVoice + kGame + "--x--"),
        mixed));
    control.request(parse(*m));
    EXPECT_EQ(codes(), std::vector<int>{415});
}

TEST_F(ImsControl, ACancelledOfferIsNeverSentOn) {
    const auto offer = invite(kVoice + kGame);
    control.request(parse(*offer));
    codes();
    auto cancel = request(resip::CANCEL, 1);
    cancel->header(resip::h_Vias) = offer->header(resip::h_Vias);
    control.request(parse(*cancel));
    EXPECT_EQ(codes(), (std::vector<int>{200, 487}));
    run();
    EXPECT_TRUE(sent.empty());
    EXPECT_EQ(controlled.size(), 0U);
}

TEST_F(ImsControl, AChangeIsAskedAboutButNotWhatIsOpenAlready) {
    control.request(parse(*invite(kVoice + kBootstrap)));
    run();
    auto first = on();
    answer_on(*first, 200, kVoice + kBootstrap);
    const auto route = first->header(resip::h_RecordRoutes).front();

    control.request(parse(*in_dialog(resip::INVITE, 2, route, kVoice + kBootstrap)));
    auto again = on();
    EXPECT_EQ(asked.size(), 1U) << "a session refresh";
    answer_on(*again, 200, kVoice + kBootstrap);

    control.request(parse(*in_dialog(resip::INVITE, 3, route, kVoice + kBootstrap + kGame)));
    // Before the DCSF has answered, a second offer.
    codes();
    control.request(parse(*in_dialog(resip::UPDATE, 4, route, kVoice + kBootstrap + kGame)));
    EXPECT_EQ(codes(), std::vector<int>{491});
    run();
    ASSERT_EQ(asked.size(), 2U);
    EXPECT_EQ(asked[1]["notificationEvent"]["eventType"], "MEDIA_CHANGE_REQUEST");
    EXPECT_EQ(asked[1]["sessionId"], asked[0]["sessionId"]);
    EXPECT_EQ(asked[1]["mediaInfoList"].size(), 1U);
    EXPECT_TRUE(asked[1]["mediaInfoList"].contains("2"));
}

TEST_F(ImsControl, TheCalleesOfferLosesItsDataChannels) {
    control.request(parse(*invite("")));
    auto first = on();
    answer_on(*first, 200, kVoice + kGame);
    ASSERT_EQ(sent.size(), 1U);
    EXPECT_EQ(sdp_of(*sent.front()), refused(kVoice + kGame, "m=application 5004"));
}

TEST_F(ImsControl, OnlyAnInstructionForAWaitingOfferIsTaken) {
    std::vector<int> answers;
    dcsf = [&](const json& event) {
        const auto status = [](const std::optional<imsas::Refusal>& r) {
            return r ? r->status : 204;
        };
        answers = {status(reject(event, "1", "TERMINATE_MEDIA")), status(reject(event, "7"))};
        auto other = event;
        other["sessionId"] = "another";
        answers.push_back(status(reject(other, "1")));
        answers.push_back(status(reject(event, "1")));
        return true;
    };
    control.request(parse(*invite(kVoice + kGame)));
    run();
    EXPECT_EQ(answers, (std::vector<int>{501, 400, 404, 204}));
    EXPECT_EQ(reject(asked[0], "1")->status, 404) << "it does not wait any more";
}

json found(const std::string& uri, const json& domains) {
    json out{{"defaultNotificationSubscriptions",
              json::array({json{{"notificationType", "DC_SESSION_EVENT_NOTIFICATION"},
                                {"callbackUri", uri}}})}};
    if (!domains.is_null()) {
        out["dcsfInfo"] = {{"imsDomainNameList", domains}};
    }
    return out;
}

// ADR-1102, with an HSS of the test that counts as the real one does.
class CompanyCard : public ImsCalls {
protected:
    std::optional<sbi_core::http2::ClientResponse>
    hss(const std::string& method, const std::string& url, const std::string& body) {
        sbi_core::http2::ClientResponse out;
        if (url != "https://hss/nhss-ims-sdm/v1/" +
                       sbi_core::uri::encode_path_segment("impu-sip:alice@ims.test") +
                       "/repository-data/RCD") {
            out.status = 404;
            out.body = R"({"cause":"USER_NOT_FOUND"})";
            return out;
        }
        ++asked;
        if (silent) {
            return std::nullopt;
        }
        if (method == "PUT") {
            if (std::exchange(faster, false)) {
                stored["sequenceNumber"] = stored.at("sequenceNumber").get<int>() + 1;
            }
            const auto wanted = json::parse(body);
            out.status = stored.is_null() ? 201 : 200;
            if (!stored.is_null() &&
                wanted.at("sequenceNumber") != stored.at("sequenceNumber").get<int>() + 1) {
                out.status = 409;
                return out;
            }
            stored = wanted;
            return out;
        }
        out.status = stored.is_null() ? 404 : 200;
        out.body = stored.is_null() ? R"({"cause":"DATA_NOT_FOUND"})" : stored.dump();
        return out;
    }
    std::unique_ptr<imsas::CallerCards> make(bool keep_callers = false) {
        return std::make_unique<imsas::CallerCards>(
            imsas::CallerCards::Settings{.hss_base = "https://hss",
                                         .self_base = "https://as",
                                         .refresh = 300s,
                                         .most = 10,
                                         .keep_callers = keep_callers},
            [this](const auto& method, const auto& url, const auto& body) {
                return hss(method, url, body);
            },
            [](const std::function<void()>& job) {
                job();
                return true;
            },
            [this] { return now; });
    }
    // The Call-Info of a call that Alice starts, as the next server reads it.
    static std::string on_call(imsas::CallerCards& cards,
                               const std::string& own = {},
                               const char* privacy = nullptr,
                               const char* side = "orig") {
        auto m = invite("");
        m->header(resip::ExtensionHeader("P-Served-User")).front() =
            resip::StringCategory(resip::Data("<sip:alice@ims.test>;regstate=reg;sescase=") + side);
        if (!own.empty()) {
            const resip::HeaderFieldValue value(own.data(), static_cast<unsigned>(own.size()));
            m->header(resip::h_CallInfos)
                .push_back(resip::GenericUri(value, resip::Headers::CallInfo));
        }
        if (privacy != nullptr) {
            m->header(resip::h_Privacies).push_back(resip::PrivacyCategory(privacy));
        }
        cards.apply(*m);
        const auto got = parse(*m);
        if (!got->exists(resip::h_CallInfos)) {
            return {};
        }
        EXPECT_EQ(got->header(resip::h_CallInfos).size(), 1U);
        return resip::Data::from(got->header(resip::h_CallInfos).front()).c_str();
    }

    const std::string alice = "impu-sip:alice@ims.test";
    const json shop{{"rcdProp", {{"rcdUrl", "https://shop.example/card.json"}}}};
    const std::string shown = "<https://shop.example/card.json>;purpose=jcard;rcd-np";
    json stored;
    int asked = 0;
    bool silent = false;
    bool faster = false; // somebody else changes it in between
};

TEST_F(CompanyCard, GoesOnTheCallsItsUserStarts) {
    const auto cards = make();
    const auto made = cards->put(alice, "af-1", shop);
    EXPECT_EQ(made.status, 201) << made.body;
    EXPECT_TRUE(made.headers.contains("location"));
    EXPECT_EQ(on_call(*cards), shown);
    EXPECT_EQ(on_call(*cards, {}, nullptr, "term"), "") << "that call is another's";
    EXPECT_EQ(on_call(*cards, {}, "id"), "") << "the caller hides";
    EXPECT_EQ(on_call(*cards, {}, "none"), shown);
    EXPECT_EQ(on_call(*cards, "<https://fraud.example/bank.json>;purpose=jcard"), shown)
        << "a phone cannot say who it is";
    EXPECT_EQ(cards->remove(alice, "af-1").status, 204);
    EXPECT_EQ(on_call(*cards), "");
    EXPECT_EQ(on_call(*cards, "<https://fraud.example/bank.json>;purpose=jcard"), "");
    EXPECT_EQ(on_call(*cards, "<http://x.example/>;purpose=info"),
              "<http://x.example/>;purpose=info");
    EXPECT_EQ(cards->remove(alice, "af-1").status, 404);

    const auto trusting = make(true);
    EXPECT_EQ(on_call(*trusting, "<https://pbx.example/me.json>;purpose=jcard"),
              "<https://pbx.example/me.json>;purpose=jcard");
}

TEST_F(CompanyCard, TheCardItselfIsAJCard) {
    const auto cards = make();
    const json information{
        {"identifProps", {{"fns", {"City Bank"}}}},
        {"organProps", {{"logos", {"https://bank.example/logo.png"}}, {"orgs", {"City Bank"}}}},
        {"commsProps", {{"langs", {"en"}}}}};
    ASSERT_EQ(cards->put(alice, "af-1", {{"rcdProp", {{"rcdInfo", information}}}}).status, 201);
    const auto field = on_call(*cards);
    const std::string start = "<data:application/json;base64,";
    ASSERT_TRUE(field.starts_with(start)) << field;
    const auto text =
        resip::Data(field.substr(start.size(), field.find('>') - start.size())).base64decode();
    EXPECT_EQ(json::parse(std::string(text.data(), text.size())),
              json::parse(R"(["vcard",[["version",{},"text","4.0"],["fn",{},"text","City Bank"],
                  ["lang",{},"language-tag","en"],["logo",{},"uri","https://bank.example/logo.png"],
                  ["org",{},"text","City Bank"]]])"));
}

TEST_F(CompanyCard, WhatNoPhoneCouldTrustIsRefused) {
    const auto cards = make();
    for (const auto& bad : {
             json{{"rcdUrl", "http://shop.example/card.json"}},
             json{{"rcdUrl", "https://shop.example/>;purpose=icon"}},
             json{{"rcdUrl", "https://shop.example/\r\nVia: x"}},
             json{{"rcdSrvAddr", {{"fqdnList", {"rcd.example"}}}}},
             json{{"rcdUrl", "https://shop.example/"},
                  {"rcdInfo", {{"identifProps", {{"fns", {"Shop"}}}}}}},
             json{{"rcdInfo",
                   {{"identifProps", {{"fns", {"Shop"}}, {"photos", {"http://shop.example/a"}}}}}}},
             json{{"rcdInfo", {{"identifProps", {{"fns", {std::string(5000, 'x')}}}}}}},
             json::object(),
         }) {
        EXPECT_EQ(cards->put(alice, "af-1", {{"rcdProp", bad}}).status, 400) << bad;
    }
    EXPECT_EQ(asked, 0);
    EXPECT_EQ(cards->put("impu-sip:nobody@ims.test", "af-1", shop).status, 404);
}

TEST_F(CompanyCard, OthersCanChangeItAtTheHssToo) {
    const auto cards = make();
    ASSERT_EQ(cards->put(alice, "af-1", shop).status, 201);
    const json other{{"rcdProp", {{"rcdUrl", "https://other.example/"}}}};
    faster = true;
    EXPECT_EQ(cards->put(alice, "af-2", other).status, 201);
    EXPECT_EQ(on_call(*cards), "<https://other.example/>;purpose=jcard;rcd-np") << "the newest";
    EXPECT_EQ(cards->put(alice, "af-2", shop).status, 200);

    // Another server takes the card away. This one sees it after the refresh time, and a call never
    // waits for the HSS.
    const auto second = make();
    second->read("sip:alice@ims.test");
    EXPECT_EQ(on_call(*second), shown);
    ASSERT_EQ(cards->remove(alice, "af-1").status, 204);
    ASSERT_EQ(cards->remove(alice, "af-2").status, 204);
    const int before = asked;
    EXPECT_EQ(on_call(*second), shown);
    EXPECT_EQ(asked, before);
    now += 301s;
    on_call(*second);
    EXPECT_EQ(on_call(*second), "");

    silent = true;
    EXPECT_EQ(cards->put(alice, "af-1", shop).status, 500);
}

// ADR-1105: what a company asks for, from the NEF's request to the phones, with the DCSF's own
// decision and an MF that writes down what it is asked.
class ImsSessions : public ImsCalls {
protected:
    std::vector<json> told, asked;
    std::vector<std::pair<std::string, json>> mf; // "METHOD where", body
    std::vector<std::function<void()>> jobs;
    dcsf::Rights rights{.bootstrap = true, .all_applications = false, .applications = {"draw"}};
    std::optional<json> mf_endpoint;
    int contexts = 0;
    imsas::Sessions sessions{
        calls,
        {.ask =
             [this](const std::string&, const json& event) {
                 asked.push_back(event);
                 const auto type = event.at("notificationEvent").at("eventType");
                 if (type != "EXTERNAL_SESSION_UPDATE" && type != "EXTERNAL_SESSION_CREATE") {
                     return true;
                 }
                 if (!dcsf::allows(rights, event)) {
                     return false;
                 }
                 const auto wanted = dcsf::instructions(event, [](const std::string& user) {
                     return std::optional(dcsf::ApplicationList{
                         .endpoint = {{"ip", {{"ipv4Addr", "10.0.0.5"}}}, {"portNumber", 7866}},
                         .root = "https://10.0.0.5:7866/" + user});
                 });
                 const auto id = event.at("sessionId").get<std::string>();
                 const auto done = sessions.instruct(
                     id, {{"sessionId", id}, {"mediaInstructionSet", wanted.value()}});
                 if (done && *done) {
                     mf_endpoint = **done;
                 }
                 return done && *done;
             },
         .mf = [this](const std::string& method, const std::string& where, const json& body)
             -> std::optional<imsas::Sessions::Answer> {
             mf.emplace_back(method + " " + where, body);
             if (method == "POST") {
                 auto made = body;
                 const auto id = "c" + std::to_string(++contexts);
                 made["contextId"] = id;
                 int port = 28000;
                 for (auto& one : made["terminations"]) {
                     one["terminationId"] = std::to_string(port);
                     auto& media = one["medias"][0];
                     media["localMbEndpoint"] = {{"ip", {{"ipv4Addr", "10.0.0.9"}}},
                                                 {"transport", "UDP"},
                                                 {"portNumber", port}};
                     media["dcMedia"]["localDcEndpoint"] = {{"sctpPort", 5000},
                                                            {"fingerprints", {"SHA-256 AA"}},
                                                            {"tlsId", "t"},
                                                            {"securitySetup", "ACTPASS"}};
                     if (media["dcMedia"].contains("mdc1Info")) {
                         media["dcMedia"]["mdc1Info"]["localMdc1Endpoint"] = {
                             {"ip", {{"ipv4Addr", "10.0.0.9"}}}, {"portNumber", port + 1}};
                     }
                     if (media["dcMedia"].contains("mdc2Info")) {
                         media["dcMedia"]["mdc2Info"]["localMdc2Endpoint"] = {
                             {"ip", {{"ipv4Addr", "10.0.0.9"}}}, {"portNumber", port + 1}};
                     }
                     port += 2;
                 }
                 return imsas::Sessions::Answer{
                     .status = 201, .body = made, .location = "https://mf/contexts/" + id};
             }
             return imsas::Sessions::Answer{.status = method == "PATCH" ? 200 : 204};
         },
         .tell =
             [this](const std::string& uri, const json& event) {
                 EXPECT_EQ(uri, "https://nef.test/n");
                 told.push_back(event);
             },
         .scscf =
             [](const std::string& user) {
                 return user == kAlice || user == kBob
                            ? std::optional(resip::Uri("sip:scscf.test:6060"))
                            : std::nullopt;
             },
         .later =
             [this](std::function<void()> job) {
                 jobs.push_back(std::move(job));
                 return true;
             },
         .now = [this] { return now; }},
        2};

    void work() {
        while (!jobs.empty()) {
            auto some = std::exchange(jobs, {});
            for (auto& job : some) {
                job();
            }
        }
    }
    std::string a_call() { // alice called bob; this IMS AS serves alice
        calls.request(parse(*invite(kVoice)));
        auto first = on();
        route = first->header(resip::h_RecordRoutes).front();
        answer(*first, 200, kVoice);
        calls.request(parse(*in_dialog(resip::ACK, 1, route)));
        sent.clear();
        return route.uri().user().c_str();
    }
    static json application(const std::string& type, const json& targets = json()) {
        json para{{"dcType", "ADC"},
                  {"adcType", type},
                  {"appBindingInfo",
                   {{"applicationId", "draw"},
                    {"appDcInfoList", {{{"streamId", 1000}, {"adcEndpointType", "SERVER"}}}}}}};
        if (type != "P2P") {
            para["mdc2EndpointInfo"] = {{"mdc2Protocol", "UDP/DTLS/SCTP"},
                                        {"mdc2EndpointDcAs",
                                         {{"ip", {{"ipv4Addr", "198.51.100.1"}}},
                                          {"portNumber", 9000},
                                          {"fingerprints", {"SHA-256 BB"}}}}};
        }
        if (!targets.is_null()) {
            para["targetIds"] = targets;
        }
        return {{"mediaType", "DC"},
                {"mediaCorrectionId", "m1"},
                {"dcMediaParas", json::array({para})}};
    }
    json with(const std::string& id, const json& media) const {
        auto out = sessions.get(id).value();
        out["mediaInfoSet"] = media;
        out["notifUri"] = "https://nef.test/n";
        out["notifCorrelationId"] = "c-1";
        return out;
    }
    // The phone says yes with a channel at `port`.
    void takes(const resip::SipMessage& offer, int port) {
        auto sdp = sdp_of(offer).value();
        const auto at = sdp.rfind("m=application ") + 14;
        sdp.replace(at, sdp.find(' ', at) - at, std::to_string(port));
        sdp.replace(sdp.find("10.0.0.9"), 8, "192.0.2.77");
        sdp.replace(sdp.find("actpass"), 7, "active");
        answer(offer, 200, sdp);
        work();
    }
    Message invite_on() { // an ACK of the one before can be first
        auto m = on();
        return m->exists(resip::h_From) && m->method() == resip::ACK ? on() : std::move(m);
    }
    resip::NameAddr route;
};

// AG.2.1.1: an application of a company and one phone.
TEST_F(ImsSessions, AnApplicationJoinsARunningCall) {
    const auto id = a_call();
    const auto after =
        sessions.put(id, with(id, json::array({application("P2A", {{{"calledIdentity", kBob}}})})));
    ASSERT_TRUE(after.has_value()) << after.error().detail;
    ASSERT_TRUE(after->has_value());
    EXPECT_TRUE(sent.empty()) << "the answer comes first";
    EXPECT_EQ(sessions.put(id, with(id, json::array())).error().status, 403) << "one at a time";
    work();
    EXPECT_EQ(asked.at(0).at("sessionInfo").at("sessionCase"), "ORIGINATING_IMS_SESSION");
    ASSERT_EQ(mf.size(), 1U);
    EXPECT_EQ(mf[0].first, "POST /contexts");
    const auto& dc = mf[0].second.at("terminations").at(0).at("medias").at(0).at("dcMedia");
    EXPECT_EQ(dc.at("mediaProxyConfig"), "DC_APPLICATION_PROXY");
    EXPECT_EQ(dc.at("mdc2Info").at("remoteMdc2Endpoint").at("portNumber"), 9000);
    EXPECT_NO_THROW(mf[0].second.get<sbi_gen::MediaContext>());
    const auto& back = mf_endpoint->at("mediaInstructionSet").at("m1").at("dcMediaSpecification");
    EXPECT_EQ(back.at("mdc2EndpointInfo").at("mdc2EndpointMf").at("portNumber"), 28001);

    const auto offer = on();
    EXPECT_EQ(offer->header(resip::h_To).param(resip::p_tag), "callee") << "bob, not alice";
    EXPECT_TRUE(sdp_of(*offer)->contains("a=3gpp-req-app:\"draw\";1000-Server"));
    EXPECT_TRUE(told.empty());
    takes(*offer, 7100);
    ASSERT_EQ(mf.size(), 2U);
    EXPECT_EQ(mf[1].first, "PATCH https://mf/contexts/c1");
    EXPECT_EQ(mf[1].second.at(0).at("value").at("ip").at("ipv4Addr"), "192.0.2.77");
    EXPECT_EQ(mf[1].second.at(0).at("value").at("portNumber"), 7100);
    EXPECT_EQ(mf[1].second.at(1).at("value").at("securitySetup"), "ACTIVE");
    ASSERT_EQ(told.size(), 1U);
    EXPECT_NO_THROW(told[0].get<sbi_gen::ImsSessionEventNotification>());
    EXPECT_EQ(told[0].at("eventType"), "MEDIA_CHANGE_SUCCESS");
    EXPECT_EQ(told[0].at("notifCorrelationId"), "c-1");
    const auto& para = told[0].at("mediaInfoSet").at(0).at("dcMediaParas").at(0);
    EXPECT_EQ(para.at("targetId"), kBob);
    EXPECT_EQ(para.at("mdc2EndpointInfo").at("mdc2EndpointMf").at("portNumber"), 28001);

    // It goes again.
    sent.clear();
    const auto less = sessions.put(id, with(id, json::array()));
    ASSERT_TRUE(less.has_value());
    EXPECT_FALSE(less->has_value()) << "204";
    work();
    const auto end = on();
    EXPECT_TRUE(sdp_of(*end)->contains("m=application 0 "));
    answer(*end, 500); // it goes all the same
    work();
    EXPECT_EQ(mf.back().first, "DELETE https://mf/contexts/c1");
    EXPECT_EQ(told.back().at("eventType"), "MEDIA_CHANGE_SUCCESS");
    EXPECT_FALSE(told.back().contains("mediaInfoSet"));
    calls.request(parse(*in_dialog(resip::BYE, 2, route)));
    work();
    EXPECT_EQ(told.back().at("eventType"), "SESSION_TERMINATION");
    EXPECT_EQ(sessions.size(), 0U);
    EXPECT_EQ(sessions.get(id).error().cause, "SESSION_NOT_FOUND");
}

// AG.2.1.3: both phones and the application. When one does not want it, nobody has it.
TEST_F(ImsSessions, BothPhonesOrNone) {
    const auto id = a_call();
    ASSERT_TRUE(sessions.put(id, with(id, json::array({application("P2A2P")}))).has_value());
    work();
    EXPECT_EQ(mf[0].second.at("terminations").size(), 2U);
    const auto first = on();
    EXPECT_EQ(first->header(resip::h_To).param(resip::p_tag), "caller") << "the served one";
    takes(*first, 7100);
    const auto second = invite_on();
    EXPECT_EQ(second->header(resip::h_To).param(resip::p_tag), "callee");
    answer(*second, 491); // bob's phone is changing something itself
    work();
    EXPECT_TRUE(sent.empty() || sent.back()->method() == resip::ACK);
    sent.clear();
    now += 2s;
    sessions.tick();
    work();
    answer(*on(), 488);
    work();
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].at("eventType"), "MEDIA_CHANGE_FAILURE");
    EXPECT_TRUE(told[0].at("failureReason").get<std::string>().contains("488"));
    EXPECT_EQ(mf.back().first, "DELETE https://mf/contexts/c1");
    const auto back = invite_on();
    EXPECT_EQ(back->header(resip::h_To).param(resip::p_tag), "caller");
    EXPECT_TRUE(sdp_of(*back)->contains("m=application 0 ")) << "alice loses it again";
}

TEST_F(ImsSessions, TheRightsOfTheUserDecide) {
    const auto id = a_call();
    rights.applications.clear();
    ASSERT_TRUE(sessions.put(id, with(id, json::array({application("P2P")}))).has_value());
    work();
    EXPECT_TRUE(sent.empty());
    EXPECT_TRUE(mf.empty());
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].at("eventType"), "MEDIA_CHANGE_FAILURE");

    auto wrong = application("P2A");
    wrong["dcMediaParas"][0].erase("mdc2EndpointInfo");
    const auto cause = [&](const json& media) {
        const auto no = sessions.put(id, with(id, media));
        return no.has_value() ? "taken" : std::to_string(no.error().status) + no.error().cause;
    };
    EXPECT_EQ(cause(json::array({wrong})), "400MANDATORY_IE_INCORRECT");
    EXPECT_EQ(cause(json::array({application("P2A", {{{"calledIdentity", "sip:x@y.z"}}})})),
              "400MANDATORY_IE_INCORRECT");
    EXPECT_EQ(cause(json::array({application("P2P"), application("P2P")})),
              "409MEDIA_CORRELATION_ID_CONFLICT");
    EXPECT_EQ(sessions.put("none", json::object()).error().status, 404);
    EXPECT_EQ(sessions.remove(id)->status, 403) << "a call of two people";
}

TEST_F(ImsSessions, APhoneThatRefusesTheChannelKeepsItsCall) {
    const auto id = a_call();
    ASSERT_TRUE(sessions.put(id, with(id, json::array({application("P2A")}))).has_value());
    work();
    answer(*on(), 200, kVoice + "m=application 0 UDP/DTLS/SCTP webrtc-datachannel\r\n");
    work();
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].at("eventType"), "MEDIA_CHANGE_FAILURE");
    EXPECT_FALSE(told[0].contains("mediaInfoSet"));
    EXPECT_EQ(mf.back().first, "DELETE https://mf/contexts/c1");
    EXPECT_EQ(calls.size(), 1U);
}

// AG.2.1.4: the phone gets the channel by which it finds its applications.
TEST_F(ImsSessions, ABootstrapChannelLeadsToTheApplicationsOfItsUser) {
    const auto id = a_call();
    json bdc{{"mediaType", "DC"},
             {"mediaCorrectionId", "b1"},
             {"dcMediaParas", json::array({{{"dcType", "BDC"}}})}};
    ASSERT_TRUE(sessions.put(id, with(id, json::array({bdc}))).has_value());
    work();
    const auto& dc = mf.at(0).second.at("terminations").at(0).at("medias").at(0).at("dcMedia");
    EXPECT_EQ(dc.at("mediaProxyConfig"), "HTTP_PROXY");
    EXPECT_EQ(dc.at("mdc1Info").at("remoteMdc1Endpoint").at("portNumber"), 7866);
    EXPECT_EQ(dc.at("replaceHttpUrl").at("0").at("replaceHttpUrl"),
              std::string("https://10.0.0.5:7866/") + kAlice);
}

// AG.2.2.2 and AG.2.3.
TEST_F(ImsSessions, ACompanyStartsASessionAndEndsIt) {
    json wanted{{"sessionInfo", {{"callingId", kBob}, {"calledId", kAlice}}},
                {"mediaInfoSet", json::array({application("P2A")})},
                {"notifUri", "https://nef.test/n"},
                {"notifCorrelationId", "c-2"}};
    auto nobody = wanted;
    nobody["sessionInfo"]["calledId"] = "sip:carol@ims.test";
    EXPECT_EQ(sessions.create(nobody).error().status, 404);
    const auto made = sessions.create(wanted);
    ASSERT_TRUE(made.has_value()) << made.error().detail;
    EXPECT_NO_THROW(made->info.get<sbi_gen::ImsSessionInfo>());
    EXPECT_NE(made->info.at("mediaInfoSet").at(0).at("mediaCorrectionId"), "m1")
        << "5.4.2.2.2: the IMS AS names it";
    work();
    EXPECT_EQ(asked.at(0).at("sessionInfo").at("sessionCase"), "EXTERNAL_INITIATED_IMS_SESSION");
    const auto call = on();
    EXPECT_EQ(call->header(resip::h_RequestLine).uri().user(), "alice");
    EXPECT_FALSE(call->header(resip::h_To).exists(resip::p_tag));
    takes(*call, 7200);
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].at("eventType"), "SESSION_ESTABLISHMENT_SUCCESS");
    sent.clear();
    EXPECT_FALSE(sessions.remove(made->id).has_value());
    work();
    EXPECT_EQ(on()->method(), resip::BYE);
    EXPECT_EQ(told.back().at("eventType"), "SESSION_TERMINATION");
    EXPECT_EQ(mf.back().first, "DELETE https://mf/contexts/c1");
    EXPECT_EQ(sessions.remove(made->id)->status, 404);
}

// MDC1: the list and one application, only with the path of a session.
TEST(DcsfApplications, EachUserSeesItsOwn) {
    std::vector<std::string> fetched;
    dcsf::Applications all(
        {.address = "127.0.0.1", .port = 0, .most_sessions = 2, .longest = 1h},
        {.rights =
             [](const std::string& user) {
                 return std::optional(dcsf::Rights{.bootstrap = true,
                                                   .all_applications = false,
                                                   .applications = {user == kAlice ? "a<b" : "c"}});
             },
         .fetch =
             [&](const std::string& id) {
                 fetched.push_back(id);
                 return dcsf::Applications::Page{.type = "text/javascript", .body = "x"};
             }});
    EXPECT_NE(all.port(), 0);
    const auto root = all.open("s1", kAlice);
    const auto list = all.answer("GET", root + "/");
    EXPECT_EQ(list.status, 200);
    EXPECT_TRUE(list.body.contains("<a href=\"applications/a%3Cb\">a&lt;b</a>")) << list.body;
    EXPECT_EQ(all.answer("GET", root + "/applications/a%3Cb").body, "x");
    EXPECT_EQ(all.answer("GET", root + "/applications/c").status, 404) << "not hers";
    EXPECT_EQ(fetched, std::vector<std::string>{"a<b"});
    EXPECT_EQ(all.answer("POST", root + "/").status, 405);
    EXPECT_EQ(all.answer("GET", "/").status, 404);
    EXPECT_EQ(all.answer("GET", "").status, 404);
    EXPECT_EQ(all.answer("GET", "/guess/").status, 404);
    EXPECT_FALSE(all.open("s2", kBob).empty());
    EXPECT_TRUE(all.open("s3", kBob).empty()) << "full";
    all.close("s1");
    EXPECT_EQ(all.answer("GET", root + "/").status, 404);
}

TEST(ImsDcsf, TheOneOfTheUsersDomainIsTaken) {
    using imsas::DcsfClient;
    const auto all = DcsfClient::read(
        {{"nfInstances",
          json::array({found("https://other", {"other.test"}),
                       json{{"nfInstanceId", "one without a notification address"}},
                       found("https://any", nullptr),
                       found("https://ims", {"ims.test"})})}});
    ASSERT_EQ(all.size(), 3U);
    EXPECT_EQ(DcsfClient::pick(all, kAlice), "https://ims");
    EXPECT_EQ(DcsfClient::pick(all, "sip:x@third.test"), "https://any");
    EXPECT_EQ(DcsfClient::pick(all, kBob), "https://other") << "a number has no domain";
    EXPECT_EQ(DcsfClient::pick({all[0]}, kAlice), std::nullopt);
    EXPECT_TRUE(DcsfClient::read(nullptr).empty());
}

std::optional<dcsf::Rights> rights_of(const std::string& text) {
    return dcsf::parse_rights(aka_crypto::eap::base64_encode({text.begin(), text.end()}));
}

json media(const std::string& id, const std::map<int, std::string>& streams) {
    json spec{{"streams", json::object()}, {"receivedDcEndpoint", json::object()}};
    for (const auto& [stream, application] : streams) {
        spec["streams"][std::to_string(stream)] = json::object();
        if (!application.empty()) {
            spec["multiAppBindingInfo"].push_back(
                {{"applicationId", application},
                 {"appDcInfoList", json::array({{{"streamId", stream}}})}});
        }
    }
    return {{"mediaId", id}, {"mediaType", "DC"}, {"dcMediaSpec", spec}};
}

TEST(DcsfRights, EveryStreamOfAMediaDescriptionMustBeAllowed) {
    const json offer{{"1", media("1", {{0, ""}, {100, ""}})},
                     {"2", media("2", {{1000, "game-1"}})},
                     {"3", media("3", {{1000, "game-1"}, {1001, "game-2"}})},
                     {"4", media("4", {{1000, ""}})},
                     {"5", media("5", {})},
                     {"6", {{"mediaId", "6"}, {"mediaType", "AUDIO"}}}};
    using Ids = std::set<std::string>;
    const auto refused = [&](const std::string& data) {
        return dcsf::refused_media(rights_of(data).value(), offer);
    };
    EXPECT_EQ(refused("{}"), (Ids{"1", "2", "3", "4", "5"}));
    EXPECT_EQ(refused(R"({"bootstrap":true,"applications":["game-1"]})"), (Ids{"3", "4", "5"}));
    EXPECT_EQ(refused(R"({"applications":["game-1","game-2"]})"), (Ids{"1", "4", "5"}));
    EXPECT_EQ(refused(R"({"allApplications":true})"), (Ids{"1", "5"}));
}

TEST(DcsfRights, DataItCannotReadAreNoRights) {
    EXPECT_FALSE(rights_of("[]"));
    EXPECT_FALSE(rights_of("yes"));
    EXPECT_FALSE(rights_of(R"({"bootstrap":"yes"})"));
    EXPECT_FALSE(dcsf::parse_rights("***"));
}

TEST(DcsfRights, TheServedUserFollowsTheSessionCase) {
    json event{{"sessionInfo",
                {{"callingIdentity", kAlice},
                 {"calledIdentity", kBob},
                 {"sessionCase", "ORIGINATING_IMS_SESSION"}}}};
    EXPECT_EQ(dcsf::served_user(event), kAlice);
    event["sessionInfo"]["sessionCase"] = "TERMINATING_IMS_SESSION";
    EXPECT_EQ(dcsf::served_user(event), kBob);
    EXPECT_EQ(dcsf::served_user(json::object()), "");
}

TEST(DcsfRights, TheImsAsNamesItselfInItsUserAgent) {
    const std::string id = "5ba9a927-1d31-4c8e-8a10-0000000000aa";
    EXPECT_EQ(dcsf::ims_as_instance("IMS_AS-" + id), id);
    EXPECT_EQ(dcsf::ims_as_instance("IMS_AS-" + id + " x/1"), id);
    EXPECT_EQ(dcsf::ims_as_instance("AMF-" + id), "");
    EXPECT_EQ(dcsf::ims_as_instance("IMS_AS-" + id + "&x=1"), "");
}

} // namespace
