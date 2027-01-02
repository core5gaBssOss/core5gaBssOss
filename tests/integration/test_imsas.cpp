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

#include "aka_crypto/eap_aka_prime.hpp"
#include "caller_cards.hpp"
#include "calls.hpp"
#include "channels.hpp"
#include "control.hpp"
#include "dcsf_client.hpp"
#include "events.hpp"
#include "rights.hpp"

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
