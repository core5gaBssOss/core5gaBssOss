// ADR-0844: the SMSC's SC and SMS-GMSC logic against the clauses it implements -- TS 23.040
// 9.2.2.1 / 9.2.2.2 / 9.2.3.x (SMS-SUBMIT in, SMS-DELIVER out), TS 29.579 table 6.1.7.3-1 (MO
// refusals), TS 24.011 7.3 / 8.2 (the RP layer of the report and the MT RP-DATA), TS 23.540 5.1.5 /
// 5.1.8 (what an unsuccessful delivery leads to). Pure functions; the PostgreSQL queue and the SBI
// calls are covered by tests/integration/test_smsc_e2e.cpp.

#include <chrono>

#include "gmsc.hpp"
#include "sc.hpp"
#include "sms_core/sms.hpp"
#include "store.hpp"
#include "text.hpp"
#include "tpdu.hpp"

#include <gtest/gtest.h>

namespace {

using smsc::Bytes;

// The widely published SMS-SUBMIT example: TP-MR 0, TP-DA "46708251358", TP-VPF relative
// TP-VP 0xAA (4 days), TP-UD "hellohello" (GSM 7 bit, TP-UDL 10).
const Bytes kSubmit = {0x11, 0x00, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00, 0x00,
                       0xAA, 0x0A, 0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};
const Bytes kUserData = {0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};

Bytes mo_payload(const Bytes& tpdu, sms_core::RpMti mti = sms_core::RpMti::DataMsToNetwork) {
    sms_core::RpMessage rp;
    rp.mti = mti;
    rp.message_reference = 0x2A;
    rp.destination_address = {0x91, 0x99, 0x79, 0x00, 0x00, 0x00, 0xF0};
    rp.user_data = tpdu;
    sms_core::CpMessage cp;
    cp.ti_value = 3;
    cp.rpdu = sms_core::encode_rp(rp);
    return sms_core::encode_cp(cp);
}

} // namespace

TEST(SmscTpdu, DecodesTheSubmitFields) {
    const auto s = smsc::decode_submit(kSubmit);
    ASSERT_TRUE(s.has_value()) << s.error();
    EXPECT_EQ(s->validity_format, 0b10);
    EXPECT_FALSE(s->status_report_request);
    EXPECT_FALSE(s->user_data_header);
    EXPECT_EQ(s->message_reference, 0);
    EXPECT_EQ(s->destination_digits, "46708251358");
    EXPECT_EQ(s->destination_toa, 0x91);
    EXPECT_EQ(s->validity_period, (Bytes{0xAA}));
    EXPECT_EQ(s->user_data_length, 10);
    EXPECT_EQ(s->user_data, kUserData);
}

TEST(SmscTpdu, RelativeValidityFollowsTs23040Clause9_2_3_12_1) {
    smsc::Submit s;
    s.validity_format = 0b10;
    using std::chrono::hours;
    using std::chrono::minutes;
    const auto vp = [&](std::uint8_t v) {
        s.validity_period = {v};
        return smsc::relative_validity(s).value();
    };
    EXPECT_EQ(vp(0), minutes(5));
    EXPECT_EQ(vp(143), hours(12));
    EXPECT_EQ(vp(144), hours(12) + minutes(30));
    EXPECT_EQ(vp(167), hours(24));
    EXPECT_EQ(vp(168), hours(48));
    EXPECT_EQ(vp(0xAA), hours(24 * 4));
    EXPECT_EQ(vp(197), hours(24 * 7 * 5));
    s.validity_format = 0b11; // absolute: the SC's default applies
    EXPECT_FALSE(smsc::relative_validity(s).has_value());
}

TEST(SmscTpdu, RefusesTruncatedAndNonSubmitTpdus) {
    EXPECT_FALSE(smsc::decode_submit(Bytes{0x11}).has_value());
    EXPECT_FALSE(smsc::decode_submit(Bytes(kSubmit.begin(), kSubmit.begin() + 12)).has_value());
    Bytes deliver = kSubmit;
    deliver[0] = 0x04;
    EXPECT_FALSE(smsc::decode_submit(deliver).has_value());
}

TEST(SmscTpdu, DeliverLayoutIsTs23040Clause9_2_2_1) {
    smsc::DeliverFields d;
    d.originator_digits = "46708251358";
    d.protocol_identifier = 0x00;
    d.data_coding_scheme = 0x00;
    d.scts = {0x62, 0x01, 0x41, 0x21, 0x43, 0x65, 0x00};
    d.user_data_length = 10;
    d.user_data = kUserData;
    // The SMS-DELIVER of tests/integration/test_li_smsf_e2e.cpp: TP-MMS 1, TP-OA, TP-PID, TP-DCS,
    // TP-SCTS, TP-UDL, TP-UD.
    const Bytes expected = {0x04, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00,
                            0x00, 0x62, 0x01, 0x41, 0x21, 0x43, 0x65, 0x00, 0x0A, 0xE8,
                            0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};
    EXPECT_EQ(smsc::encode_deliver(d), expected);
    d.more_messages_to_send = true;
    d.status_report_indication = true;
    d.user_data_header = true;
    d.reply_path = true;
    EXPECT_EQ(smsc::encode_deliver(d)[0], 0xE0); // TP-RP, TP-UDHI, TP-SRI set; TP-MMS 0
}

TEST(SmscMo, ASubmitIsQueuedAsADeliverFromTheSender) {
    const auto mo = smsc::parse_mo(mo_payload(kSubmit));
    ASSERT_TRUE(mo.has_value()) << mo.error().detail;
    EXPECT_EQ(mo->rp_message_reference, 0x2A);
    const auto now = std::chrono::system_clock::now();
    const auto q =
        smsc::queued_message(*mo, "imsi-999700000000001", "msisdn-491701234567", now, {});
    EXPECT_EQ(q.recipient_gpsi, "msisdn-46708251358");
    EXPECT_EQ(q.originator_gpsi, "msisdn-491701234567");
    EXPECT_EQ(q.expires_at - now, std::chrono::hours(24 * 4)) << "TP-VP 0xAA";
    const auto mt = sms_core::decode_mt_tpdu(q.deliver_tpdu);
    ASSERT_TRUE(mt.has_value()) << mt.error();
    ASSERT_TRUE(mt->originating.has_value());
    EXPECT_EQ(mt->originating->digits, "491701234567");
    EXPECT_EQ(mt->originating->type_of_address, 0x91);
    EXPECT_EQ(Bytes(q.deliver_tpdu.end() - 10, q.deliver_tpdu.end()),
              (Bytes{0x0A, 0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37}));
}

TEST(SmscMo, ValidityIsCappedByTheSc) {
    const auto mo = smsc::parse_mo(mo_payload(kSubmit));
    ASSERT_TRUE(mo.has_value());
    const auto now = std::chrono::system_clock::now();
    smsc::ValidityPolicy p;
    p.max_validity = std::chrono::hours(1);
    EXPECT_EQ(smsc::queued_message(*mo, "s", "msisdn-1", now, p).expires_at - now,
              std::chrono::hours(1));
}

TEST(SmscMo, TheReportIsRpAckWithSubmitReportInTheReplyDirection) {
    const auto mo = smsc::parse_mo(mo_payload(kSubmit));
    ASSERT_TRUE(mo.has_value());
    const auto report = smsc::submit_report(*mo, std::chrono::system_clock::now());
    const auto cp = sms_core::decode_cp(report);
    ASSERT_TRUE(cp.has_value());
    EXPECT_EQ(cp->type, sms_core::CpMessageType::Data);
    EXPECT_TRUE(cp->ti_flag) << "reply to the UE's TI";
    EXPECT_EQ(cp->ti_value, 3);
    const auto rp = sms_core::decode_rp(cp->rpdu);
    ASSERT_TRUE(rp.has_value());
    EXPECT_EQ(rp->mti, sms_core::RpMti::AckNetworkToMs);
    EXPECT_EQ(rp->message_reference, 0x2A);
    ASSERT_TRUE(rp->user_data.has_value());
    EXPECT_EQ(sms_core::classify_tpdu((*rp->user_data)[0], sms_core::Direction::ScToMs),
              sms_core::TpduType::SubmitReport);
}

TEST(SmscMo, RefusalsAreTs29579Table6_1_7_3_1) {
    const auto cause = [](const Bytes& payload) {
        const auto r = smsc::parse_mo(payload);
        return r ? std::string("accepted")
                 : std::to_string(r.error().status) + " " + r.error().cause;
    };
    EXPECT_EQ(cause({}), "400 SMS_PAYLOAD_MISSING");
    EXPECT_EQ(cause({0x01}), "400 SMS_PAYLOAD_ERROR");
    sms_core::CpMessage ack;
    ack.type = sms_core::CpMessageType::Ack;
    EXPECT_EQ(cause(sms_core::encode_cp(ack)), "400 SMS_PAYLOAD_ERROR");
    EXPECT_EQ(cause(mo_payload(kSubmit, sms_core::RpMti::DataNetworkToMs)),
              "400 SMS_PAYLOAD_ERROR");
    // SMS-COMMAND (TP-MTI 10): not supported by this SC.
    EXPECT_EQ(cause(mo_payload(Bytes{0x02, 0x00, 0x00, 0x00, 0x00, 0x04, 0x91, 0x21, 0x43, 0x00})),
              "403 FACILITY_NOT_SUPPORTED");
    // TP-DA national number (TON 010): no conversion configured.
    Bytes national = kSubmit;
    national[3] = 0xA1;
    EXPECT_EQ(cause(mo_payload(national)), "403 INVALID_SME_ADDRESS");
    EXPECT_EQ(cause(mo_payload(Bytes(kSubmit.begin(), kSubmit.begin() + 12))),
              "400 SMS_PAYLOAD_ERROR");
    EXPECT_EQ(cause(mo_payload(kSubmit)), "accepted");
}

TEST(SmscMo, MsisdnDigitsOnlyFromAnMsisdnGpsi) {
    EXPECT_EQ(smsc::msisdn_digits("msisdn-491701234567"), "491701234567");
    EXPECT_FALSE(smsc::msisdn_digits("extid-user@example.com").has_value());
    EXPECT_FALSE(smsc::msisdn_digits("msisdn-").has_value());
    EXPECT_FALSE(smsc::msisdn_digits("msisdn-12a").has_value());
}

TEST(SmscGmsc, MtPayloadIsCpDataWithRpDataFromTheSc) {
    smsc::ClaimedMessage m;
    m.id = 0x1234;
    m.deliver_tpdu = {0x04, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00, 0x00};
    const auto payload = smsc::mt_payload(m, "99970000000");
    const auto cp = sms_core::decode_cp(payload);
    ASSERT_TRUE(cp.has_value());
    EXPECT_EQ(cp->type, sms_core::CpMessageType::Data);
    EXPECT_FALSE(cp->ti_flag);
    const auto rp = sms_core::decode_rp(cp->rpdu);
    ASSERT_TRUE(rp.has_value());
    EXPECT_EQ(rp->mti, sms_core::RpMti::DataNetworkToMs);
    EXPECT_EQ(rp->message_reference, 0x34);
    EXPECT_EQ(rp->originator_address, (Bytes{0x91, 0x99, 0x79, 0x00, 0x00, 0x00, 0xF0}));
    EXPECT_TRUE(rp->destination_address.empty());
    ASSERT_TRUE(rp->user_data.has_value());
    EXPECT_EQ((*rp->user_data)[0] & 0x04, 0x04) << "TP-MMS 1: nothing else waiting";
    m.more_waiting = true;
    const auto more = sms_core::decode_rp(sms_core::decode_cp(smsc::mt_payload(m, "1"))->rpdu);
    EXPECT_EQ((*more->user_data)[0] & 0x04, 0x00) << "TP-MMS 0: more messages waiting";
}

TEST(SmscGmsc, RoutingAndMtErrorsDecideWhatHappensNext) {
    using smsc::Verdict;
    EXPECT_EQ(smsc::classify_routing_error(404, "USER_NOT_FOUND").verdict, Verdict::UnknownUser);
    EXPECT_EQ(smsc::classify_routing_error(404, "CONTEXT_NOT_FOUND").verdict, Verdict::Absent);
    EXPECT_EQ(smsc::classify_routing_error(503, "").verdict, Verdict::TryAgainLater);
    EXPECT_EQ(smsc::classify_mt_error(404, "CONTEXT_NOT_FOUND").verdict, Verdict::Absent);
    EXPECT_EQ(smsc::classify_mt_error(504, "").verdict, Verdict::Absent);
    EXPECT_EQ(smsc::classify_mt_error(403, "SERVICE_NOT_ALLOWED").verdict, Verdict::Rejected);
    EXPECT_EQ(smsc::classify_mt_error(503, "NF_CONGESTION").verdict, Verdict::TryAgainLater);
}

TEST(SmscGmsc, TheUesReportDecidesDelivery) {
    smsc::ClaimedMessage m;
    m.id = 7;
    const auto report = [&](sms_core::RpMti mti, std::uint8_t mr, std::optional<std::uint8_t> c) {
        sms_core::RpMessage rp;
        rp.mti = mti;
        rp.message_reference = mr;
        rp.cause = c;
        sms_core::CpMessage cp;
        cp.ti_flag = true;
        cp.rpdu = sms_core::encode_rp(rp);
        return smsc::classify_mt_report(sms_core::encode_cp(cp), smsc::mt_message_reference(m))
            .verdict;
    };
    using smsc::Verdict;
    EXPECT_EQ(report(sms_core::RpMti::AckMsToNetwork, 7, std::nullopt), Verdict::Delivered);
    EXPECT_EQ(report(sms_core::RpMti::ErrorMsToNetwork, 7, 22), Verdict::MemoryFull);
    EXPECT_EQ(report(sms_core::RpMti::ErrorMsToNetwork, 7, 111), Verdict::Rejected);
    EXPECT_EQ(report(sms_core::RpMti::AckMsToNetwork, 8, std::nullopt), Verdict::TryAgainLater)
        << "another RP-MR";
    EXPECT_EQ(smsc::classify_mt_report(Bytes{0x01}, 7).verdict, Verdict::TryAgainLater);
}

TEST(SmscStore, HexRoundTrip) {
    const Bytes b = {0x00, 0x0A, 0xFF, 0x91};
    EXPECT_EQ(smsc::to_hex(b), "000aff91");
    EXPECT_EQ(smsc::from_hex("000AFF91"), b);
    EXPECT_THROW(smsc::from_hex("0"), std::invalid_argument);
    EXPECT_THROW(smsc::from_hex("zz"), std::invalid_argument);
}

// ADR-1011: TS 23.038 6.1.2.1.1 packing, and UCS2 as phones also send it.
TEST(SmscText, IsPackedAndReadBack) {
    const auto hello = smsc::encode_text("hellohello");
    ASSERT_TRUE(hello.has_value());
    EXPECT_EQ(hello->septets, 10);
    EXPECT_EQ(hello->user_data, kUserData);
    std::string all = "@$_\n";
    for (char c = ' '; c < 'z'; ++c) {
        if (std::string("[\\]^`").find(c) == std::string::npos) {
            all += c;
        }
    }
    const auto packed = smsc::encode_text(all);
    ASSERT_TRUE(packed.has_value());
    smsc::Submit submit;
    submit.user_data_length = packed->septets;
    submit.user_data = packed->user_data;
    EXPECT_EQ(smsc::read_text(submit), all);
    submit.data_coding_scheme = 0x08;
    submit.user_data = {0x00, '1', 0x20, 0xAC};
    EXPECT_EQ(smsc::read_text(submit), "1?");
    submit.user_data_header = true;
    EXPECT_FALSE(smsc::read_text(submit).has_value());
    EXPECT_FALSE(smsc::encode_text("").has_value());
    EXPECT_FALSE(smsc::encode_text("{").has_value());
    EXPECT_FALSE(smsc::encode_text(std::string(161, 'a')).has_value());
}
