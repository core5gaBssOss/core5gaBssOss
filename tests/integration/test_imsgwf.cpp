// ADR-0841: the IMS-GWF (TS 32.260 V19.3.0 5.3.2.2 SCUR, 5.3.2.3 service termination) with a
// scripted CHF, a scripted HSS and a clock the test moves. No sockets: the gateway's SIP is
// recorded, its Ro requests answered in order.

#include <deque>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/Helper.hxx>

#include "diameter_core/dictionary.hpp"
#include "gateway.hpp"
#include "identities.hpp"
#include "ims_sip/charging_vector.hpp"
#include "nchf_client.hpp"
#include "ro.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
namespace dict = diameter_core::dictionary;

constexpr const char* kAlice = "sip:alice@ims.test";
constexpr const char* kBob = "tel:+15550100";
constexpr const char* kImsi = "999700000000101";

class FakeRo : public imsgwf::Ro {
public:
    std::optional<imsgwf::ChargingAnswer> charge(const imsgwf::ChargingRequest& r) override {
        requests.push_back(r);
        if (answers.empty()) {
            return granted(60);
        }
        auto a = answers.front();
        answers.pop_front();
        return a;
    }
    static imsgwf::ChargingAnswer granted(std::uint32_t s, bool last = false) {
        return {.result = 2001, .unit_result = 2001, .granted_s = s, .final_units = last};
    }
    static imsgwf::ChargingAnswer refused(std::int32_t unit_result) {
        return {.result = 2001, .unit_result = unit_result, .granted_s = std::nullopt};
    }
    std::vector<imsgwf::ChargingRequest> requests;
    std::deque<std::optional<imsgwf::ChargingAnswer>> answers;
};

class FakeHss : public imsgwf::Identities {
public:
    std::optional<std::string> imsi_of(const std::string& impu) override {
        asked.push_back(impu);
        return imsi;
    }
    std::optional<std::string> imsi = kImsi;
    std::vector<std::string> asked;
};

std::unique_ptr<resip::SipMessage> parse(const resip::SipMessage& m) {
    return std::unique_ptr<resip::SipMessage>(
        resip::SipMessage::make(resip::Data(resip::Data::from(m).c_str()), true));
}

int code(const resip::SipMessage& m) {
    return m.isResponse() ? m.header(resip::h_StatusLine).statusCode() : 0;
}

class ImsGwf : public ::testing::Test, public imsgwf::GatewaySip {
protected:
    void send(Message m) override {
        if (m->isRequest()) {
            m->header(resip::h_Vias).front().transport() = "UDP";
            m->header(resip::h_Vias).front().sentHost() = "127.0.0.1";
        }
        sent.push_back(std::move(m));
    }
    void cancel(const resip::Data&, const resip::Tokens*) override { ++cancelled; }

    imsgwf::Gateway::Clock::time_point now{1h};
    FakeRo ro;
    FakeHss hss;
    imsgwf::Gateway gateway{{.route_uri = "sip:127.0.0.1:6070",
                             .diameter_identity = "gwf.ims.test",
                             .rating_group = 2,
                             .requested_seconds = 300,
                             .reauthorise_before = 5s},
                            ro,
                            hss,
                            *this,
                            [this] { return now; }};
    std::deque<Message> sent;
    int cancelled = 0;

    // An initial INVITE as the S-CSCF sends it over ISC (TS 24.229 5.4.3.2 step 5).
    static Message invite(const char* sescase = "orig") {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(resip::INVITE);
        m->header(resip::h_RequestLine).uri() = resip::Uri(kBob);
        m->header(resip::h_From) = resip::NameAddr("<sip:alice@ims.test>;tag=caller");
        m->header(resip::h_To) = resip::NameAddr("<tel:+15550100>");
        m->header(resip::h_CallId).value() = "call-1";
        m->header(resip::h_CSeq).method() = resip::INVITE;
        m->header(resip::h_CSeq).sequence() = 1;
        m->header(resip::h_MaxForwards).value() = 70;
        resip::Via via;
        via.transport() = "UDP";
        via.sentHost() = "scscf.test";
        m->header(resip::h_Vias).push_back(via);
        m->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:ue@192.0.2.10:5090>"));
        m->header(resip::h_RecordRoutes).push_back(resip::NameAddr("<sip:a@scscf.test;lr>"));
        m->header(resip::h_RecordRoutes).push_back(resip::NameAddr("<sip:pa@pcscf.test;lr>"));
        m->header(resip::h_Routes).push_back(resip::NameAddr("<sip:127.0.0.1:6070;lr>"));
        m->header(resip::h_Routes).push_back(resip::NameAddr("<sip:odi-1@scscf.test;lr>"));
        m->header(resip::h_PAssertedIdentities).push_back(resip::NameAddr("<sip:alice@ims.test>"));
        m->header(resip::h_PChargingVector) =
            *ims_sip::make_charging_vector("icid-1", "", "ims.test");
        m->header(resip::ExtensionHeader("P-Served-User"))
            .push_back(resip::StringCategory(
                resip::Data(std::string("<") + kAlice + ">;sescase=" + sescase + ";regstate=reg")));
        return m;
    }
    Message next() {
        if (sent.empty()) {
            ADD_FAILURE() << "nothing sent";
            return std::make_unique<resip::SipMessage>();
        }
        auto m = std::move(sent.front());
        sent.pop_front();
        return m;
    }
    // The INVITE as it went on, after the 100 Trying.
    Message forwarded() {
        auto trying = next();
        EXPECT_EQ(code(*trying), 100) << "RFC 3261 16.2: before the HSS and the CHF are asked";
        return next();
    }
    void answer(const resip::SipMessage& to, int status) {
        const std::unique_ptr<resip::SipMessage> m(resip::Helper::makeResponse(to, status));
        m->header(resip::h_To).param(resip::p_tag) = "callee";
        m->remove(resip::h_Contacts);
        m->header(resip::h_Contacts).push_back(resip::NameAddr("<sip:bob@192.0.2.20:5090>"));
        EXPECT_TRUE(gateway.response(*parse(*m)));
    }
    // A request in the dialog from the caller, along the route the 200 OK set up.
    Message from_caller(resip::MethodTypes method, const resip::SipMessage& forwarded_invite) {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(method);
        m->header(resip::h_RequestLine).uri() = resip::Uri("sip:bob@192.0.2.20:5090");
        m->header(resip::h_From) = resip::NameAddr("<sip:alice@ims.test>;tag=caller");
        m->header(resip::h_To) = resip::NameAddr("<tel:+15550100>;tag=callee");
        m->header(resip::h_CallId).value() = "call-1";
        m->header(resip::h_CSeq).method() = method;
        m->header(resip::h_CSeq).sequence() = 2;
        m->header(resip::h_MaxForwards).value() = 70;
        resip::Via via;
        via.transport() = "UDP";
        via.sentHost() = "scscf.test";
        m->header(resip::h_Vias).push_back(via);
        m->header(resip::h_Routes)
            .push_back(forwarded_invite.header(resip::h_RecordRoutes).front());
        return m;
    }
    void tick_at(std::chrono::seconds after_answer) {
        now = answered_at + after_answer;
        gateway.tick();
    }
    // Sets up a charged, answered call; returns the INVITE as it went on.
    Message answered_call() {
        gateway.request(parse(*invite()));
        auto on = forwarded();
        answer(*on, 200);
        EXPECT_EQ(code(*next()), 200);
        answered_at = now;
        return on;
    }
    imsgwf::Gateway::Clock::time_point answered_at;
};

TEST_F(ImsGwf, AnOriginatingCallIsReservedBeforeItGoesOnAndEndedByBye) {
    auto first = FakeRo::granted(60);
    first.resource = "https://chf.test/chargingdata/1"; // over Nchf
    ro.answers.emplace_back(first);
    gateway.request(parse(*invite()));
    ASSERT_EQ(ro.requests.size(), 1U);
    const auto initial = ro.requests[0]; // the vector grows below
    EXPECT_EQ(initial.type, dict::Dcc::CcRequestType::kInitial);
    EXPECT_EQ(initial.number, 0U);
    EXPECT_EQ(initial.imsi, kImsi) << "the CHF finds the account by IMSI";
    EXPECT_EQ(hss.asked, std::vector<std::string>{kAlice});
    EXPECT_EQ(initial.served_user, kAlice);
    EXPECT_TRUE(initial.originating);
    EXPECT_EQ(initial.called_party, kBob);
    EXPECT_EQ(initial.icid, "icid-1");
    EXPECT_FALSE(initial.call_id.empty());
    EXPECT_EQ(initial.rating_group, 2U);
    EXPECT_TRUE(initial.session_id.starts_with("gwf.ims.test;")) << "RFC 6733 8.8";
    EXPECT_EQ(initial.requested_s, std::optional<std::uint32_t>(300));

    const auto on = forwarded();
    EXPECT_EQ(resip::Data::from(on->header(resip::h_Routes).front().uri()),
              "sip:odi-1@scscf.test;lr")
        << "back to the S-CSCF with its original dialog identifier";
    EXPECT_EQ(on->header(resip::h_RecordRoutes).size(), 3U) << "record-routed here";
    EXPECT_EQ(gateway.calls(), 1U);

    answer(*on, 200);
    EXPECT_EQ(code(*next()), 200);
    now += 42s;
    gateway.request(parse(*from_caller(resip::BYE, *on)));
    EXPECT_EQ(next()->method(), resip::BYE) << "forwarded";
    ASSERT_EQ(ro.requests.size(), 2U);
    EXPECT_EQ(ro.requests[1].type, dict::Dcc::CcRequestType::kTermination);
    EXPECT_EQ(ro.requests[1].number, 1U);
    EXPECT_EQ(ro.requests[1].session_id, initial.session_id);
    EXPECT_EQ(ro.requests[1].resource, first.resource);
    EXPECT_EQ(ro.requests[1].used_s, std::optional<std::uint32_t>(42));
    EXPECT_FALSE(ro.requests[1].requested_s.has_value());
    EXPECT_EQ(gateway.calls(), 0U);
}

TEST_F(ImsGwf, NoUnitsMeansForbidden) {
    ro.answers.push_back(FakeRo::refused(dict::ResultCode::kDiameterCreditLimitReached));
    gateway.request(parse(*invite()));
    EXPECT_EQ(code(*forwarded()), 403) << "TS 32.260 5.3.2.3.2 A";
    EXPECT_TRUE(sent.empty()) << "the INVITE does not go on";
    EXPECT_EQ(ro.requests.size(), 1U) << "a refused CCR-I ends the session: no CCR-T";
    EXPECT_EQ(gateway.counts().refused, 1U);
    EXPECT_EQ(gateway.calls(), 0U);
}

TEST_F(ImsGwf, NotApplicableLetsTheCallGoOnUncharged) {
    ro.answers.push_back(FakeRo::refused(4011));
    gateway.request(parse(*invite()));
    const auto on = forwarded();
    EXPECT_EQ(on->method(), resip::INVITE);
    EXPECT_EQ(on->header(resip::h_RecordRoutes).size(), 2U) << "not record-routed: not charged";
    EXPECT_EQ(gateway.calls(), 0U);
    EXPECT_EQ(gateway.counts().uncharged, 1U);
}

TEST_F(ImsGwf, WithoutTheChfOrAnImsiTheCallIsRefusedByDefault) {
    ro.answers.push_back(std::nullopt);
    gateway.request(parse(*invite()));
    EXPECT_EQ(code(*forwarded()), 403) << "RFC 4006 failure handling TERMINATE";
    hss.imsi.reset();
    gateway.request(parse(*invite()));
    EXPECT_EQ(code(*forwarded()), 403);
    EXPECT_EQ(ro.requests.size(), 1U) << "no CCR without an IMSI";
}

TEST_F(ImsGwf, TheTerminatingSideIsNotChargedUnlessConfigured) {
    gateway.request(parse(*invite("term")));
    EXPECT_EQ(next()->method(), resip::INVITE) << "no 100 Trying of its own: nothing to wait for";
    EXPECT_TRUE(ro.requests.empty());
}

TEST_F(ImsGwf, TheRulesForCallsFollowTheSettings) {
    gateway.set({.rating_group = 3, .requested_seconds = 60, .charge_terminating = true});
    gateway.request(parse(*invite("term")));
    EXPECT_EQ(code(*next()), 100) << "it is charged now";
    ASSERT_EQ(ro.requests.size(), 1U);
    EXPECT_EQ(ro.requests[0].rating_group, 3U);
    EXPECT_EQ(ro.requests[0].requested_s, 60U);
    EXPECT_TRUE(ro.requests[0].session_id.starts_with("gwf.ims.test;")) << "this one stays";
}

TEST_F(ImsGwf, QuotaIsRenewedBeforeItRunsOut) {
    ro.answers = {FakeRo::granted(60), FakeRo::granted(60), FakeRo::granted(60)};
    answered_call();
    tick_at(54s);
    EXPECT_EQ(ro.requests.size(), 1U);
    tick_at(55s);
    ASSERT_EQ(ro.requests.size(), 2U) << "5 s before the 60 s are used";
    EXPECT_EQ(ro.requests[1].type, dict::Dcc::CcRequestType::kUpdate);
    EXPECT_EQ(ro.requests[1].used_s, std::optional<std::uint32_t>(55));
    EXPECT_EQ(ro.requests[1].requested_s, std::optional<std::uint32_t>(300));
    tick_at(109s);
    EXPECT_EQ(ro.requests.size(), 2U);
    tick_at(110s);
    ASSERT_EQ(ro.requests.size(), 3U);
    EXPECT_EQ(ro.requests[2].used_s, std::optional<std::uint32_t>(55)) << "since the last report";
    EXPECT_EQ(ro.requests[2].number, 2U);
    EXPECT_TRUE(sent.empty()) << "the call goes on";
}

// ADR-0955, RFC 8506 8.33: units that are valid for a shorter time than they last.
TEST_F(ImsGwf, UnitsAreRenewedBeforeTheirValidityEnds) {
    auto valid_for_20 = FakeRo::granted(300);
    valid_for_20.validity_s = 20;
    ro.answers = {valid_for_20, valid_for_20, FakeRo::granted(300)};
    answered_call();
    tick_at(14s);
    EXPECT_EQ(ro.requests.size(), 1U);
    tick_at(15s);
    ASSERT_EQ(ro.requests.size(), 2U);
    EXPECT_EQ(ro.requests[1].used_s, std::optional<std::uint32_t>(15));
    tick_at(30s);
    ASSERT_EQ(ro.requests.size(), 3U);
    tick_at(120s);
    EXPECT_EQ(ro.requests.size(), 3U) << "the last grant came without a validity";
}

TEST_F(ImsGwf, ARefusedUpdateReleasesTheCallWhenItsUnitsAreUsed) {
    ro.answers = {FakeRo::granted(60),
                  FakeRo::refused(dict::ResultCode::kDiameterCreditLimitReached),
                  FakeRo::granted(0)};
    answered_call();
    tick_at(55s);
    ASSERT_EQ(ro.requests.size(), 2U);
    tick_at(59s);
    EXPECT_TRUE(sent.empty()) << "the 5 s left of the grant are still the caller's";
    tick_at(60s);
    ASSERT_EQ(sent.size(), 2U) << "TS 32.260 5.3.2.3.2 B: a BYE to each party";
    for (int i = 0; i < 2; ++i) {
        const auto bye = next();
        EXPECT_EQ(bye->method(), resip::BYE);
        ASSERT_TRUE(bye->exists(resip::h_Reasons));
        EXPECT_EQ(bye->header(resip::h_Reasons).front().param(resip::p_cause), 403U);
    }
    ASSERT_EQ(ro.requests.size(), 3U);
    EXPECT_EQ(ro.requests[2].type, dict::Dcc::CcRequestType::kTermination);
    EXPECT_EQ(ro.requests[2].used_s, std::optional<std::uint32_t>(5));
    EXPECT_EQ(gateway.counts().released, 1U);
    EXPECT_EQ(gateway.calls(), 0U);
}

TEST_F(ImsGwf, FinalUnitsAreUsedUpWithoutAnotherUpdate) {
    ro.answers = {FakeRo::granted(30, /*last=*/true)};
    answered_call();
    tick_at(29s);
    EXPECT_EQ(ro.requests.size(), 1U) << "Final-Unit-Indication: no CCR-U";
    tick_at(30s);
    EXPECT_EQ(sent.size(), 2U);
    EXPECT_EQ(ro.requests.back().type, dict::Dcc::CcRequestType::kTermination);
    EXPECT_EQ(ro.requests.back().used_s, std::optional<std::uint32_t>(30));
}

TEST_F(ImsGwf, AFailedSetUpEndsTheChargingSession) {
    gateway.request(parse(*invite()));
    const auto on = forwarded();
    answer(*on, 486);
    EXPECT_EQ(code(*next()), 486);
    ASSERT_EQ(ro.requests.size(), 2U);
    EXPECT_EQ(ro.requests[1].type, dict::Dcc::CcRequestType::kTermination);
    EXPECT_EQ(ro.requests[1].used_s, std::optional<std::uint32_t>(0));
    EXPECT_EQ(gateway.calls(), 0U);
}

// ---- The Ro messages ----------------------------------------------------------------------------

TEST(ImsGwfRo, ACreditControlRequestCarriesTheImsInformationOfAnAs) {
    const imsgwf::Peer self{.origin_host = "gwf.ims.test",
                            .origin_realm = "ims.test",
                            .destination_realm = "chf.test",
                            .host_ipv4 = 0x7f000001};
    const imsgwf::ChargingRequest r{.session_id = "gwf.ims.test;1",
                                    .type = dict::Dcc::CcRequestType::kInitial,
                                    .number = 0,
                                    .imsi = kImsi,
                                    .served_user = kAlice,
                                    .originating = true,
                                    .calling_party = kAlice,
                                    .called_party = kBob,
                                    .icid = "icid-1",
                                    .rating_group = 2,
                                    .requested_s = 300,
                                    .used_s = std::nullopt};
    const auto bytes = imsgwf::encode(imsgwf::credit_control(self, r, 7, 7));
    const auto back = imsgwf::decode(bytes);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->header.command_code, dict::Command::kCreditControl);
    EXPECT_EQ(back->header.application_id, dict::Dcc::kApplicationId);
    EXPECT_EQ(back->header.hop_by_hop_id, 7U);
    const auto find = [](const std::vector<diameter_core::Avp>& avps, std::uint32_t c) {
        for (const auto& a : avps) {
            if (a.code == c) {
                return &a;
            }
        }
        return static_cast<const diameter_core::Avp*>(nullptr);
    };
    ASSERT_NE(find(back->avps, dict::Dcc::kServiceContextId), nullptr);
    EXPECT_EQ(
        diameter_core::decode_octet_string(find(back->avps, dict::Dcc::kServiceContextId)->data),
        "32260@3gpp.org");
    int subscriptions = 0;
    for (const auto& a : back->avps) {
        subscriptions += a.code == dict::Dcc::kSubscriptionId ? 1 : 0;
    }
    EXPECT_EQ(subscriptions, 2) << "the IMSI for the CHF's account and the served SIP URI";
    const auto* info = find(back->avps, dict::Ro::kServiceInformation);
    ASSERT_NE(info, nullptr);
    const auto ims_avps = diameter_core::decode_avps(info->data);
    ASSERT_TRUE(ims_avps.has_value());
    const auto ims = diameter_core::decode_avps(find(*ims_avps, dict::Ro::kImsInformation)->data);
    ASSERT_TRUE(ims.has_value());
    EXPECT_EQ(diameter_core::decode_integer32(find(*ims, dict::Ro::kNodeFunctionality)->data),
              std::optional<std::int32_t>(6))
        << "AS: TS 32.299 7.2.113 has no IMS-GWF value (user decision, ADR-0841)";
    EXPECT_EQ(diameter_core::decode_integer32(find(*ims, dict::Ro::kRoleOfNode)->data),
              std::optional<std::int32_t>(0));
    EXPECT_EQ(find(*ims, dict::Ro::kNodeFunctionality)->vendor_id, 10415U);
}

TEST(ImsGwfRo, AnAnswerIsReadForItsRatingGroup) {
    imsgwf::Message cca;
    cca.header.command_code = dict::Command::kCreditControl;
    const auto avp = [](std::uint32_t c, std::vector<std::uint8_t> d) {
        return diameter_core::Avp{.code = c, .flags = 0x40, .vendor_id = 0, .data = std::move(d)};
    };
    const auto group = [](std::vector<diameter_core::Avp> children) {
        std::vector<std::uint8_t> out;
        for (const auto& c : children) {
            diameter_core::encode_avp(out, c);
        }
        return out;
    };
    cca.avps = {
        avp(dict::Avp::kResultCode, diameter_core::encode_unsigned32(2001)),
        avp(dict::Dcc::kMultipleServicesCreditControl,
            group({avp(dict::Dcc::kRatingGroup, diameter_core::encode_unsigned32(9)),
                   avp(dict::Avp::kResultCode, diameter_core::encode_unsigned32(4012))})),
        avp(dict::Dcc::kMultipleServicesCreditControl,
            group({avp(dict::Dcc::kRatingGroup, diameter_core::encode_unsigned32(2)),
                   avp(dict::Avp::kResultCode, diameter_core::encode_unsigned32(2001)),
                   avp(dict::Dcc::kGrantedServiceUnit,
                       group({avp(dict::Dcc::kCcTime, diameter_core::encode_unsigned32(300))})),
                   avp(dict::Dcc::kValidityTime, diameter_core::encode_unsigned32(900)),
                   avp(dict::Dcc::kFinalUnitIndication, {})}))};
    const auto a = imsgwf::charging_answer(*imsgwf::decode(imsgwf::encode(cca)), 2);
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(a->result, 2001);
    EXPECT_EQ(a->unit_result, 2001) << "the other rating group's 4012 is not this call's";
    EXPECT_EQ(a->granted_s, std::optional<std::uint32_t>(300));
    EXPECT_EQ(a->validity_s, 900U);
    EXPECT_TRUE(a->final_units);
}

// ADR-0904, N45 (TS 32.260 table 6.4.2.2.1, TS32291_Nchf_ConvergedCharging.yaml).
TEST(ImsGwfNchf, ARequestCarriesTheImsChargingInformation) {
    imsgwf::ChargingRequest call{.session_id = "gw;1",
                                 .call_id = "abc@ims.test",
                                 .type = dict::Dcc::CcRequestType::kUpdate,
                                 .number = 3,
                                 .imsi = kImsi,
                                 .served_user = kBob,
                                 .originating = false,
                                 .calling_party = kAlice,
                                 .called_party = kBob,
                                 .icid = "icid-1",
                                 .rating_group = 12,
                                 .requested_s = 300,
                                 .used_s = 55};
    const auto body = imsgwf::charging_data_request(call, "gw-1", "2026-12-26T10:00:00Z");
    EXPECT_EQ(body.at("subscriberIdentifier"), std::string("imsi-") + kImsi);
    EXPECT_EQ(body.at("invocationSequenceNumber"), 3);
    EXPECT_EQ(body.at("nfConsumerIdentification").at("nodeFunctionality"), "IMS_Node");
    const auto& usage = body.at("multipleUnitUsage").at(0);
    EXPECT_EQ(usage.at("ratingGroup"), 12);
    EXPECT_EQ(usage.at("requestedUnit").at("time"), 300);
    EXPECT_EQ(usage.at("usedUnitContainer").at(0).at("time"), 55);
    const auto& ims = body.at("iMSChargingInformation");
    EXPECT_EQ(ims.at("iMSNodeFunctionality"), "IMS_GWF");
    EXPECT_EQ(ims.at("roleOfNode"), "TERMINATING");
    EXPECT_EQ(ims.at("userSessionID"), "abc@ims.test");
    EXPECT_EQ(ims.at("userInformation").at("servedGPSI"), "msisdn-15550100");
    EXPECT_EQ(ims.at("callingPartyAddresses").at(0), kAlice);
    EXPECT_EQ(ims.at("imsChargingIdentifier"), "icid-1");
}

TEST(ImsGwfNchf, AnAnswerIsReadForItsRatingGroup) {
    const auto answer = [](const std::string& groups) {
        return R"({"invocationTimeStamp":"2026-12-26T10:00:00Z","invocationSequenceNumber":0,)"
               R"("multipleUnitInformation":[)" +
               groups + "]}";
    };
    const auto last = imsgwf::read_charging_data_response(
        answer(R"({"ratingGroup":9,"resultCode":"QUOTA_LIMIT_REACHED"},)"
               R"({"ratingGroup":12,"grantedUnit":{"time":300},"validityTime":900,)"
               R"("finalUnitIndication":{"finalUnitAction":"TERMINATE"}})"),
        12);
    ASSERT_TRUE(last.has_value());
    EXPECT_EQ(last->granted_s, std::optional<std::uint32_t>(300));
    EXPECT_EQ(last->unit_result, 0);
    EXPECT_EQ(last->validity_s, 900U);
    EXPECT_TRUE(last->final_units);
    const auto refused = [&](const char* code) {
        return imsgwf::read_charging_data_response(
                   answer(R"({"ratingGroup":12,"resultCode":")" + std::string(code) + "\"}"), 12)
            ->unit_result;
    };
    EXPECT_EQ(refused("QUOTA_LIMIT_REACHED"), 4012);
    EXPECT_EQ(refused("QUOTA_MANAGEMENT_NOT_APPLICABLE"), 4011) << "the call goes on uncharged";
    EXPECT_EQ(refused("END_USER_SERVICE_DENIED"), 4010);
    EXPECT_EQ(refused("RATING_FAILED"), 5012);
    EXPECT_FALSE(imsgwf::read_charging_data_response("{}", 12).has_value());
}

TEST(ImsGwfIdentities, TheImsiOfPrivateIdentities) {
    EXPECT_EQ(
        imsgwf::imsi_in(R"({"privateIdentities":[{"privateIdentity":"a@ims.test",)"
                        R"("privateIdentityType":"IMPI"},{"privateIdentity":"999700000000101",)"
                        R"("privateIdentityType":"IMSI"}]})"),
        std::optional<std::string>(kImsi));
    EXPECT_EQ(imsgwf::imsi_in(R"({"privateIdentities":[{"privateIdentity":"a@ims.test",)"
                              R"("privateIdentityType":"IMPI"}]})"),
              std::nullopt);
    EXPECT_EQ(imsgwf::imsi_in("not json"), std::nullopt);
}

} // namespace
