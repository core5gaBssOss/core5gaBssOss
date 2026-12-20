// ADR-0835: calls through the S-CSCF (TS 24.229 V19.7.0 5.4.3, 5.4.5) with a scripted HSS and a
// clock the test moves.

#include <deque>

#include "calls.hpp"
#include "scscf_fake_hss.hpp"
#include "scscf_test_ue.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using namespace scscf_test;

const std::string kBobImpi = "999700000000102@" + kDomain;
const std::string kBob = "sip:" + kBobImpi;

std::string encoded(const resip::SipMessage& m) {
    return resip::Data::from(m).c_str();
}

std::unique_ptr<resip::SipMessage> parse(const resip::SipMessage& m) {
    return std::unique_ptr<resip::SipMessage>(
        resip::SipMessage::make(resip::Data(encoded(m)), true));
}

class ScscfCalls : public ::testing::Test, public scscf::CallSip {
protected:
    void send(Message m) override { take(std::move(m), "route"); }
    void send_to(Message m, const resip::Uri& next) override {
        take(std::move(m), next.toString().c_str());
    }
    void cancel(const resip::Data&, const resip::Tokens* reasons) override {
        ++cancelled;
        cancel_reason = reasons == nullptr ? 0U : reasons->front().param(resip::p_cause);
    }
    void take(Message m, const std::string& to) {
        if (m->isRequest()) { // the stack does this
            m->header(resip::h_Vias).front().transport() = "UDP";
            m->header(resip::h_Vias).front().sentHost() = "127.0.0.1";
        }
        sent.emplace_back(std::move(m), to);
    }

    FakeHss hss;
    scscf::Registrar::Clock::time_point now{1h};
    scscf::Registrar registrar{{.server_name = "sip:scscf." + kDomain,
                                .route_uri = "sip:127.0.0.1:6060",
                                .home_network = kDomain,
                                .min_expires = 600s,
                                .max_expires = 7200s,
                                .max_users = 10},
                               hss,
                               [this] { return now; }};
    scscf::Calls calls{{.server_name = "sip:scscf." + kDomain,
                        .route_uri = "sip:127.0.0.1:6060",
                        .home_network = kDomain,
                        .icscfs = {"sip:icscf1.test", "sip:icscf2.test"}},
                       registrar,
                       *this,
                       {},
                       [this] { return now; }};
    std::deque<std::pair<Message, std::string>> sent;
    int cancelled = 0;
    unsigned int cancel_reason = 0;
    Ue alice;
    Ue bob{.impi = kBobImpi,
           .impu = kBob,
           .contact = "sip:bob@192.0.2.20:5090",
           .call_id = "call-2",
           .hop = "sip:flow-b@127.0.0.1:25480;lr"};
    std::string alice_route;

    ScscfCalls() {
        registrar.on_change([this](const scscf::Change& c) { released = calls.changed(c); });
        alice_route = enroll(alice);
        hss.data.identities = {{.uri = kBob, .display_name = "", .barred = false}};
        enroll(bob);
    }
    std::size_t released = 0;

    std::string enroll(Ue& who) {
        const auto challenge = registrar.handle(*who.request("no"));
        const auto v = hss.vector();
        const auto r = registrar.handle(*who.answer(*challenge, v.xres, v.ik, v.ck));
        EXPECT_EQ(code(*r), 200);
        return resip::Data::from(r->header(resip::h_ServiceRoutes).front()).c_str();
    }
    static Message request(resip::MethodTypes method, const std::string& to, bool dialog = false) {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(method);
        m->header(resip::h_RequestLine).uri() = resip::Uri(resip::Data(to));
        m->header(resip::h_From) = resip::NameAddr("<sip:a@a.test>;tag=caller");
        m->header(resip::h_To) = resip::NameAddr("<sip:b@b.test>");
        if (dialog) {
            m->header(resip::h_To).param(resip::p_tag) = "callee";
        }
        m->header(resip::h_CallId).value() = "call";
        m->header(resip::h_CSeq).method() = method;
        m->header(resip::h_CSeq).sequence() = 10;
        m->header(resip::h_MaxForwards).value() = 70;
        resip::Via via;
        via.transport() = "UDP";
        via.sentHost() = "pcscf.test";
        m->header(resip::h_Vias).push_back(via);
        m->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:ue@192.0.2.10:5090>"));
        m->header(resip::h_RecordRoutes).push_back(resip::NameAddr("<sip:pa@pcscf.test;lr>"));
        m->header(resip::h_PChargingVector) =
            *ims_sip::make_charging_vector("icid-1", "", "visited.test");
        return m;
    }
    Message from_alice(resip::MethodTypes method, const std::string& to) const {
        auto m = request(method, to);
        m->header(resip::h_Routes).push_back(resip::NameAddr(resip::Data(alice_route)));
        m->header(resip::h_PAssertedIdentities)
            .push_back(resip::NameAddr(resip::Data("<" + kImpu + ">")));
        return m;
    }
    void receive(const resip::SipMessage& m) { calls.request(parse(m)); }
    std::pair<Message, std::string> next() {
        if (sent.empty()) {
            ADD_FAILURE() << "nothing sent";
            return {std::make_unique<resip::SipMessage>(), ""};
        }
        auto out = std::move(sent.front());
        sent.pop_front();
        return out;
    }
    int answered() { return code(*next().first); }
    // An answer as the next hop gives it, `above` being its own Record-Route entry.
    void answer(const resip::SipMessage& to, int status, const char* above = nullptr) {
        const Message m(resip::Helper::makeResponse(to, status));
        m->header(resip::h_To).param(resip::p_tag) = "callee";
        if (above != nullptr) {
            m->header(resip::h_RecordRoutes).push_front(resip::NameAddr(above));
        }
        m->remove(resip::h_Contacts); // makeResponse puts an empty one there
        m->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:bob@192.0.2.20:5090>"));
        EXPECT_TRUE(calls.response(*parse(*m)));
    }
};

TEST_F(ScscfCalls, AServedUsersCallGoesToTheICscf) {
    receive(*from_alice(resip::INVITE, kBob));
    const auto [invite, to] = next();
    EXPECT_EQ(to, "sip:icscf1.test");
    EXPECT_FALSE(invite->exists(resip::h_Routes));
    EXPECT_EQ(invite->header(resip::h_RecordRoutes).size(), 2u);
    const auto& vector = invite->header(resip::h_PChargingVector);
    EXPECT_EQ(ims_sip::icid_value(vector), "icid-1");
    EXPECT_EQ(vector.param(resip::p_origIoi), resip::Data(kDomain));
    answer(*invite, 200, "<sip:pb@pcscf.test;lr>");
    const auto ok = next().first;
    EXPECT_EQ(ok->header(resip::h_PChargingVector).param(resip::p_origIoi), "visited.test");
    EXPECT_EQ(ok->header(resip::h_PChargingVector).param(resip::p_termIoi), resip::Data(kDomain));
    EXPECT_EQ(calls.dialogs(), 1u);
}

TEST_F(ScscfCalls, ATelephoneNumberIsLookedUpAndGivesASecondIdentity) {
    auto m = from_alice(resip::INVITE, "tel:+999700000000102");
    m->header(resip::h_PAssertedIdentities).front() =
        resip::NameAddr(resip::Data("<" + kTel + ">"));
    receive(*m);
    const auto invite = next().first;
    ASSERT_EQ(invite->header(resip::h_PAssertedIdentities).size(), 2u);
    const auto added = invite->header(resip::h_PAssertedIdentities).back().uri();
    EXPECT_EQ(added.user(), "+999700000000101");
    EXPECT_EQ(added.param(resip::p_user), "phone");
}

TEST_F(ScscfCalls, RefusesCallsItCannotPlace) {
    receive(*from_alice(resip::INVITE, "sip:someone@other.test"));
    EXPECT_EQ(answered(), 404);
    receive(*from_alice(resip::INVITE, "tel:12345;phone-context=" + kDomain));
    EXPECT_EQ(answered(), 404);
    receive(*from_alice(resip::INVITE, "urn:service:sos"));
    EXPECT_GE(answered(), 400);
    auto forged = from_alice(resip::INVITE, kBob);
    forged->header(resip::h_PAssertedIdentities).front() =
        resip::NameAddr(resip::Data("<" + kBob + ">"));
    receive(*forged);
    EXPECT_EQ(answered(), 403);
    EXPECT_EQ(calls.dialogs(), 0u);
}

TEST_F(ScscfCalls, AnIncomingCallTakesThePathOfTheRegistration) {
    auto m = request(resip::INVITE, kBob);
    m->header(resip::h_Routes)
        .push_back(resip::NameAddr(resip::Data("<sip:scscf." + kDomain + ";lr>")));
    receive(*m);
    const auto [invite, to] = next();
    EXPECT_EQ(to, "route");
    EXPECT_EQ(invite->header(resip::h_RequestLine).uri().toString(), "sip:bob@192.0.2.20:5090");
    ASSERT_EQ(invite->header(resip::h_Routes).size(), 1u);
    EXPECT_EQ(invite->header(resip::h_Routes).front().uri().user(), "flow-b");
    EXPECT_EQ(invite->header(resip::h_PCalledPartyId).uri().toString(), kBob.c_str());
    answer(*invite, 408);
    EXPECT_EQ(answered(), 480) << "5.4.3.3: the P-CSCF does not answer";
    EXPECT_EQ(calls.dialogs(), 0u);
}

TEST_F(ScscfCalls, NobodyRegisteredOrBarredIsNotCalled) {
    receive(*request(resip::INVITE, "sip:nobody@" + kDomain));
    EXPECT_EQ(answered(), 480);
    receive(*request(resip::INVITE, kBarred));
    EXPECT_EQ(answered(), 404);
}

TEST_F(ScscfCalls, ByeEndsTheDialogAndLaterRequestsFollowTheRoute) {
    receive(*from_alice(resip::INVITE, kBob));
    const auto invite = next().first;
    const auto own = invite->header(resip::h_RecordRoutes).front();
    answer(*invite, 200, "<sip:pb@pcscf.test;lr>");
    next();
    auto bye = request(resip::BYE, "sip:bob@192.0.2.20:5090", true);
    bye->header(resip::h_Routes).push_back(own);
    bye->header(resip::h_Routes).push_back(resip::NameAddr("<sip:pb@pcscf.test;lr>"));
    receive(*bye);
    const auto out = next().first;
    EXPECT_EQ(out->header(resip::h_Routes).front().uri().user(), "pb");
    answer(*out, 200);
    EXPECT_EQ(answered(), 200);
    EXPECT_EQ(calls.dialogs(), 0u);
}

TEST_F(ScscfCalls, AnEndedRegistrationReleasesTheCall) {
    receive(*from_alice(resip::INVITE, kBob));
    const auto invite = next().first;
    const auto own = invite->header(resip::h_RecordRoutes).front();
    answer(*invite, 200, "<sip:pb@pcscf.test;lr>");
    next();
    registrar.deregistered_by_hss({kImpi});
    EXPECT_EQ(released, 1u);
    const auto to_callee = next().first; // 5.4.5.1.2 steps 1 and 2
    EXPECT_EQ(to_callee->method(), resip::BYE);
    EXPECT_EQ(to_callee->header(resip::h_RequestLine).uri().toString(), "sip:bob@192.0.2.20:5090");
    EXPECT_EQ(to_callee->header(resip::h_Routes).front().uri().user(), "pb");
    EXPECT_EQ(to_callee->header(resip::h_To).param(resip::p_tag), "callee");
    EXPECT_EQ(to_callee->header(resip::h_CSeq).sequence(), 11u);
    EXPECT_EQ(to_callee->header(resip::h_Reasons).front().param(resip::p_cause), 480u);
    const auto to_caller = next().first;
    EXPECT_EQ(to_caller->header(resip::h_RequestLine).uri().toString(), "sip:ue@192.0.2.10:5090");
    EXPECT_EQ(to_caller->header(resip::h_Routes).front().uri().user(), "pa");
    EXPECT_EQ(to_caller->header(resip::h_To).param(resip::p_tag), "caller");

    auto late = request(resip::BYE, "sip:bob@192.0.2.20:5090", true);
    late->header(resip::h_Routes).push_back(own);
    receive(*late);
    EXPECT_EQ(answered(), 481) << "5.4.5.1.3";
    now += 65s;
    calls.tick();
    EXPECT_EQ(calls.dialogs(), 0u);
}

TEST_F(ScscfCalls, AnEndedRegistrationCancelsACallBeingSetUp) {
    receive(*request(resip::INVITE, kBob));
    const auto invite = next().first;
    answer(*invite, 180);
    EXPECT_EQ(answered(), 180);
    registrar.deregistered_by_hss({kBobImpi});
    EXPECT_EQ(cancelled, 1);
    EXPECT_EQ(cancel_reason, 480u);
    EXPECT_EQ(answered(), 480);
    EXPECT_EQ(calls.dialogs(), 0u);
}

TEST_F(ScscfCalls, TimerCEndsACallNobodyAnswers) {
    receive(*request(resip::INVITE, kBob));
    const auto invite = next().first;
    answer(*invite, 180);
    next();
    now += 184s;
    calls.tick();
    EXPECT_EQ(cancelled, 0);
    now += 2s;
    calls.tick();
    EXPECT_EQ(cancelled, 1);
    EXPECT_EQ(answered(), 480) << "never 408 towards the caller: 5.4.3.3";
}

} // namespace
