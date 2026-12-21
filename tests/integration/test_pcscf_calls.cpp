// ADR-0835: calls through the P-CSCF (TS 24.229 V19.7.0 5.2.6 to 5.2.9) and its subscription to the
// registration state (5.2.3, 5.2.5.2), with a scripted phone and core.

#include <resip/stack/GenericContents.hxx>

#include "call_proxy.hpp"
#include "ims_sip/charging_vector.hpp"
#include "pcscf_fixture.hpp"
#include "reg_watch.hpp"

namespace {

using namespace pcscf_test;

const std::string kTel = "tel:+999700000000101";

class PcscfCalls : public PcscfRegister {
protected:
    PcscfCalls() {
        register_phone();
        token_ = proxy_.registration(kImpi, kUeIp)->flow_token;
    }

    CallProxy calls_{{.protected_address = "192.0.2.1",
                      .protected_port = 5062,
                      .core_uri = "sip:pcscf.test:6062",
                      .network = "visited.test",
                      .max_dialogs = 3},
                     proxy_,
                     *this,
                     {},
                     [this] { return now_; }};
    std::string token_;

    static Message
    request(resip::MethodTypes method, const std::string& to, bool in_dialog = false) {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(method);
        m->header(resip::h_RequestLine).uri() = resip::Uri(resip::Data(to));
        m->header(resip::h_From) = resip::NameAddr("<sip:anybody@evil.test>;tag=caller");
        m->header(resip::h_To) = resip::NameAddr(resip::Data("<" + to + ">"));
        if (in_dialog) {
            m->header(resip::h_To).param(resip::p_tag) = "callee";
        }
        m->header(resip::h_CallId).value() = "call";
        m->header(resip::h_CSeq).method() = method;
        m->header(resip::h_CSeq).sequence() = 10;
        m->header(resip::h_MaxForwards).value() = 70;
        resip::Via via;
        via.transport() = "UDP";
        via.sentHost() = kUeIp;
        via.sentPort() = 7100;
        m->header(resip::h_Vias).push_back(via);
        m->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:ue@192.0.2.10:7100>"));
        return m;
    }
    void
    phone_sends(const resip::SipMessage& m, std::uint16_t from = 7000, std::uint16_t at = 5062) {
        auto wire = parse(encoded(m));
        wire->setSource(resip::Tuple(kUeIp, from, resip::V4, resip::UDP));
        wire->setReceivedTransportTuple(resip::Tuple("192.0.2.1", at, resip::V4, resip::UDP));
        calls_.from_ue(std::move(wire));
    }
    void core_sends(const resip::SipMessage& m, bool trusted = true) {
        calls_.from_core(parse(encoded(m)), trusted);
    }
    Message answer_to(const resip::SipMessage& request, int status, const char* tag) {
        auto m = response(request, status);
        m->header(resip::h_To).param(resip::p_tag) = tag;
        return m;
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
    int core_code() {
        if (core_answers_.empty()) {
            return 0;
        }
        last_ = std::move(core_answers_.front());
        core_answers_.pop_front();
        return code(*last_);
    }
    // An INVITE as the S-CSCF sends it to the phone.
    Message incoming() const {
        auto m = request(resip::INVITE, "sip:ue@192.0.2.10:7100");
        m->header(resip::h_Vias).front().sentHost() = "scscf.test";
        m->header(resip::h_Routes)
            .push_back(resip::NameAddr(resip::Data("<sip:" + token_ + "@pcscf.test:6062;lr>")));
        m->header(resip::h_RecordRoutes).push_back(resip::NameAddr("<sip:s1@scscf.test;lr>"));
        m->header(resip::h_PCalledPartyId) = resip::NameAddr(resip::Data("<" + kImpu + ">"));
        m->header(resip::h_PAssertedIdentities).push_back(resip::NameAddr("<sip:bob@home.test>"));
        m->header(resip::h_PChargingVector) =
            *ims_sip::make_charging_vector("icid-1", "", "home.test");
        return m;
    }
};

TEST_F(PcscfCalls, AnOutgoingCallUsesTheRegisteredIdentityAndServiceRoute) {
    auto m = request(resip::INVITE, "sip:bob@home.test");
    m->header(resip::h_PAssertedIdentities).push_back(resip::NameAddr("<sip:boss@home.test>"));
    m->header(resip::h_PPreferredIdentities).push_back(resip::NameAddr("<sip:boss@home.test>"));
    m->header(resip::h_Routes).push_back(resip::NameAddr("<sip:192.0.2.1:5062;lr>"));
    m->header(resip::h_Routes).push_back(resip::NameAddr("<sip:elsewhere.test;lr>"));
    m->header(resip::h_Requires).push_back(resip::Token("sec-agree"));
    m->header(resip::h_ProxyRequires).push_back(resip::Token("sec-agree"));
    m->header(resip::h_PChargingVector) = *ims_sip::make_charging_vector("forged", "", "x");
    phone_sends(*m);
    const auto invite = forwarded().first;
    ASSERT_TRUE(invite);
    ASSERT_EQ(invite->header(resip::h_PAssertedIdentities).size(), 1u);
    EXPECT_EQ(invite->header(resip::h_PAssertedIdentities).front().uri().toString(), kImpu.c_str());
    EXPECT_FALSE(invite->exists(resip::h_PPreferredIdentities));
    EXPECT_FALSE(invite->exists(resip::h_ProxyRequires));
    ASSERT_EQ(invite->header(resip::h_Routes).size(), 1u);
    EXPECT_EQ(invite->header(resip::h_Routes).front().uri().host(), "scscf.test");
    EXPECT_NE(ims_sip::icid_value(invite->header(resip::h_PChargingVector)), "forged");
    const auto own = invite->header(resip::h_RecordRoutes).front().uri();
    EXPECT_EQ(own.port(), 6062);

    auto ringing = answer_to(*invite, 180, "callee");
    ringing->header(resip::h_RecordRoutes).push_front(resip::NameAddr("<sip:s1@scscf.test;lr>"));
    ringing->header(resip::h_PChargingVector) = *ims_sip::make_charging_vector("i", "", "home");
    ringing->header(resip::h_Privacies).push_back(resip::PrivacyCategory("id"));
    ringing->header(resip::h_PAssertedIdentities).push_back(resip::NameAddr("<sip:bob@home.test>"));
    EXPECT_TRUE(calls_.response_from_core(*parse(encoded(*ringing))));
    ASSERT_EQ(ue_code(), 180);
    EXPECT_FALSE(last_->exists(resip::h_PChargingVector));
    EXPECT_FALSE(last_->exists(resip::h_PAssertedIdentities)) << "the callee asked for privacy";
    const auto shown = last_->header(resip::h_RecordRoutes).back().uri();
    EXPECT_EQ(shown.port(), 5062) << "5.2.6.3.4 step 4: the protected port";
    EXPECT_EQ(shown.user(), own.user());

    auto ok = answer_to(*invite, 200, "callee");
    ok->header(resip::h_RecordRoutes).push_front(resip::NameAddr("<sip:s1@scscf.test;lr>"));
    calls_.response_from_core(*parse(encoded(*ok)));
    ASSERT_EQ(ue_code(), 200);

    auto bye = request(resip::BYE, "sip:bob@192.0.2.20", true);
    bye->header(resip::h_Routes).push_back(resip::NameAddr(shown));
    bye->header(resip::h_Routes).push_back(resip::NameAddr("<sip:wrong.test;lr>"));
    phone_sends(*bye);
    const auto out = forwarded().first;
    ASSERT_EQ(out->header(resip::h_Routes).size(), 1u);
    EXPECT_EQ(out->header(resip::h_Routes).front().uri().user(), "s1") << "the stored route";
    EXPECT_EQ(calls_.dialogs(), 1u);
    calls_.response_from_core(*parse(encoded(*response(*out, 200))));
    EXPECT_EQ(ue_code(), 200);
    EXPECT_EQ(calls_.dialogs(), 0u);
}

TEST_F(PcscfCalls, RefusesWhatThePhoneMayNotSend) {
    phone_sends(*request(resip::INVITE, "sip:bob@home.test"), 7000, 5060);
    EXPECT_EQ(refused(), 403) << "unprotected";
    phone_sends(*request(resip::INVITE, "sip:bob@home.test"), 7009);
    EXPECT_EQ(refused(), 403) << "no security association";
    auto bye = request(resip::BYE, "sip:bob@home.test", true);
    bye->header(resip::h_Routes).push_back(resip::NameAddr("<sip:other@192.0.2.1:5062;lr>"));
    phone_sends(*bye);
    EXPECT_EQ(refused(), 403) << "somebody else's call";
    auto changed = request(resip::INVITE, "sip:bob@home.test");
    changed->header(resip::h_SecurityVerifies).push_back(resip::Token("tls"));
    phone_sends(*changed);
    EXPECT_EQ(refused(), 494);
    auto last_hop = request(resip::INVITE, "sip:bob@home.test");
    last_hop->header(resip::h_MaxForwards).value() = 0;
    phone_sends(*last_hop);
    EXPECT_EQ(refused(), 483);
    EXPECT_EQ(calls_.dialogs(), 0u);
}

TEST_F(PcscfCalls, AnIncomingCallReachesTheProtectedPort) {
    core_sends(*incoming());
    const auto [invite, target] = at_phone();
    ASSERT_TRUE(invite);
    EXPECT_EQ(target, "sip:192.0.2.10:7100;transport=udp");
    EXPECT_EQ(invite->header(resip::h_Vias).front().sentPort(), 5062);
    EXPECT_FALSE(invite->exists(resip::h_Routes));
    EXPECT_FALSE(invite->exists(resip::h_PChargingVector));
    EXPECT_TRUE(invite->exists(resip::h_PAssertedIdentities));
    const auto own = invite->header(resip::h_RecordRoutes).front();
    EXPECT_EQ(own.uri().port(), 5062);

    auto ok = answer_to(*invite, 200, "callee");
    ok->remove(resip::h_RecordRoutes); // a phone that answers wrongly does not break the route
    ok->header(resip::h_PAssertedIdentities).push_back(resip::NameAddr("<sip:boss@home.test>"));
    phone_sends(*ok);
    ASSERT_EQ(core_code(), 200);
    EXPECT_EQ(last_->header(resip::h_Vias).size(), 1u);
    ASSERT_EQ(last_->header(resip::h_RecordRoutes).size(), 2u);
    EXPECT_EQ(last_->header(resip::h_RecordRoutes).front().uri().port(), 6062);
    EXPECT_EQ(last_->header(resip::h_PAssertedIdentities).front().uri().toString(), kImpu.c_str());
    const auto& vector = last_->header(resip::h_PChargingVector);
    EXPECT_EQ(ims_sip::icid_value(vector), "icid-1");
    EXPECT_EQ(vector.param(resip::p_origIoi), "home.test");
    EXPECT_EQ(vector.param(resip::p_termIoi), "visited.test");

    // The called phone hangs up.
    auto bye = request(resip::BYE, "sip:bob@192.0.2.20", true);
    std::swap(bye->header(resip::h_From), bye->header(resip::h_To));
    bye->header(resip::h_Routes).push_back(own);
    phone_sends(*bye);
    const auto out = forwarded().first;
    ASSERT_TRUE(out);
    EXPECT_EQ(out->header(resip::h_Routes).front().uri().user(), "s1");
}

TEST_F(PcscfCalls, TheCallersIdentityIsHiddenOnRequest) {
    auto m = incoming();
    m->header(resip::h_Privacies).push_back(resip::PrivacyCategory("id"));
    core_sends(*m);
    EXPECT_FALSE(at_phone().first->exists(resip::h_PAssertedIdentities));
}

TEST_F(PcscfCalls, ACallIsCancelledInBothDirections) {
    auto m = request(resip::INVITE, "sip:bob@home.test");
    phone_sends(*m);
    m->header(resip::h_RequestLine).method() = resip::CANCEL;
    m->header(resip::h_CSeq).method() = resip::CANCEL;
    phone_sends(*m);
    EXPECT_EQ(ue_code(), 200);
    EXPECT_EQ(cancelled_, 1);
    calls_.response_from_core(*parse(encoded(*response(*forwarded().first, 487))));
    EXPECT_EQ(ue_code(), 487);
    EXPECT_EQ(calls_.dialogs(), 0u);

    auto in = incoming();
    core_sends(*in);
    in->header(resip::h_RequestLine).method() = resip::CANCEL;
    in->header(resip::h_CSeq).method() = resip::CANCEL;
    core_sends(*in);
    EXPECT_EQ(core_code(), 200);
    EXPECT_EQ(cancelled_, 2);
    core_sends(*request(resip::CANCEL, "sip:ue@192.0.2.10"));
    EXPECT_EQ(core_code(), 481);
}

TEST_F(PcscfCalls, RefusesWhatTheCoreMayNotSendAndForgetsCallsOfPhonesThatLeft) {
    core_sends(*incoming(), false);
    EXPECT_EQ(core_code(), 403);
    auto unknown = incoming();
    unknown->header(resip::h_Routes).front().uri().user() = "nobody";
    core_sends(*unknown);
    EXPECT_EQ(core_code(), 404);
    auto bye = request(resip::BYE, "sip:ue@192.0.2.10:7100", true);
    bye->header(resip::h_Routes).push_back(resip::NameAddr("<sip:x@pcscf.test:6062;lr>"));
    core_sends(*bye);
    EXPECT_EQ(core_code(), 481);

    core_sends(*incoming());
    EXPECT_EQ(calls_.dialogs(), 1u);
    pass(2h); // the registration and its security associations are over
    calls_.tick();
    EXPECT_EQ(calls_.dialogs(), 0u);
}

std::string reginfo(const std::string& state,
                    const std::string& contact_state,
                    const std::string& event,
                    const std::string& contact) {
    return "<?xml version=\"1.0\"?><reginfo xmlns=\"urn:ietf:params:xml:ns:reginfo\" version=\"1\" "
           "state=\"full\"><registration aor=\"" +
           kImpu + "\" id=\"a\" state=\"" + state + "\"><contact id=\"b\" state=\"" +
           contact_state + "\" event=\"" + event + "\"><uri>" + contact +
           "</uri></contact></registration></reginfo>";
}

class PcscfRegWatch : public PcscfRegister {
protected:
    RegWatch watch_{{.core_uri = "sip:pcscf.test:6062",
                     .network = "visited.test",
                     .icscfs = {"sip:icscf1.test"}},
                    proxy_,
                    *this,
                    [this] { return now_; }};
    Message subscribe_;

    PcscfRegWatch() {
        proxy_.on_registered(
            [this](const std::string& impi, const Registration& r, std::chrono::seconds life) {
                watch_.registered(impi, r, life);
            });
        register_phone();
        subscribe_ = forwarded().first;
    }
    void accept_subscription() {
        auto ok = response(*subscribe_, 200);
        ok->header(resip::h_To).param(resip::p_tag) = "notifier";
        ok->remove(resip::h_Contacts); // makeResponse puts an empty one there
        ok->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:reg-1@scscf.test>"));
        ok->header(resip::h_Expires).value() = subscribe_->header(resip::h_Expires).value();
        EXPECT_TRUE(watch_.response(*parse(encoded(*ok))));
    }
    Message notification(const std::string& body, const char* state, unsigned int cseq = 1) {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(resip::NOTIFY);
        m->header(resip::h_RequestLine).uri() = subscribe_->header(resip::h_Contacts).front().uri();
        m->header(resip::h_To) = subscribe_->header(resip::h_From);
        m->header(resip::h_From) = subscribe_->header(resip::h_To);
        m->header(resip::h_From).param(resip::p_tag) = "notifier";
        m->header(resip::h_CallId) = subscribe_->header(resip::h_CallId);
        m->header(resip::h_CSeq).method() = resip::NOTIFY;
        m->header(resip::h_CSeq).sequence() = cseq;
        m->header(resip::h_Vias).push_back(subscribe_->header(resip::h_Vias).front());
        m->header(resip::h_Event).value() = "reg";
        m->header(resip::h_SubscriptionState).value() = state;
        const resip::GenericContents contents(resip::Data(body),
                                              resip::Mime("application", "reginfo+xml"));
        m->setContents(&contents);
        return parse(encoded(*m));
    }
};

TEST_F(PcscfRegWatch, SubscribesOnceAndRefreshes) {
    ASSERT_TRUE(subscribe_);
    EXPECT_EQ(subscribe_->method(), resip::SUBSCRIBE);
    EXPECT_EQ(subscribe_->header(resip::h_RequestLine).uri().toString(), kImpu.c_str());
    EXPECT_EQ(subscribe_->header(resip::h_Expires).value(), 4200u);
    EXPECT_EQ(subscribe_->header(resip::h_PAssertedIdentities).front().uri().user(),
              proxy_.registration(kImpi, kUeIp)->flow_token.c_str());
    accept_subscription();
    now_ += 3599s;
    watch_.tick();
    EXPECT_TRUE(core_.empty());
    now_ += 1s;
    watch_.tick(); // 600 s before the end
    const auto refresh = forwarded().first;
    ASSERT_TRUE(refresh);
    EXPECT_EQ(refresh->header(resip::h_RequestLine).uri().user(), "reg-1");
    EXPECT_EQ(refresh->header(resip::h_To).param(resip::p_tag), "notifier");
}

TEST_F(PcscfRegWatch, DropsARegistrationTheNetworkEnded) {
    accept_subscription();
    const auto contact = proxy_.registration(kImpi, kUeIp)->contact;
    EXPECT_TRUE(
        watch_.notify(*notification(reginfo("active", "active", "registered", contact), "active")));
    EXPECT_TRUE(proxy_.registered(kImpi));
    EXPECT_TRUE(watch_.notify(*notification(
        reginfo("active", "terminated", "deactivated", "sip:other@192.0.2.99"), "active", 2)));
    EXPECT_TRUE(proxy_.registered(kImpi)) << "another phone's contact";
    EXPECT_TRUE(watch_.notify(
        *notification(reginfo("terminated", "terminated", "rejected", contact), "terminated", 3)));
    EXPECT_EQ(code(*core_answers_.back()), 200);
    EXPECT_FALSE(proxy_.registered(kImpi));
    EXPECT_EQ(watch_.subscriptions(), 0u);
    EXPECT_EQ(ipsec_.sas.size(), 4u) << "the phone still gets its own notification";
    pass(33s);
    EXPECT_EQ(ipsec_.sas.size(), 0u);
}

TEST_F(PcscfRegWatch, IgnoresForeignAndBrokenNotifications) {
    auto foreign = notification("", "active");
    foreign->header(resip::h_CallId).value() = "other";
    EXPECT_FALSE(watch_.notify(*foreign));
    EXPECT_TRUE(watch_.notify(*notification("<reginfo", "active")));
    EXPECT_EQ(code(*core_answers_.back()), 400);
    EXPECT_TRUE(proxy_.registered(kImpi));
}

TEST_F(PcscfRegWatch, TriesAgainWhenRefused) {
    watch_.response(*parse(encoded(*response(*subscribe_, 480))));
    now_ += 31s;
    watch_.tick();
    const auto again = forwarded().first;
    ASSERT_TRUE(again);
    EXPECT_FALSE(again->header(resip::h_To).exists(resip::p_tag));
}

} // namespace
