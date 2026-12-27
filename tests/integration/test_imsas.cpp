// ADR-0920: the IMS AS without sockets: the data channels of a session description (TS 26.114
// 6.2.10.1), the subscriptions of Nimsas_ImsEE (TS 29.175 5.5) and a call through it.

#include <deque>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/GenericContents.hxx>
#include <resip/stack/Helper.hxx>

#include "calls.hpp"
#include "channels.hpp"
#include "events.hpp"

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

void set_sdp(resip::SipMessage& m, const std::string& sdp) {
    m.setContents(std::make_unique<resip::GenericContents>(resip::Data(sdp),
                                                           resip::Mime("application", "sdp")));
}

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

} // namespace
