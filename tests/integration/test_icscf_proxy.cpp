// ADR-0825: the I-CSCF's routing (TS 24.229 5.3) with a scripted HSS, a recording SIP sender and a
// clock the test moves. No processes or sockets.

#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/ExtensionParameter.hxx>
#include <resip/stack/Helper.hxx>
#include <string>
#include <utility>
#include <vector>

#include "ims_sip/charging_vector.hpp"
#include "proxy.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using Message = std::unique_ptr<resip::SipMessage>;
using Kind = icscf::HssError::Kind;

const std::string kA = "sip:a.ims.test";
const std::string kB = "sip:b.ims.test";
const std::string kC = "sip:c.ims.test";
const std::string kOwn = "sip:icscf.ims.test:6061";

struct FakeHss : icscf::Hss {
    tl::expected<icscf::Location, icscf::HssError> location;
    tl::expected<icscf::Assistance, icscf::HssError> choices;
    std::string impu;
    std::optional<icscf::Registration> registration;
    int queries = 0;

    tl::expected<icscf::Location, icscf::HssError>
    authorize(const std::string& id, const std::optional<icscf::Registration>& r) override {
        ++queries;
        impu = id;
        registration = r;
        return location;
    }
    tl::expected<icscf::Assistance, icscf::HssError> assistance(const std::string&) override {
        return choices;
    }
};

struct FakeSip : icscf::SipSender {
    struct Sent {
        Message message;
        std::string next_hop;
    };
    std::deque<Sent> sent;
    std::vector<resip::Data> cancelled;
    void send(Message m) override { record(std::move(m), ""); }
    void send_to(Message m, const resip::Uri& next) override {
        record(std::move(m), next.toString().c_str());
    }
    void record(Message m, const std::string& next_hop) {
        if (m->isRequest()) { // as the stack does
            m->header(resip::h_Vias).front().transport() = "TCP";
            m->header(resip::h_Vias).front().sentHost() = "icscf.ims.test";
        }
        sent.push_back({std::move(m), next_hop});
    }
    void cancel(const resip::Data& id) override { cancelled.push_back(id); }
};

int code(const resip::SipMessage& m) {
    return m.isResponse() ? m.header(resip::h_StatusLine).statusCode() : 0;
}

std::string request_uri(const resip::SipMessage& m) {
    return m.header(resip::h_RequestLine).uri().toString().c_str();
}

class IcscfProxy : public ::testing::Test {
protected:
    FakeHss hss_;
    FakeSip sip_;
    std::deque<icscf::Proxy::Job> jobs_;
    bool busy_ = false;
    icscf::Proxy::Clock::time_point now_{1000s};
    std::vector<std::pair<std::string, int>> answered_;
    icscf::ScscfSelector selector_{{{kA, "sip:192.0.2.1:6060;transport=tcp", {1, 2}},
                                    {kB, "sip:192.0.2.2:6060;transport=tcp", {1, 2, 3}},
                                    {kC, "sip:192.0.2.3:6060;transport=tcp", {1}}}};
    icscf::Proxy proxy_{
        {.own_uris = {kOwn}, .max_transactions = 5},
        selector_,
        hss_,
        sip_,
        [this](icscf::Proxy::Job job) {
            if (!busy_) {
                jobs_.push_back(std::move(job));
            }
            return !busy_;
        },
        [this](const std::string& method, int c) { answered_.emplace_back(method, c); },
        [this] { return now_; }};
    int next_ = 0;

    static Message wire(const std::string& text) {
        Message m(resip::SipMessage::make(resip::Data(text), true));
        m->setReceivedTransportTuple(resip::Tuple("192.0.2.9", 5060, resip::V4, resip::UDP));
        return m;
    }
    std::string text(const std::string& method,
                     const std::string& uri,
                     const std::string& to,
                     const std::string& more = "") {
        ++next_;
        return method + " " + uri + " SIP/2.0\r\n" +
               "Via: SIP/2.0/UDP pcscf.test:5060;branch=z9hG4bK-in-" + std::to_string(next_) +
               "\r\nMax-Forwards: 70\r\nFrom: <sip:alice@ims.test>;tag=f\r\nTo: <" + to +
               ">\r\nCall-ID: call-" + std::to_string(next_) + "\r\nCSeq: 1 " + method + "\r\n" +
               more + "Content-Length: 0\r\n\r\n";
    }
    std::string reg(const std::string& more = "Contact: <sip:ue@192.0.2.10>\r\n") {
        return text("REGISTER", "sip:ims.test", "sip:Bob@IMS.test:5070;x=y", more);
    }
    std::string invite(const std::string& uri = "sip:bob@ims.test", const std::string& more = "") {
        return text("INVITE", uri, "sip:bob@ims.test", more);
    }
    void receive(const std::string& message, bool trusted = true) {
        proxy_.receive(wire(message), trusted);
        run();
    }
    void run() {
        while (!jobs_.empty()) {
            const auto job = std::move(jobs_.front());
            jobs_.pop_front();
            job();
        }
    }
    FakeSip::Sent take() {
        if (sip_.sent.empty()) {
            ADD_FAILURE() << "nothing was sent";
            return {std::make_unique<resip::SipMessage>(), ""};
        }
        auto out = std::move(sip_.sent.front());
        sip_.sent.pop_front();
        return out;
    }
    // The answer of an S-CSCF to a forwarded request, as it arrives from the network.
    void respond(const resip::SipMessage& request, int status, const std::string& more = "") {
        Message m(resip::Helper::makeResponse(request, status));
        const resip::Data encoded = resip::Data::from(*m);
        std::string wired(encoded.data(), encoded.size());
        wired.insert(wired.find("\r\n") + 2, more);
        receive(wired);
    }
    void pass(std::chrono::milliseconds time) {
        now_ += time;
        proxy_.tick();
        run();
    }
    void assigned(const std::string& name) {
        hss_.location = icscf::Location{.server_name = name, .assistance = {}};
    }
    void choose_by(icscf::Assistance a) {
        hss_.location = icscf::Location{.server_name = "", .assistance = std::move(a)};
    }
};

// ---- Registration, 5.3.1 ------------------------------------------------------------------------

TEST(IcscfServers, AreThoseOfTheNewestSettings) {
    icscf::ScscfSelector selector({{kA, "sip:192.0.2.1", {1}}});
    EXPECT_EQ(selector.select({.names = {}, .mandatory = {1}, .optional = {}}, {}), kA);
    selector.set({{kB, "sip:192.0.2.2", {1}}});
    EXPECT_EQ(selector.select({.names = {}, .mandatory = {1}, .optional = {}}, {}), kB);
    EXPECT_EQ(selector.next_hop(kB), "sip:192.0.2.2");
    EXPECT_EQ(selector.next_hop(kA), kA) << "the DNS has to know it now";
}

TEST_F(IcscfProxy, SendsARegisterToTheAssignedScscfAndItsAnswerBack) {
    assigned(kA);
    receive(reg("Contact: <sip:ue@192.0.2.10>\r\nP-Visited-Network-ID: visited.test\r\n"
                "Route: <" +
                kOwn + ";lr>\r\n"));
    EXPECT_EQ(hss_.impu, "sip:Bob@ims.test");
    ASSERT_TRUE(hss_.registration);
    EXPECT_EQ(hss_.registration->impi, "Bob@ims.test"); // derived: no Authorization
    EXPECT_EQ(hss_.registration->visited_network, "visited.test");
    EXPECT_FALSE(hss_.registration->deregistration);

    const auto out = take();
    EXPECT_EQ(request_uri(*out.message), kA);
    EXPECT_EQ(out.next_hop, "sip:192.0.2.1:6060;transport=tcp");
    EXPECT_EQ(out.message->header(resip::h_MaxForwards).value(), 69u);
    EXPECT_EQ(out.message->header(resip::h_Vias).size(), 2u);
    EXPECT_FALSE(out.message->exists(resip::h_Routes));

    respond(*out.message, 401);
    const auto back = take();
    EXPECT_EQ(code(*back.message), 401);
    EXPECT_EQ(back.message->header(resip::h_Vias).size(), 1u);
    EXPECT_EQ(back.message->header(resip::h_Vias).front().sentHost(), "pcscf.test");
    EXPECT_EQ(answered_, (std::vector<std::pair<std::string, int>>{{"REGISTER", 401}}));
}

TEST_F(IcscfProxy, TakesThePrivateIdentityFromAuthorizationAndSeesADeregistration) {
    assigned(kA);
    const std::string auth =
        "Authorization: Digest username=\"bob-private@ims.test\", "
        "realm=\"ims.test\", nonce=\"\", uri=\"sip:ims.test\", response=\"\"\r\n";
    receive(reg(auth + "Contact: *\r\nExpires: 0\r\n"));
    EXPECT_EQ(hss_.registration->impi, "bob-private@ims.test");
    EXPECT_TRUE(hss_.registration->deregistration);
    receive(reg("Contact: <sip:ue@192.0.2.10>;expires=0\r\nExpires: 3600\r\n"));
    EXPECT_TRUE(hss_.registration->deregistration);
    receive(reg("Contact: <sip:ue@192.0.2.10>;expires=60\r\nExpires: 0\r\n"));
    EXPECT_FALSE(hss_.registration->deregistration);
}

TEST_F(IcscfProxy, RefusesARegisterFromOutsideTheTrustDomain) {
    receive(reg(), false);
    EXPECT_EQ(code(*take().message), 403);
    EXPECT_EQ(hss_.queries, 0);
}

TEST_F(IcscfProxy, AnswersARegisterTheHssRefusesOrCannotCheck) {
    for (const auto& [kind, expected] : {std::pair{Kind::kUnknownUser, 403},
                                         std::pair{Kind::kRefused, 403},
                                         std::pair{Kind::kFailed, 480}}) {
        hss_.location = tl::unexpected(icscf::HssError{.kind = kind, .detail = "x"});
        receive(reg());
        EXPECT_EQ(code(*take().message), expected);
    }
}

TEST_F(IcscfProxy, SelectsByCapabilitiesAndTriesAnotherScscf) {
    choose_by({.names = {}, .mandatory = {1}, .optional = {2, 3}});
    receive(reg());
    const auto first = take();
    EXPECT_EQ(request_uri(*first.message), kB); // both optional capabilities

    pass(5s); // no answer
    const auto second = take();
    EXPECT_EQ(request_uri(*second.message), kA + ";scscf-reselection"); // one of them
    respond(*second.message, 480);
    const auto third = take();
    EXPECT_EQ(request_uri(*third.message), kC + ";scscf-reselection"); // none
    respond(*first.message, 200);                                      // too late
    EXPECT_TRUE(sip_.sent.empty());
    respond(*third.message, 302);
    EXPECT_EQ(code(*take().message), 504); // none is left
    EXPECT_EQ(proxy_.reselections(), 3u);
}

TEST_F(IcscfProxy, AsksForCapabilitiesWhenTheAssignedScscfIsDown) {
    assigned(kA);
    hss_.choices = icscf::Assistance{.names = {kA, kC}, .mandatory = {9}, .optional = {}};
    receive(reg());
    const auto first = take();
    Message own(resip::Helper::makeResponse(*first.message, 503)); // made by the stack itself
    proxy_.receive(std::move(own), false);
    run();
    EXPECT_EQ(request_uri(*take().message), kC + ";scscf-reselection");
}

TEST_F(IcscfProxy, Answers600WithoutACapableScscf) {
    choose_by({.names = {}, .mandatory = {1, 7}, .optional = {}});
    receive(reg());
    EXPECT_EQ(code(*take().message), 600);
}

TEST_F(IcscfProxy, EqualScscfsTakeTurns) {
    choose_by({.names = {}, .mandatory = {2}, .optional = {}});
    receive(reg());
    receive(reg());
    const auto one = take();
    const auto two = take();
    EXPECT_NE(request_uri(*one.message), request_uri(*two.message));
}

// ---- Incoming calls, 5.3.2 ----------------------------------------------------------------------

TEST_F(IcscfProxy, RoutesACallToTheUsersScscf) {
    assigned(kA);
    receive(invite("sip:bob@ims.test", "Route: <" + kOwn + ";lr>\r\nP-Profile-Key: <sip:x@y>\r\n"));
    EXPECT_EQ(hss_.impu, "sip:bob@ims.test");
    EXPECT_FALSE(hss_.registration);
    const auto out = take();
    EXPECT_EQ(request_uri(*out.message), "sip:bob@ims.test");
    ASSERT_EQ(out.message->header(resip::h_Routes).size(), 1u);
    EXPECT_EQ(out.message->header(resip::h_Routes).front().uri().toString(),
              resip::Data(kA + ";lr"));
    EXPECT_TRUE(ims_sip::icid_value(out.message->header(resip::h_PChargingVector)));
    EXPECT_FALSE(out.message->exists(resip::ExtensionHeader("P-Profile-Key")));

    respond(*out.message, 100); // only between neighbours
    EXPECT_TRUE(sip_.sent.empty());
    respond(*out.message, 180);
    EXPECT_EQ(code(*take().message), 180);
    pass(60s); // ringing: no other S-CSCF is tried
    EXPECT_TRUE(sip_.sent.empty());
    respond(*out.message, 200);
    EXPECT_EQ(code(*take().message), 200);
    respond(*out.message, 200); // repeated until the caller's ACK arrives
    EXPECT_EQ(code(*take().message), 200);
    EXPECT_EQ(answered_.size(), 1u);
    pass(33s);
    EXPECT_EQ(proxy_.transactions(), 0u);
}

TEST_F(IcscfProxy, LooksUpAPhoneNumberAsATelUri) {
    assigned(kA);
    receive(invite("sip:+999700000000102@ims.test;user=phone"));
    EXPECT_EQ(hss_.impu, "tel:+999700000000102");
    EXPECT_EQ(request_uri(*take().message), "tel:+999700000000102");
    receive(invite("tel:+999-700.000"));
    EXPECT_EQ(hss_.impu, "tel:+999700000");
    EXPECT_EQ(request_uri(*take().message), "tel:+999-700.000");
    receive(invite("sip:+12@ims.test;user=phone;gr=1")); // a GRUU stays
    EXPECT_EQ(hss_.impu, "sip:+12@ims.test");
}

TEST_F(IcscfProxy, KeepsChargingHeadersOfTrustedSendersOnly) {
    assigned(kA);
    const std::string headers = "P-Charging-Vector: icid-value=\"abc\";orig-ioi=home1.test\r\n"
                                "P-Charging-Function-Addresses: ccf=192.0.2.5\r\n";
    receive(invite("sip:bob@ims.test", headers));
    const auto kept = take();
    EXPECT_EQ(ims_sip::icid_value(kept.message->header(resip::h_PChargingVector)), "abc");
    EXPECT_TRUE(kept.message->exists(resip::h_PChargingFunctionAddresses));

    receive(invite("sip:bob@ims.test", headers), false);
    const auto out = take();
    EXPECT_NE(ims_sip::icid_value(out.message->header(resip::h_PChargingVector)), "abc");
    EXPECT_FALSE(out.message->exists(resip::h_PChargingFunctionAddresses));
    respond(*out.message, 183, "P-Charging-Function-Addresses: ccf=192.0.2.5\r\n");
    EXPECT_FALSE(take().message->exists(resip::h_PChargingFunctionAddresses));
}

TEST_F(IcscfProxy, AnswersACallTheHssCannotRoute) {
    for (const auto& [kind, expected] : {std::pair{Kind::kUnknownUser, 404},
                                         std::pair{Kind::kRefused, 480},
                                         std::pair{Kind::kFailed, 504}}) {
        hss_.location = tl::unexpected(icscf::HssError{.kind = kind, .detail = "x"});
        receive(invite());
        EXPECT_EQ(code(*take().message), expected);
    }
}

TEST_F(IcscfProxy, TriesAnotherScscfForACallAndCancelsTheSilentOne) {
    assigned(kA);
    hss_.choices = icscf::Assistance{}; // any S-CSCF
    receive(invite());
    const auto first = take();
    pass(5s);
    ASSERT_EQ(sip_.cancelled.size(), 1u);
    const auto second = take();
    EXPECT_EQ(request_uri(*second.message), "sip:bob@ims.test;scscf-reselection");
    EXPECT_NE(second.next_hop, first.next_hop);
    respond(*first.message, 180); // of the one given up
    EXPECT_TRUE(sip_.sent.empty());
    respond(*second.message, 486);
    EXPECT_EQ(code(*take().message), 486);
}

TEST_F(IcscfProxy, FollowsUseProxyOnce) {
    assigned(kA);
    receive(invite());
    const auto first = take();
    respond(*first.message, 305, "Contact: <sip:other.ims.test>\r\n");
    const auto second = take();
    EXPECT_EQ(second.next_hop, "sip:other.ims.test");
    EXPECT_EQ(request_uri(*second.message), "sip:bob@ims.test");
    respond(*second.message, 305, "Contact: <sip:other.ims.test>\r\n");
    EXPECT_EQ(code(*take().message), 305);
}

TEST_F(IcscfProxy, TimerCEndsACallThatRingsForever) {
    assigned(kA);
    receive(invite());
    const auto out = take();
    respond(*out.message, 180);
    take();
    pass(186s);
    EXPECT_EQ(sip_.cancelled.size(), 1u);
    EXPECT_EQ(code(*take().message), 408);
}

TEST_F(IcscfProxy, PassesACancelOn) {
    assigned(kA);
    auto call = invite();
    receive(call);
    const auto out = take();
    respond(*out.message, 180);
    take();
    auto cancel = call;
    cancel.replace(0, 6, "CANCEL");
    cancel.replace(cancel.find("1 INVITE"), 8, "1 CANCEL");
    receive(cancel);
    EXPECT_EQ(code(*take().message), 200);
    ASSERT_EQ(sip_.cancelled.size(), 1u);
    respond(*out.message, 487);
    EXPECT_EQ(code(*take().message), 487);
}

TEST_F(IcscfProxy, ACancelWhileTheHssIsAskedEndsTheCall) {
    assigned(kA);
    auto call = invite();
    proxy_.receive(wire(call), true);
    auto cancel = call;
    cancel.replace(0, 6, "CANCEL");
    cancel.replace(cancel.find("1 INVITE"), 8, "1 CANCEL");
    proxy_.receive(wire(cancel), true);
    EXPECT_EQ(code(*take().message), 200);
    EXPECT_EQ(code(*take().message), 487);
    run(); // the HSS answers now
    EXPECT_TRUE(sip_.sent.empty());
}

TEST_F(IcscfProxy, RelaysByRouteForTrustedSendersOnly) {
    const std::string routes = "Route: <" + kOwn + ";lr>, <sip:next.test;lr>\r\n";
    receive(invite("sip:bob@ims.test", routes));
    const auto out = take();
    EXPECT_EQ(hss_.queries, 0);
    EXPECT_EQ(out.next_hop, "");
    EXPECT_EQ(out.message->header(resip::h_Routes).size(), 1u);
    EXPECT_EQ(out.message->header(resip::h_Routes).front().uri().host(), "next.test");
    receive(invite("sip:bob@ims.test", routes), false);
    EXPECT_EQ(code(*take().message), 403);
}

TEST_F(IcscfProxy, RefusesWhatItDoesNotServe) {
    const auto refused = [&](const std::string& message, bool trusted = true) {
        receive(message, trusted);
        return code(*take().message);
    };
    EXPECT_EQ(refused(invite("sip:bob@ims.test", "Route: <" + kOwn + ";lr;orig>\r\n")), 501);
    EXPECT_EQ(refused(invite("sip:bob@ims.test", "Route: <" + kOwn + ";lr;orig>\r\n"), false), 403);
    EXPECT_EQ(refused(invite("pres:bob@ims.test")), 416);
    EXPECT_EQ(refused(text("REGISTER", "sip:ims.test", "http:ims.test")), 400);
    EXPECT_EQ(refused(text("INVITE", "sip:bob@ims.test", "sip:b@ims.test", "Route: <:::>\r\n")),
              400);
    auto looping = invite();
    looping.replace(looping.find("Max-Forwards: 70"), 16, "Max-Forwards: 0");
    EXPECT_EQ(refused(looping), 483);
    receive(invite("sip:bob@ims.test", "Proxy-Require: nothing-known\r\n"));
    const auto extension = take();
    EXPECT_EQ(code(*extension.message), 420);
    EXPECT_EQ(extension.message->header(resip::h_Unsupporteds).front().value(), "nothing-known");
    auto later = invite();
    later.replace(later.find("To: <sip:bob@ims.test>"), 22, "To: <sip:bob@ims.test>;tag=1");
    EXPECT_EQ(refused(later), 481);
}

TEST_F(IcscfProxy, RefusesMoreThanItCanHold) {
    assigned(kA);
    busy_ = true;
    receive(invite());
    EXPECT_EQ(code(*take().message), 503);
    busy_ = false;
    for (int i = 0; i < 4; ++i) {
        receive(reg());
        EXPECT_EQ(code(*take().message), 0);
    }
    receive(reg());
    EXPECT_EQ(code(*take().message), 503);
}

} // namespace
