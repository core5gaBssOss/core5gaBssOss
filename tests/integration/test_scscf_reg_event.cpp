// ADR-0832: the registration-state event package of the S-CSCF (TS 24.229 V19.7.0 5.4.2.1, RFC
// 3680, RFC 6665) with a scripted HSS and a clock the test moves.

#include <cstdlib>
#include <fstream>

#include "reg_event.hpp"
#include "scscf_fake_hss.hpp"
#include "scscf_test_ue.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using namespace scscf_test;

const std::string kPcscf = "sip:pcscf@127.0.0.1:25480";

std::string body(const resip::SipMessage& notify) {
    return notify.getContents()->getBodyData().c_str();
}

int count(const std::string& text, const std::string& part) {
    int n = 0;
    for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++n;
    }
    return n;
}

class ScscfRegEvent : public ::testing::Test {
protected:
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
    std::vector<std::unique_ptr<resip::SipMessage>> sent;
    scscf::RegEvents events{
        {.route_uri = "sip:127.0.0.1:6060",
         .home_network = kDomain,
         .max_expires = 7200s,
         .max_per_user = 2},
        registrar,
        [this](std::unique_ptr<resip::SipMessage> m) { sent.push_back(std::move(m)); },
        [this] { return now; }};
    Ue ue;
    std::string service_route;

    ScscfRegEvent() {
        registrar.on_change([this](const scscf::Change& change) { events.changed(change); });
    }
    int do_register(Ue& who) {
        const auto challenge = registrar.handle(*who.request("no"));
        const auto v = hss.vector();
        const auto r = registrar.handle(*who.answer(*challenge, v.xres, v.ik, v.ck));
        if (r->exists(resip::h_ServiceRoutes)) {
            service_route = resip::Data::from(r->header(resip::h_ServiceRoutes).front()).c_str();
        }
        return code(*r);
    }
    // The last NOTIFY sent, after checking that `messages` were sent since the last call.
    const resip::SipMessage& notified(std::size_t messages) {
        EXPECT_EQ(sent.size(), messages);
        keep = std::move(sent.back());
        sent.clear();
        EXPECT_TRUE(keep->isRequest());
        return *keep;
    }
    std::unique_ptr<resip::SipMessage> keep;
};

TEST_F(ScscfRegEvent, TheUeGetsTheStateOfItsIdentities) {
    ASSERT_EQ(do_register(ue), 200);
    auto request = ue.subscribe(kImpu, "sip:ue@192.0.2.10:5090", service_route);
    request->header(resip::h_RecordRoutes).push_back(resip::NameAddr("<sip:a.test;lr>"));
    request->header(resip::h_RecordRoutes).push_back(resip::NameAddr("<sip:b.test;lr>"));
    EXPECT_EQ(events.subscribe(*request), 200);
    ASSERT_EQ(sent.size(), 2U);
    const auto& ok = *sent.front();
    EXPECT_EQ(code(ok), 200);
    EXPECT_EQ(ok.header(resip::h_Expires).value(), 7200U);
    EXPECT_EQ(ok.header(resip::h_Contacts).size(), 1U);
    EXPECT_EQ(ok.header(resip::h_PChargingVector).param(resip::p_origIoi), "visited.test");
    EXPECT_EQ(ok.header(resip::h_PChargingVector).param(resip::p_termIoi), resip::Data(kDomain));
    const auto tag = ok.header(resip::h_To).param(resip::p_tag);

    const auto& n = notified(2);
    EXPECT_EQ(n.method(), resip::NOTIFY);
    EXPECT_EQ(n.header(resip::h_RequestLine).uri(), resip::Uri("sip:ue@192.0.2.10:5090"));
    ASSERT_EQ(n.header(resip::h_Routes).size(), 2U);
    EXPECT_EQ(n.header(resip::h_Routes).front().uri().host(), "a.test");
    EXPECT_EQ(n.header(resip::h_From).param(resip::p_tag), tag);
    EXPECT_EQ(n.header(resip::h_To).param(resip::p_tag), "sub-tag");
    EXPECT_EQ(n.header(resip::h_Event).value(), "reg");
    EXPECT_EQ(n.header(resip::h_SubscriptionState).value(), "active");
    EXPECT_EQ(n.header(resip::h_SubscriptionState).param(resip::p_expires), 7200U);
    EXPECT_EQ(ims_sip::icid_value(n.header(resip::h_PChargingVector)), "icid-sub");
    EXPECT_EQ(n.header(resip::h_PChargingVector).param(resip::p_origIoi), resip::Data(kDomain));
    EXPECT_FALSE(n.header(resip::h_PChargingVector).exists(resip::p_termIoi));
    EXPECT_EQ(n.header(resip::h_ContentType).subType(), "reginfo+xml");
    const auto xml = body(n);
    EXPECT_EQ(count(xml, "<registration "), 2) << xml;
    EXPECT_EQ(count(xml, "version=\"0\" state=\"full\""), 1) << xml;
    EXPECT_EQ(count(xml, "state=\"active\" event=\"registered\""), 1) << xml; // in the REGISTER
    EXPECT_EQ(count(xml, "state=\"active\" event=\"created\""), 1) << xml;    // came with it
    EXPECT_EQ(count(xml, "<uri>sip:ue@192.0.2.10:5090</uri>"), 2) << xml;
    EXPECT_EQ(count(xml, kBarred), 0) << xml;
}

TEST_F(ScscfRegEvent, OnlyTheUserAndItsPcscfMaySubscribe) {
    EXPECT_EQ(events.subscribe(*ue.subscribe(kImpu, kPcscf)), 480); // not registered
    ASSERT_EQ(do_register(ue), 200);
    EXPECT_EQ(events.subscribe(*ue.subscribe("sip:mallory@" + kDomain, kPcscf)), 403);
    EXPECT_EQ(events.subscribe(*ue.subscribe(kBarred, kPcscf)), 403);
    EXPECT_EQ(events.subscribe(*ue.subscribe("sip:other@127.0.0.1:25480;lr", kPcscf)), 403);
    auto other = ue.subscribe(kImpu, kPcscf);
    other->header(resip::h_Event).value() = "presence";
    EXPECT_EQ(events.subscribe(*other), 489);
    EXPECT_EQ(sent.back()->header(resip::h_AllowEvents).front().value(), "reg");
    other = ue.subscribe(kImpu, kPcscf);
    other->remove(resip::h_PAssertedIdentities);
    EXPECT_EQ(events.subscribe(*other), 403);
    EXPECT_EQ(events.subscriptions(), 0U);
    EXPECT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 200); // the URI in Path
}

TEST_F(ScscfRegEvent, EveryChangeIsReported) {
    ASSERT_EQ(do_register(ue), 200);
    ASSERT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 200);
    const auto first = body(notified(2));
    const auto id = first.substr(first.find("<contact id="), 60);

    ASSERT_EQ(code(*registrar.handle(*ue.request("yes"))), 200);
    auto xml = body(notified(1));
    EXPECT_EQ(count(xml, "version=\"1\""), 1);
    EXPECT_EQ(count(xml, "state=\"active\" event=\"refreshed\""), 2) << xml;
    EXPECT_EQ(count(xml, id), 1) << "the contact keeps its id";
    EXPECT_EQ(count(xml, "terminated"), 0) << xml;

    // A new address replaces the old one: one notification with both, and still subscribed.
    ue.contact = "sip:ue@192.0.2.99:5090";
    ue.call_id = "call-new";
    ASSERT_EQ(do_register(ue), 200);
    const auto& n = notified(1);
    EXPECT_EQ(n.header(resip::h_SubscriptionState).value(), "active");
    xml = body(n);
    EXPECT_EQ(count(xml, "<registration "), 2);
    EXPECT_EQ(count(xml, "state=\"terminated\" event=\"unregistered\""), 2) << xml;
    EXPECT_EQ(count(xml, "<uri>sip:ue@192.0.2.99:5090</uri>"), 2) << xml;
    EXPECT_EQ(count(xml, "\" state=\"active\"><contact "), 2) << xml;
}

TEST_F(ScscfRegEvent, AnIdentityTheUserLosesIsReported) {
    ASSERT_EQ(do_register(ue), 200);
    ASSERT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 200);
    notified(2);
    hss.data.identities.pop_back(); // the tel URI
    ASSERT_EQ(do_register(ue), 200);
    const auto xml = body(notified(1));
    EXPECT_EQ(count(xml, "state=\"terminated\" event=\"deactivated\""), 1) << xml;
    EXPECT_EQ(count(xml, "state=\"active\" event=\"refreshed\""), 1) << xml;
}

TEST_F(ScscfRegEvent, TheEndOfTheRegistrationEndsTheSubscription) {
    struct Case {
        const char* event;
        std::function<void()> end;
    };
    const std::vector<Case> cases{
        {"unregistered",
         [&] {
             ue.expires = 0;
             EXPECT_EQ(code(*registrar.handle(*ue.request("yes"))), 200);
             ue.expires = 3600;
         }},
        {"rejected", [&] { registrar.deregistered_by_hss({kImpi}, scscf::End::kRejected); }},
        {"deactivated", [&] { registrar.deregistered_by_hss({kImpi}); }},
        {"expired", [&] {
             now += 3600s;
             registrar.expire();
         }}};
    for (const auto& c : cases) {
        SCOPED_TRACE(c.event);
        ASSERT_EQ(do_register(ue), 200);
        ASSERT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 200);
        notified(2);
        c.end();
        const auto& n = notified(1);
        EXPECT_EQ(n.header(resip::h_SubscriptionState).value(), "terminated");
        EXPECT_EQ(n.header(resip::h_SubscriptionState).param(resip::p_reason), "noresource");
        const auto xml = body(n);
        EXPECT_EQ(count(xml, "\" state=\"terminated\"><contact "), 2) << xml;
        EXPECT_EQ(count(xml, std::string("event=\"") + c.event + "\""), 2) << xml;
        EXPECT_EQ(events.subscriptions(), 0U);
    }
}

TEST_F(ScscfRegEvent, ASubscriptionIsRefreshedEndedAndExpires) {
    ASSERT_EQ(do_register(ue), 200);
    auto refresh = ue.subscribe(ue.hop, kPcscf);
    ASSERT_EQ(events.subscribe(*refresh), 200);
    const auto tag = sent.front()->header(resip::h_To).param(resip::p_tag);
    notified(2);
    refresh->header(resip::h_To).param(resip::p_tag) = tag;
    EXPECT_EQ(events.subscribe(*refresh), 500); // the same CSeq
    sent.clear();

    now += 3000s;
    refresh->header(resip::h_CSeq).sequence() += 1;
    refresh->header(resip::h_Expires).value() = 100'000;
    ASSERT_EQ(events.subscribe(*refresh), 200);
    EXPECT_EQ(sent.front()->header(resip::h_Expires).value(), 7200U); // never longer than ours
    EXPECT_EQ(notified(2).header(resip::h_CSeq).sequence(), 2U);
    EXPECT_EQ(events.expire(), 0U);

    auto stranger = std::make_unique<resip::SipMessage>(*refresh);
    stranger->header(resip::h_From).param(resip::p_tag) = "another";
    EXPECT_EQ(events.subscribe(*stranger), 481);
    sent.clear();

    refresh->header(resip::h_CSeq).sequence() += 1;
    refresh->header(resip::h_Expires).value() = 0;
    ASSERT_EQ(events.subscribe(*refresh), 200);
    const auto& last = notified(2);
    EXPECT_EQ(last.header(resip::h_SubscriptionState).value(), "terminated");
    EXPECT_EQ(last.header(resip::h_SubscriptionState).param(resip::p_reason), "timeout");
    EXPECT_EQ(count(body(last), "state=\"active\""), 4); // the registration itself goes on
    EXPECT_EQ(events.subscriptions(), 0U);

    auto again = ue.subscribe(ue.hop, kPcscf);
    again->header(resip::h_Expires).value() = 60;
    ASSERT_EQ(events.subscribe(*again), 200);
    sent.clear();
    now += 60s;
    EXPECT_EQ(events.expire(), 1U);
    EXPECT_EQ(notified(1).header(resip::h_SubscriptionState).param(resip::p_reason), "timeout");
}

TEST_F(ScscfRegEvent, ASubscriberThatIsGoneIsForgotten) {
    ASSERT_EQ(do_register(ue), 200);
    ASSERT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 200);
    const auto& n = notified(2);
    const auto respond = [&](int status) {
        const std::unique_ptr<resip::SipMessage> r(resip::Helper::makeResponse(n, status));
        events.answered(*r);
        return events.subscriptions();
    };
    EXPECT_EQ(respond(200), 1U);
    EXPECT_EQ(respond(500), 1U);
    EXPECT_EQ(respond(481), 0U);
    ASSERT_EQ(code(*registrar.handle(*ue.request("yes"))), 200);
    EXPECT_TRUE(sent.empty());
}

TEST_F(ScscfRegEvent, TheContactIsWrittenAsXml) {
    auto request = ue.request("no");
    const auto challenge = registrar.handle(*request);
    const auto v = hss.vector();
    request = ue.answer(*challenge, v.xres, v.ik, v.ck);
    request->header(resip::h_Contacts).front() = resip::NameAddr(
        "\"A & B\" <sip:ue@192.0.2.10:5090;x=1>;+sip.instance=\"<urn:uuid:1;2>\";audio;q=0.5");
    ASSERT_EQ(code(*registrar.handle(*request)), 200);
    ASSERT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 200);
    const auto xml = body(notified(2));
    EXPECT_EQ(count(xml, "<display-name>A &amp; B</display-name>"), 2) << xml;
    EXPECT_EQ(count(xml,
                    "<unknown-param name=\"+sip.instance\">&quot;&lt;urn:uuid:1;2&gt;&quot;"
                    "</unknown-param>"),
              2)
        << xml;
    EXPECT_EQ(count(xml, "<unknown-param name=\"audio\"></unknown-param>"), 2) << xml;
    EXPECT_EQ(count(xml, "<unknown-param"), 4) << xml; // neither q nor expires
    if (const char* path = std::getenv("REGINFO_OUT")) {
        std::ofstream(path) << xml;
    }
}

// Two users with one public identity in common (5.4.2.1.2 step 3).
TEST_F(ScscfRegEvent, ASharedIdentityShowsTheOthersContacts) {
    Ue second;
    second.impi = "second@" + kDomain;
    second.contact = "sip:second@192.0.2.20:5090";
    second.call_id = "call-second";
    ASSERT_EQ(do_register(ue), 200);
    ASSERT_EQ(events.subscribe(*ue.subscribe(kImpu, kPcscf, service_route)), 200);
    notified(2);
    ASSERT_EQ(do_register(second), 200);
    auto xml = body(notified(1));
    EXPECT_EQ(count(xml, "<uri>sip:second@192.0.2.20:5090</uri>"), 2) << xml;

    registrar.deregistered_by_hss({second.impi});
    const auto& n = notified(1);
    EXPECT_EQ(n.header(resip::h_SubscriptionState).value(), "active");
    xml = body(n);
    EXPECT_EQ(count(xml, "state=\"terminated\" event=\"deactivated\""), 2) << xml;
    EXPECT_EQ(count(xml, "\" state=\"active\"><contact "), 2) << xml;
}

TEST_F(ScscfRegEvent, SubscriptionsToOneUserAreBounded) {
    ASSERT_EQ(do_register(ue), 200);
    EXPECT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 200);
    EXPECT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 200);
    EXPECT_EQ(events.subscribe(*ue.subscribe(ue.hop, kPcscf)), 503);
}

} // namespace
