// ADR-0835: calls through the S-CSCF (TS 24.229 V19.7.0 5.4.3, 5.4.5) with a scripted HSS and a
// clock the test moves.

#include <deque>
#include <fstream>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/GenericContents.hxx>

#include "calls.hpp"
#include "filter_criteria.hpp"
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
    scscf::Calls calls;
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

    ScscfCalls() : ScscfCalls({}, {}) {}
    // ADR-0840: both users get the same initial filter criteria.
    ScscfCalls(const std::vector<sbi_gen::Ifc>& ifcs, scscf::SharedIfcSets shared)
        : calls({.server_name = "sip:scscf." + kDomain,
                 .route_uri = "sip:127.0.0.1:6060",
                 .home_network = kDomain,
                 .icscfs = {"sip:icscf1.test", "sip:icscf2.test"},
                 .shared_ifc_sets = std::move(shared),
                 .as_answer_within = 4s},
                registrar,
                *this,
                {},
                [this] { return now; }) {
        registrar.on_change([this](const scscf::Change& c) { released = calls.changed(c); });
        hss.data.services = {{.identities = {kImpu, kTel}, .ifcs = ifcs, .shared_ifc_sets = {1}}};
        alice_route = enroll(alice);
        hss.data.identities = {{.uri = kBob, .display_name = "", .barred = false}};
        hss.data.services = {{.identities = {kBob}, .ifcs = ifcs, .shared_ifc_sets = {}}};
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

public:
    static Message request_for_test(resip::MethodTypes method, const std::string& to) {
        return request(method, to);
    }

protected:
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

// ---- ADR-0840: initial filter criteria and ISC (TS 24.229 5.4.3.2 steps 3 to 5, 5.4.3.3) -------

sbi_gen::Spt spt(std::int64_t group, bool negated = false) {
    return {.conditionNegated = negated, .sptGroup = {group}};
}

sbi_gen::Ifc ifc(std::int64_t priority,
                 const std::string& as,
                 const std::string& method,
                 const std::string& session_case,
                 std::optional<bool> session_continue = std::nullopt) {
    auto by_method = spt(0);
    by_method.sipMethod = method;
    auto by_case = spt(1);
    by_case.sessionCase = sbi_gen::RequestDirection{session_case};
    return {.priority = priority,
            .trigger = sbi_gen::TriggerPoint{.conditionType = {sbi_gen::TypeOfCondition::CNF},
                                             .sptList = {by_method, by_case}},
            .appServer = {.asUri = as, .sessionContinue = session_continue}};
}

const std::string kOrig = sbi_gen::RequestDirection::ORIGINATING_REGISTERED;
const std::string kTerm = sbi_gen::RequestDirection::TERMINATING_REGISTERED;

std::string top_route(const resip::SipMessage& m) {
    return m.exists(resip::h_Routes) && !m.header(resip::h_Routes).empty()
               ? resip::Data::from(m.header(resip::h_Routes).front().uri()).c_str()
               : "";
}

std::string served_user(const resip::SipMessage& m) {
    const resip::ExtensionHeader header("P-Served-User");
    return m.exists(header) ? m.header(header).front().value().c_str() : "";
}

// What an AS acting as a proxy sends back: the S-CSCF's Route entry on top, its own Via and
// Record-Route entry added.
std::unique_ptr<resip::SipMessage> as_sends_back(const resip::SipMessage& received) {
    auto back = parse(received);
    back->header(resip::h_Routes).pop_front();
    resip::Via via;
    via.transport() = "UDP";
    via.sentHost() = "as.test";
    via.param(resip::p_branch).reset();
    back->header(resip::h_Vias).push_front(via);
    back->header(resip::h_RecordRoutes).push_front(resip::NameAddr("<sip:as.test;lr>"));
    return back;
}

class ScscfIsc : public ScscfCalls {
protected:
    ScscfIsc()
        : ScscfCalls({ifc(20, "sip:message-as.test;lr", "MESSAGE", kOrig),
                      ifc(10, "sip:gwf.test;lr", "INVITE", kOrig),
                      ifc(30, "sip:mmtel.test;lr", "INVITE", kTerm, false)},
                     {{1, {ifc(15, "sip:shared.test;lr", "OPTIONS", kOrig)}}}) {}
};

TEST_F(ScscfIsc, AnOriginatingCallGoesToTheMatchingAsAndOnWhenItComesBack) {
    receive(*from_alice(resip::INVITE, kBob));
    const auto [to_as, where] = next();
    EXPECT_EQ(where, "route") << "by the Route the S-CSCF put on";
    ASSERT_EQ(to_as->header(resip::h_Routes).size(), 2u);
    EXPECT_EQ(top_route(*to_as), "sip:gwf.test;lr");
    const auto odi = to_as->header(resip::h_Routes).back().uri();
    EXPECT_EQ(odi.host(), "127.0.0.1");
    EXPECT_TRUE(odi.user().prefix("odi-"));
    EXPECT_EQ(served_user(*to_as), "<" + kImpu + ">;sescase=orig;regstate=reg");
    EXPECT_EQ(to_as->header(resip::h_RecordRoutes).size(), 2u) << "record-routed towards the AS";

    receive(*as_sends_back(*to_as));
    const auto [onward, to] = next();
    EXPECT_EQ(to, "sip:icscf1.test") << "no other iFC matches an INVITE of an originating call";
    EXPECT_FALSE(onward->exists(resip::h_Routes));
    EXPECT_EQ(served_user(*onward), "") << "14A: not towards an AS";
    EXPECT_EQ(onward->header(resip::h_RecordRoutes).size(), 4u);
    EXPECT_EQ(ims_sip::icid_value(onward->header(resip::h_PChargingVector)), "icid-1");

    answer(*onward, 200, "<sip:pb@pcscf.test;lr>");
    EXPECT_EQ(answered(), 200) << "back to the AS";
    answer(*to_as, 200, "<sip:pb@pcscf.test;lr>");
    const auto ok = next().first;
    EXPECT_EQ(code(*ok), 200);
    EXPECT_EQ(ok->header(resip::h_PChargingVector).param(resip::p_origIoi), "visited.test");
    EXPECT_EQ(calls.dialogs(), 2u) << "the user's own leg and the AS's";
}

TEST_F(ScscfIsc, FilterCriteriaRunInPriorityOrderSharedSetsIncluded) {
    receive(*from_alice(resip::OPTIONS, kBob));
    const auto [to_shared, where] = next();
    EXPECT_EQ(top_route(*to_shared), "sip:shared.test;lr") << "shared set 1 of the HSS profile";
    receive(*from_alice(resip::MESSAGE, kBob));
    EXPECT_EQ(top_route(*next().first), "sip:message-as.test;lr");
}

TEST_F(ScscfIsc, AStaleOriginalDialogIdentifierIsRefused) {
    receive(*from_alice(resip::INVITE, kBob));
    const auto to_as = next().first;
    now += 200s;
    calls.tick();
    while (!sent.empty()) {
        next(); // the 408 of the silent AS
    }
    receive(*as_sends_back(*to_as));
    EXPECT_EQ(answered(), 481);
}

TEST_F(ScscfIsc, ATerminatingCallGoesThroughItsAsBeforeTheUe) {
    receive(*request(resip::INVITE, kBob));
    const auto to_as = next().first;
    EXPECT_EQ(top_route(*to_as), "sip:mmtel.test;lr");
    EXPECT_EQ(served_user(*to_as), "<" + kBob + ">;sescase=term;regstate=reg");
    EXPECT_EQ(to_as->header(resip::h_RequestLine).uri().getAor(), resip::Uri(kBob.c_str()).getAor())
        << "the Request-URI is still the user's";

    receive(*as_sends_back(*to_as));
    const auto to_ue = next().first;
    EXPECT_EQ(resip::Data::from(to_ue->header(resip::h_RequestLine).uri()),
              "sip:bob@192.0.2.20:5090");
    EXPECT_EQ(top_route(*to_ue), "sip:flow-b@127.0.0.1:25480;lr") << "the Path of the registration";
    EXPECT_EQ(served_user(*to_ue), "");
}

TEST_F(ScscfIsc, AnAsThatDoesNotAnswerIsPassedBy) {
    receive(*from_alice(resip::INVITE, kBob));
    const auto to_as = next().first;
    now += 3s;
    calls.tick();
    EXPECT_TRUE(sent.empty());
    now += 2s;
    calls.tick();
    EXPECT_EQ(cancelled, 1) << "the silent attempt is cancelled";
    const auto [onward, to] = next();
    EXPECT_EQ(to, "sip:icscf1.test") << "SESSION_CONTINUED is the default";
    EXPECT_EQ(onward->header(resip::h_RecordRoutes).size(), 2u)
        << "the Record-Route entry towards the AS is taken back";
    answer(*onward, 200, "<sip:pb@pcscf.test;lr>");
    EXPECT_EQ(answered(), 200);
    EXPECT_EQ(calls.dialogs(), 1u);
}

TEST_F(ScscfIsc, AnAsFailingBeforeRingingIsPassedByButNotOnceItCameBack) {
    receive(*from_alice(resip::INVITE, kBob));
    auto to_as = next().first;
    answer(*to_as, 500);
    const auto [onward, to] = next();
    EXPECT_EQ(to, "sip:icscf1.test");

    receive(*from_alice(resip::INVITE, kBob));
    to_as = next().first;
    receive(*as_sends_back(*to_as));
    next(); // to the I-CSCF
    answer(*to_as, 500);
    EXPECT_EQ(answered(), 500) << "what failed is further on: the answer goes back";
}

TEST_F(ScscfIsc, SessionTerminatedEndsTheCallWhenTheAsFails) {
    receive(*request(resip::INVITE, kBob));
    auto to_as = next().first;
    answer(*to_as, 503);
    EXPECT_EQ(answered(), 500) << "the AS's 503 goes back, as a 500 (RFC 3261 16.7 step 6)";

    receive(*request(resip::INVITE, kBob));
    to_as = next().first;
    now += 5s;
    calls.tick();
    EXPECT_EQ(cancelled, 1);
    EXPECT_EQ(answered(), 408) << "5.4.3.3 SESSION_TERMINATED: a 408 or a 5xx towards the origin";
}

// TS 29.228 Annex C: Method="INVITE" OR Method="MESSAGE" OR (Method="SUBSCRIBE" AND NOT
// Header="From" Content="joe"), as CNF and as DNF.
TEST(ScscfFilterCriteria, AnnexCExampleInBothForms) {
    const auto method = [](const char* m, std::vector<std::int64_t> groups) {
        sbi_gen::Spt s{.conditionNegated = false, .sptGroup = std::move(groups)};
        s.sipMethod = m;
        return s;
    };
    auto not_joe = [](std::vector<std::int64_t> groups) {
        sbi_gen::Spt s{.conditionNegated = true, .sptGroup = std::move(groups)};
        s.sipHeader = sbi_gen::HeaderSipRequest{.header = "^From$", .content = "joe"};
        return s;
    };
    const sbi_gen::TriggerPoint cnf{.conditionType = {sbi_gen::TypeOfCondition::CNF},
                                    .sptList = {method("INVITE", {1, 2}),
                                                method("MESSAGE", {1, 2}),
                                                method("SUBSCRIBE", {1}),
                                                not_joe({2})}};
    const sbi_gen::TriggerPoint dnf{
        .conditionType = {sbi_gen::TypeOfCondition::DNF},
        .sptList = {
            method("INVITE", {1}), method("MESSAGE", {2}), method("SUBSCRIBE", {3}), not_joe({3})}};
    const auto m = [](resip::MethodTypes type, const char* from) {
        auto r = ScscfCalls::request_for_test(type, "sip:b@b.test");
        r->header(resip::h_From) = resip::NameAddr(resip::Data(from));
        return r;
    };
    for (const auto* trigger : {&cnf, &dnf}) {
        EXPECT_TRUE(scscf::matches(*trigger, *m(resip::INVITE, "<sip:joe@a.test>;tag=1"), kOrig));
        EXPECT_TRUE(scscf::matches(*trigger, *m(resip::MESSAGE, "<sip:joe@a.test>;tag=1"), kOrig));
        EXPECT_TRUE(
            scscf::matches(*trigger, *m(resip::SUBSCRIBE, "<sip:ann@a.test>;tag=1"), kOrig));
        EXPECT_FALSE(
            scscf::matches(*trigger, *m(resip::SUBSCRIBE, "<sip:joe@a.test>;tag=1"), kOrig));
        EXPECT_FALSE(scscf::matches(*trigger, *m(resip::OPTIONS, "<sip:ann@a.test>;tag=1"), kOrig));
    }
    EXPECT_TRUE(scscf::matches(std::nullopt, *m(resip::OPTIONS, "<sip:a@a.test>"), kOrig))
        << "B.2.2: no trigger point is an unconditional one";
}

TEST(ScscfFilterCriteria, RequestUriSessionCaseAndSdp) {
    auto r = ScscfCalls::request_for_test(resip::INVITE, "tel:+15551234");
    sbi_gen::Spt by_uri{.conditionNegated = false, .sptGroup = {0}};
    by_uri.requestUri = "^\\+1555";
    const sbi_gen::TriggerPoint uri{.conditionType = {sbi_gen::TypeOfCondition::CNF},
                                    .sptList = {by_uri}};
    EXPECT_TRUE(scscf::matches(uri, *r, kOrig)) << "F.1: the telephone-subscriber of a tel URI";
    auto sip = ScscfCalls::request_for_test(resip::INVITE, "sip:+15551234@b.test");
    EXPECT_FALSE(scscf::matches(uri, *sip, kOrig)) << "F.1: the hostport of a SIP URI";

    sbi_gen::Spt by_case{.conditionNegated = false, .sptGroup = {0}};
    by_case.sessionCase = sbi_gen::RequestDirection{kTerm};
    const sbi_gen::TriggerPoint term{.conditionType = {sbi_gen::TypeOfCondition::CNF},
                                     .sptList = {by_case}};
    EXPECT_TRUE(scscf::matches(term, *r, kTerm));
    EXPECT_FALSE(scscf::matches(term, *r, kOrig));

    sbi_gen::Spt audio{.conditionNegated = false, .sptGroup = {0}};
    audio.sessionDescription = sbi_gen::SdpDescription{.line = "^m$", .content = "^audio"};
    const sbi_gen::TriggerPoint sdp{.conditionType = {sbi_gen::TypeOfCondition::CNF},
                                    .sptList = {audio}};
    EXPECT_FALSE(scscf::matches(sdp, *r, kOrig)) << "no body";
    const resip::Data body("v=0\r\no=- 1 1 IN IP4 192.0.2.1\r\ns=-\r\nc=IN IP4 192.0.2.1\r\n"
                           "t=0 0\r\nm=audio 4000 RTP/AVP 0\r\n");
    r->setContents(
        std::make_unique<resip::GenericContents>(body, resip::Mime("application", "sdp")));
    EXPECT_TRUE(scscf::matches(sdp, *r, kOrig));
}

TEST(ScscfFilterCriteria, OwnAndSharedSetsInPriorityOrder) {
    const auto at = [](std::int64_t p) {
        return sbi_gen::Ifc{.priority = p, .appServer = {.asUri = "sip:as" + std::to_string(p)}};
    };
    const auto list = scscf::ordered_ifcs({at(30), at(10)}, {7, 9}, {{7, {at(20)}}, {8, {at(5)}}});
    ASSERT_EQ(list.size(), 3u) << "set 8 is not the user's, set 9 is not configured";
    EXPECT_EQ(list[0].priority, 10);
    EXPECT_EQ(list[1].priority, 20);
    EXPECT_EQ(list[2].priority, 30);
}

// ADR-0841 (user decision 2026-12-21, option a): the lab's shared set 1, which every lab profile
// names, sends originating INVITEs, and only those, to the IMS-GWF, and a call it cannot reach
// ends.
TEST(ScscfFilterCriteria, TheLabSharedSetSendsOriginatingCallsToTheImsGwf) {
    std::ifstream file(SOURCE_ROOT "/config/scscf.json");
    const auto config = nlohmann::json::parse(file);
    const auto& set = config.at("shared_ifc_sets").at(0);
    EXPECT_EQ(set.at("id").get<std::int64_t>(), 1);
    const auto ifcs = set.at("ifcs").get<std::vector<sbi_gen::Ifc>>();
    ASSERT_EQ(ifcs.size(), 1u);
    EXPECT_EQ(ifcs[0].appServer.asUri, "sip:127.0.0.1:6070") << "the IMS-GWF's sip_route_uri";
    EXPECT_EQ(ifcs[0].appServer.sessionContinue, std::optional<bool>(false))
        << "SESSION_TERMINATED: no call goes on uncharged";
    const auto invite = ScscfCalls::request_for_test(resip::INVITE, "sip:b@b.test");
    EXPECT_TRUE(scscf::matches(ifcs[0].trigger, *invite, kOrig));
    EXPECT_FALSE(scscf::matches(ifcs[0].trigger, *invite, kTerm));
    const auto message = ScscfCalls::request_for_test(resip::MESSAGE, "sip:b@b.test");
    EXPECT_FALSE(scscf::matches(ifcs[0].trigger, *message, kOrig));
}

} // namespace
