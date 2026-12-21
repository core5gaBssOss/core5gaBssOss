// ADR-0838: the P-CSCF asks the PCF for the QoS of a call's media (TS 24.229
// V19.7.0 5.2.7, 5.2.8.1; TS 29.514 V19 MediaComponent), with a scripted phone, core and policy.

#include <resip/stack/GenericContents.hxx>

#include "call_proxy.hpp"
#include "media.hpp"
#include "pcscf_fixture.hpp"

namespace {

using namespace pcscf_test;
using nlohmann::json;

std::string sdp(const std::string& address, int port, const std::string& extra = "") {
    return "v=0\r\no=- 1 1 IN IP4 " + address + "\r\ns=-\r\nc=IN IP4 " + address +
           "\r\nt=0 0\r\nm=audio " + std::to_string(port) +
           " RTP/AVP 96\r\nb=AS:41\r\na=rtpmap:96 AMR-WB/16000\r\n" + extra;
}

void attach(resip::SipMessage& m, const std::string& body) {
    m.setContents(std::make_unique<resip::GenericContents>(resip::Data(body),
                                                           resip::Mime("application", "sdp")));
}

TEST(PcscfMedia, AnAudioStreamBecomesOneComponentWithRtpAndRtcp) {
    const auto components =
        media_components(sdp(kUeIp, 50000), sdp("198.51.100.7", 40000, "b=AS:64\r\n"), kUeIp);
    const json expected{{"1",
                         {{"medCompN", 1},
                          {"medType", "AUDIO"},
                          {"fStatus", "ENABLED"},
                          {"marBwDl", "41 Kbps"},
                          {"marBwUl", "41 Kbps"},
                          {"medSubComps",
                           {{"1",
                             {{"fNum", 1},
                              {"fStatus", "ENABLED"},
                              {"fDescs",
                               {"permit out 17 from 198.51.100.7 to 192.0.2.10 50000",
                                "permit in 17 from 192.0.2.10 to 198.51.100.7 40000"}}}},
                            {"2",
                             {{"fNum", 2},
                              {"fStatus", "ENABLED"},
                              {"flowUsage", "RTCP"},
                              {"fDescs",
                               {"permit out 17 from 198.51.100.7 to 192.0.2.10 50001",
                                "permit in 17 from 192.0.2.10 to 198.51.100.7 40001"}}}}}}}}};
    EXPECT_EQ(components, expected) << components.dump(1);
}

TEST(PcscfMedia, DirectionHoldRtcpMuxAndRefusedStreams) {
    // The first "b=AS" line of a medium counts; the remote's own one only says what it receives.
    auto c =
        media_components(sdp(kUeIp, 50000, "a=sendonly\r\n"), sdp("198.51.100.7", 40000), kUeIp);
    EXPECT_EQ(c.at("1").at("fStatus"), "ENABLED-UPLINK");
    c = media_components(sdp(kUeIp, 50000), sdp("0.0.0.0", 40000, "a=sendonly\r\n"), kUeIp);
    EXPECT_EQ(c.at("1").at("fStatus"), "ENABLED-DOWNLINK");
    EXPECT_FALSE(c.at("1").contains("medSubComps")) << "no address to filter on";
    EXPECT_TRUE(only_active(c).empty());
    c = media_components(
        sdp(kUeIp, 50000, "a=rtcp-mux\r\n"), sdp("198.51.100.7", 40000, "a=rtcp-mux\r\n"), kUeIp);
    EXPECT_EQ(c.at("1").at("medSubComps").at("2").at("fStatus"), "REMOVED");
    EXPECT_FALSE(only_active(c).at("1").at("medSubComps").contains("2"));
    c = media_components(sdp(kUeIp, 50000, "a=rtcp:50011\r\n"), sdp("198.51.100.7", 40000), kUeIp);
    EXPECT_EQ(c.at("1").at("medSubComps").at("2").at("fDescs")[0],
              "permit out 17 from 198.51.100.7 to 192.0.2.10 50011");
    c = media_components(sdp(kUeIp, 50000), sdp("198.51.100.7", 0), kUeIp);
    EXPECT_EQ(c.at("1"), (json{{"medCompN", 1}, {"medType", "AUDIO"}, {"fStatus", "REMOVED"}}));
    EXPECT_TRUE(media_components("not sdp", sdp("198.51.100.7", 0), kUeIp).empty());
    EXPECT_TRUE(media_components(sdp(kUeIp, 50000), sdp("2001:db8::7", 40000), kUeIp)
                    .at("1")
                    .contains("fStatus"));
    EXPECT_FALSE(media_components(sdp(kUeIp, 50000), sdp("2001:db8::7", 40000), kUeIp)
                     .at("1")
                     .contains("medSubComps"))
        << "IPv4 only";
}

resip::SipMessage bare(resip::MethodTypes method) {
    resip::SipMessage m;
    m.header(resip::h_RequestLine) = resip::RequestLine(method);
    m.header(resip::h_RequestLine).uri() = resip::Uri("sip:bob@home.test");
    m.header(resip::h_From) = resip::NameAddr("<sip:x@home.test>;tag=caller");
    m.header(resip::h_To) = resip::NameAddr("<sip:bob@home.test>");
    m.header(resip::h_CallId).value() = "call";
    m.header(resip::h_CSeq).method() = method;
    m.header(resip::h_CSeq).sequence() = 1;
    m.header(resip::h_Vias).push_back(resip::Via());
    return m;
}

TEST(PcscfMedia, OffersAndAnswersComeInRequestsAndResponses) {
    MediaExchange exchange;
    using P = MediaExchange::Party;
    auto invite = bare(resip::INVITE);
    attach(invite, "offer");
    std::unique_ptr<resip::SipMessage> ringing(resip::Helper::makeResponse(invite, 183));
    attach(*ringing, "answer");
    const auto offer = exchange.request(invite, P::kCaller);
    EXPECT_EQ(offer, "offer");
    EXPECT_FALSE(exchange.take());
    exchange.response(*ringing, P::kCallee, offer);
    const auto agreed = exchange.take();
    ASSERT_TRUE(agreed);
    EXPECT_EQ(agreed->caller, "offer");
    EXPECT_EQ(agreed->callee, "answer");
    EXPECT_FALSE(exchange.take());

    // No offer in the INVITE: it comes in the 200, the answer in the ACK.
    auto late = bare(resip::INVITE);
    std::unique_ptr<resip::SipMessage> ok(resip::Helper::makeResponse(late, 200));
    attach(*ok, "callee offer");
    exchange.response(*ok, P::kCallee, exchange.request(late, P::kCaller));
    EXPECT_FALSE(exchange.take());
    auto ack = bare(resip::ACK);
    attach(ack, "caller answer");
    EXPECT_FALSE(exchange.request(ack, P::kCaller));
    const auto late_agreed = exchange.take();
    ASSERT_TRUE(late_agreed);
    EXPECT_EQ(late_agreed->caller, "caller answer");
    EXPECT_EQ(late_agreed->callee, "callee offer");

    // A refused re-INVITE changes nothing.
    std::unique_ptr<resip::SipMessage> refused(resip::Helper::makeResponse(invite, 488));
    attach(*refused, "ignored");
    exchange.response(*refused, P::kCallee, exchange.request(invite, P::kCaller));
    EXPECT_FALSE(exchange.take());
}

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

struct FakePolicy : MediaPolicy {
    void update(const std::string& call, Media media) override {
        updates.emplace_back(call, std::move(media));
    }
    void end(const std::string& call) override { ended.push_back(call); }
    std::vector<std::pair<std::string, Media>> updates;
    std::vector<std::string> ended;
};

class PcscfCallQos : public PcscfRegister {
protected:
    PcscfCallQos() {
        register_phone();
        calls_.use(policy_);
    }
    FakePolicy policy_;
    CallProxy calls_{{.protected_address = "192.0.2.1",
                      .protected_port = 5062,
                      .core_uri = "sip:pcscf.test:6062",
                      .network = "visited.test"},
                     proxy_,
                     *this,
                     {},
                     [this] { return now_; }};

    Message invite() const {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(resip::INVITE);
        m->header(resip::h_RequestLine).uri() = resip::Uri("sip:bob@home.test");
        m->header(resip::h_From) = resip::NameAddr("<sip:x@home.test>;tag=caller");
        m->header(resip::h_To) = resip::NameAddr("<sip:bob@home.test>");
        m->header(resip::h_CallId).value() = "call";
        m->header(resip::h_CSeq).method() = resip::INVITE;
        m->header(resip::h_CSeq).sequence() = 10;
        m->header(resip::h_MaxForwards).value() = 70;
        resip::Via via;
        via.transport() = "UDP";
        via.sentHost() = kUeIp;
        via.sentPort() = 7100;
        m->header(resip::h_Vias).push_back(via);
        m->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:ue@192.0.2.10:7100>"));
        attach(*m, sdp(kUeIp, 50000));
        return m;
    }
    void phone_sends(const resip::SipMessage& m) {
        auto wire = parse(encoded(m));
        wire->setSource(resip::Tuple(kUeIp, 7000, resip::V4, resip::UDP));
        wire->setReceivedTransportTuple(resip::Tuple("192.0.2.1", 5062, resip::V4, resip::UDP));
        calls_.from_ue(std::move(wire));
    }
    void core_answers(const resip::SipMessage& request, int status, const std::string& body = "") {
        Message m(resip::Helper::makeResponse(request, status));
        m->header(resip::h_To).param(resip::p_tag) = "callee";
        m->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:bob@198.51.100.7>"));
        m->header(resip::h_RecordRoutes).push_front(resip::NameAddr("<sip:s1@scscf.test;lr>"));
        if (!body.empty()) {
            attach(*m, body);
        }
        calls_.response_from_core(*parse(encoded(*m)));
    }
    std::pair<Message, std::string> at_phone() {
        if (to_phone_.empty()) {
            ADD_FAILURE() << "nothing sent to the phone";
            return {};
        }
        auto out = std::move(to_phone_.front());
        to_phone_.pop_front();
        return out;
    }
    // An answered call; returns the INVITE as it went to the core.
    Message answered() {
        phone_sends(*invite());
        auto out = forwarded().first;
        core_answers(*out, 183, sdp("198.51.100.7", 40000));
        core_answers(*out, 200, sdp("198.51.100.7", 40000));
        EXPECT_EQ(ue_code(), 183);
        EXPECT_EQ(ue_code(), 200);
        return out;
    }
};

TEST_F(PcscfCallQos, AskedForOnceTheAnswerIsInAndEndedWithTheCall) {
    const auto out = answered();
    ASSERT_EQ(policy_.updates.size(), 1U) << "the 200 repeats the answer of the 183";
    const auto [call, media] = policy_.updates[0]; // a copy: updates grows
    EXPECT_EQ(media.ue_ipv4, kUeIp);
    EXPECT_EQ(media.charging_id, ims_sip::icid_value(out->header(resip::h_PChargingVector)));
    EXPECT_EQ(media.components,
              media_components(sdp(kUeIp, 50000), sdp("198.51.100.7", 40000), kUeIp));

    // The far end puts the call on hold.
    auto hold = std::make_unique<resip::SipMessage>(*out);
    hold->header(resip::h_RequestLine).uri() = resip::Uri("sip:ue@192.0.2.10:7100");
    std::swap(hold->header(resip::h_From), hold->header(resip::h_To));
    hold->header(resip::h_From).param(resip::p_tag) = "callee";
    hold->header(resip::h_To).param(resip::p_tag) = "caller";
    hold->header(resip::h_CSeq).sequence() = 1;
    hold->remove(resip::h_RecordRoutes);
    hold->header(resip::h_Routes).clear();
    hold->header(resip::h_Routes)
        .push_back(resip::NameAddr(
            resip::Data("<sip:" + text(out->header(resip::h_RecordRoutes).front().uri().user()) +
                        "@pcscf.test:6062;lr>")));
    hold->header(resip::h_Vias).clear();
    hold->header(resip::h_Vias).push_back(resip::Via());
    hold->header(resip::h_Vias).front().sentHost() = "scscf.test";
    hold->header(resip::h_Vias).front().transport() = "UDP";
    attach(*hold, sdp("198.51.100.7", 40000, "a=sendonly\r\n"));
    calls_.from_core(parse(encoded(*hold)), true);
    auto [to_phone, target] = at_phone();
    ASSERT_TRUE(to_phone);
    Message held(resip::Helper::makeResponse(*to_phone, 200));
    attach(*held, sdp(kUeIp, 50000, "a=recvonly\r\n"));
    phone_sends(*held);
    ASSERT_EQ(policy_.updates.size(), 2U);
    EXPECT_EQ(policy_.updates[1].second.components.at("1").at("fStatus"), "ENABLED-DOWNLINK");

    auto bye = std::make_unique<resip::SipMessage>(*invite());
    bye->header(resip::h_RequestLine) = resip::RequestLine(resip::BYE);
    bye->header(resip::h_RequestLine).uri() = resip::Uri("sip:bob@198.51.100.7");
    bye->header(resip::h_CSeq).method() = resip::BYE;
    bye->header(resip::h_CSeq).sequence() = 11;
    bye->header(resip::h_To).param(resip::p_tag) = "callee";
    bye->header(resip::h_Routes)
        .push_back(resip::NameAddr(
            resip::Data("<sip:" + text(out->header(resip::h_RecordRoutes).front().uri().user()) +
                        "@192.0.2.1:5062;lr>")));
    bye->releaseContents();
    phone_sends(*bye);
    calls_.response_from_core(
        *parse(encoded(*Message(resip::Helper::makeResponse(*forwarded().first, 200)))));
    ASSERT_EQ(policy_.ended.size(), 1U);
    EXPECT_EQ(policy_.ended[0], call);
}

TEST_F(PcscfCallQos, ACallThatLosesItsQosIsReleasedOnBothSides) {
    answered();
    const auto call = policy_.updates.at(0).first;
    EXPECT_FALSE(calls_.release("unknown", "test", true));
    ASSERT_TRUE(calls_.release(call, "INSUFFICIENT_QOS_FLOW_RESOURCES", true));
    const auto [to_core, next] = forwarded();
    ASSERT_TRUE(to_core);
    EXPECT_EQ(to_core->method(), resip::BYE);
    EXPECT_EQ(to_core->header(resip::h_Routes).front().uri().user(), "s1");
    EXPECT_EQ(to_core->header(resip::h_Reasons).front().param(resip::p_cause), 503U);
    const auto [to_phone, target] = at_phone();
    ASSERT_TRUE(to_phone);
    EXPECT_EQ(to_phone->method(), resip::BYE);
    EXPECT_EQ(target, "sip:192.0.2.10:7100;transport=udp");
    EXPECT_EQ(calls_.dialogs(), 0U);
    EXPECT_EQ(policy_.ended, std::vector<std::string>{call});
}

TEST_F(PcscfCallQos, APhoneWithoutItsPduSessionHearsNothingAndARingingCallIsCancelled) {
    answered();
    ASSERT_TRUE(calls_.release(policy_.updates.at(0).first, "PDU_SESSION_TERMINATION", false));
    EXPECT_EQ(forwarded().first->method(), resip::BYE);
    EXPECT_TRUE(to_phone_.empty());

    phone_sends(*invite());
    auto out = forwarded().first;
    core_answers(*out, 183, sdp("198.51.100.7", 40002));
    ASSERT_EQ(ue_code(), 183);
    ASSERT_EQ(policy_.updates.size(), 2U);
    ASSERT_TRUE(calls_.release(policy_.updates[1].first, "REQUESTED_SERVICE_NOT_AUTHORIZED", true));
    EXPECT_EQ(cancelled_, 1) << "5.2.8.1.1: CANCEL onwards";
    EXPECT_EQ(ue_code(), 500);
    EXPECT_EQ(calls_.dialogs(), 0U);
    EXPECT_EQ(policy_.ended.size(), 2U);
}

} // namespace
