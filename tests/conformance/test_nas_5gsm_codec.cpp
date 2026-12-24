// Unit tests for nfs/smf/src/nas_5gsm_codec.{hpp,cpp} -- see that header's own comment for the
// byte-layout citations. Verified end-to-end against a real nr-ue (docs/DECISIONS.md ADR-0038:
// the real UE decoded and accepted an Accept built by this exact codec, "PDU Session
// establishment is successful"); these tests lock that already-verified behavior down
// deterministically.

#include "nas_5gsm_codec.hpp"

#include <gtest/gtest.h>

TEST(NasFiveGsmCodec, DecodeEstablishmentRequestExtractsPduSessionIdAndPti) {
    const std::vector<std::uint8_t> p = {
        0x2e, // EPD: SESSION_MANAGEMENT_MESSAGES
        0x01, // pduSessionId
        0x07, // pti
        0xc1, // PDU_SESSION_ESTABLISHMENT_REQUEST
        0x00,
        0x00, // integrityProtectionMaximumDataRate (ignored by this decoder)
    };
    const auto info = smf::nas5gsm::decode_establishment_request(p);
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->pdu_session_id, 1);
    EXPECT_EQ(info->pti, 7);
}

TEST(NasFiveGsmCodec, DecodeEstablishmentRequestRejectsWrongMessageType) {
    const std::vector<std::uint8_t> p = {0x2e, 0x01, 0x07, 0xc2}; // C2 = Accept, not Request
    EXPECT_FALSE(smf::nas5gsm::decode_establishment_request(p).has_value());
}

TEST(NasFiveGsmCodec, DecodeEstablishmentRequestRejectsWrongEpd) {
    const std::vector<std::uint8_t> p = {0x7e, 0x01, 0x07, 0xc1}; // 0x7e = 5GMM, not 5GSM
    EXPECT_FALSE(smf::nas5gsm::decode_establishment_request(p).has_value());
}

TEST(NasFiveGsmCodec, DecodeEstablishmentRequestRejectsTooShort) {
    const std::vector<std::uint8_t> p = {0x2e, 0x01, 0x07};
    EXPECT_FALSE(smf::nas5gsm::decode_establishment_request(p).has_value());
}

TEST(NasFiveGsmCodec, EncodeEstablishmentAcceptHasCorrectHeaderAndMandatoryIes) {
    const auto out = smf::nas5gsm::encode_establishment_accept(
        /*pdu_session_id=*/1,
        /*pti=*/7,
        /*session_ambr_uplink=*/"1 Gbps",
        /*session_ambr_downlink=*/"1 Gbps",
        /*qfi=*/9);

    // header(4) + sscMode|pduSessionType(1) + qosRules(2-byte len + 6-byte rule = 8) +
    // sessionAmbr(1-byte len + 6-byte value = 7) = 4+1+8+7 = 20
    ASSERT_EQ(out.size(), 20u);
    EXPECT_EQ(out[0], 0x2e); // EPD: SESSION_MANAGEMENT_MESSAGES
    EXPECT_EQ(out[1], 0x01); // pduSessionId
    EXPECT_EQ(out[2], 0x07); // pti
    EXPECT_EQ(out[3], 0xc2); // PDU_SESSION_ESTABLISHMENT_ACCEPT
    EXPECT_EQ(out[4], 0x11); // sscMode=1 (high nibble) | pduSessionType=IPV4=1 (low nibble)

    // authorizedQoSRules: 2-byte length = 6, then ruleId(1)+ruleLen(2)=3+content(3).
    EXPECT_EQ(out[5], 0x00);
    EXPECT_EQ(out[6], 0x06);
    EXPECT_EQ(out[7], 0x01); // QoS rule identifier
    EXPECT_EQ(out[8], 0x00);
    EXPECT_EQ(out[9], 0x03);  // QoS rule length = 3
    EXPECT_EQ(out[10], 0x30); // opcode=001(create) | DQR=1 | numPacketFilters=0000
    EXPECT_EQ(out[11], 0x01); // precedence
    EXPECT_EQ(out[12], 0x09); // QFI = 9

    // sessionAmbr: 1-byte length = 6, then unit/value for downlink then uplink.
    EXPECT_EQ(out[13], 0x06);
    EXPECT_EQ(out[14], 0x0B); // MULT_1Gbps (downlink unit)
    EXPECT_EQ(out[15], 0x00);
    EXPECT_EQ(out[16], 0x01); // downlink value = 1
    EXPECT_EQ(out[17], 0x0B); // MULT_1Gbps (uplink unit)
    EXPECT_EQ(out[18], 0x00);
    EXPECT_EQ(out[19], 0x01); // uplink value = 1
}

TEST(NasFiveGsmCodec, EncodeEstablishmentAcceptQfiIsMaskedTo6Bits) {
    const auto out = smf::nas5gsm::encode_establishment_accept(1,
                                                               1,
                                                               "1 Mbps",
                                                               "1 Mbps",
                                                               /*qfi=*/0xFF);
    EXPECT_EQ(out[12] & 0xC0, 0);    // top 2 bits (spare + segregation) must be zero
    EXPECT_EQ(out[12] & 0x3F, 0x3F); // QFI truncated to its 6 bits
}

TEST(NasFiveGsmCodec, EncodeEstablishmentAcceptFallsBackOnUnparseableBitRate) {
    const auto out =
        smf::nas5gsm::encode_establishment_accept(1, 1, "not-a-bitrate", "not-a-bitrate", 1);
    // Falls back to the disclosed default (1 Mbps) rather than encoding garbage.
    EXPECT_EQ(out[14], 0x06); // MULT_1Mbps
    EXPECT_EQ(out[15], 0x00);
    EXPECT_EQ(out[16], 0x01);
}

// ADR-0745 phase 1: the voice QoS rule and QoS flow of an IMS PDU session. Expected bytes worked
// out by hand from TS 24.501 V19.8.0 9.11.4.13 (Figure 9.11.4.13.2, Table 9.11.4.13.1) and
// 9.11.4.12, not from the encoder.
TEST(Nas5gsmVoiceQos, VoiceRuleFromTheFlowDescriptionHasProtocolAndRemotePortComponents) {
    smf::nas5gsm::QosRule rule;
    rule.id = 2;
    rule.precedence = 10;
    rule.qfi = 2;
    rule.direction = 3; // bidirectional
    rule.filters.push_back(
        *pfcp_core::parse_ip_filter_rule("permit out 17 from any 5004 to assigned"));
    const auto bytes = smf::nas5gsm::encode_qos_rule(rule);
    ASSERT_TRUE(bytes.has_value());
    const std::vector<std::uint8_t> expected = {
        0x02, // QoS rule identifier
        0x00,
        0x0A, // length of QoS rule
        0x21, // create new (001) | DQR 0 | one packet filter
        0x31, // bidirectional (11) | packet filter identifier 1
        0x05, // length of packet filter contents
        0x30,
        0x11, // protocol identifier: UDP
        0x50,
        0x13,
        0x8C,  // single remote port 5004
        0x0A,  // precedence 10
        0x02}; // segregation 0 | QFI 2
    EXPECT_EQ(*bytes, expected);
}

TEST(Nas5gsmVoiceQos, LocalPortRangeAndRemoteAddressWithMask) {
    smf::nas5gsm::QosRule rule;
    rule.id = 3;
    rule.precedence = 20;
    rule.qfi = 2;
    rule.direction = 2; // uplink only
    rule.filters.push_back(*pfcp_core::parse_ip_filter_rule(
        "permit out 17 from 192.0.2.0/24 to assigned 49152-65535"));
    const auto bytes = smf::nas5gsm::encode_qos_rule(rule);
    ASSERT_TRUE(bytes.has_value());
    const std::vector<std::uint8_t> contents = {
        0x10, 192, 0, 2, 0, 0xFF, 0xFF, 0xFF, 0x00, 0x30, 0x11, 0x41, 0xC0, 0x00, 0xFF, 0xFF};
    ASSERT_GE(bytes->size(), 6 + contents.size());
    EXPECT_EQ((*bytes)[4], 0x21); // uplink only (10) | identifier 1
    EXPECT_EQ((*bytes)[5], contents.size());
    EXPECT_TRUE(std::equal(contents.begin(), contents.end(), bytes->begin() + 6));
}

TEST(Nas5gsmVoiceQos, FiltersAUeQosRuleCannotExpressAreRefused) {
    smf::nas5gsm::QosRule rule;
    rule.id = 2;
    rule.qfi = 2;
    rule.filters.push_back(*pfcp_core::parse_ip_filter_rule(
        "permit out 17 from any 5004,6000 to assigned")); // two remote port components
    EXPECT_FALSE(smf::nas5gsm::encode_qos_rule(rule).has_value());
    rule.filters = {
        *pfcp_core::parse_ip_filter_rule("permit out 17 from any to 192.0.2.1")}; // not the UE
    EXPECT_FALSE(smf::nas5gsm::encode_qos_rule(rule).has_value());
}

TEST(Nas5gsmVoiceQos, GbrFlowDescriptionCarries5qiAndFlowBitRates) {
    smf::nas5gsm::QosFlowDescription d;
    d.qfi = 2;
    d.five_qi = 1;
    d.gfbr_ul_kbps = d.gfbr_dl_kbps = d.mfbr_ul_kbps = d.mfbr_dl_kbps = 128;
    const auto bytes = smf::nas5gsm::encode_qos_flow_description(d);
    ASSERT_TRUE(bytes.has_value());
    const std::vector<std::uint8_t> expected = {
        0x02,                          // QFI 2
        0x20,                          // create new QoS flow description
        0x45,                          // E = 1 | five parameters
        0x01, 0x01, 0x01,              // 5QI 1
        0x02, 0x03, 0x01, 0x00, 0x80,  // GFBR uplink 128 x 1 Kbps
        0x03, 0x03, 0x01, 0x00, 0x80,  // GFBR downlink
        0x04, 0x03, 0x01, 0x00, 0x80,  // MFBR uplink
        0x05, 0x03, 0x01, 0x00, 0x80}; // MFBR downlink
    EXPECT_EQ(*bytes, expected);
}

TEST(Nas5gsmVoiceQos, AcceptCarriesTheDefaultRuleThenTheVoiceRuleAndTheFlowDescriptions) {
    smf::nas5gsm::PduAddress addr;
    addr.pdu_session_type = 1; // IPv4
    addr.ipv4 = std::array<std::uint8_t, 4>{10, 45, 0, 7};
    const auto plain =
        smf::nas5gsm::encode_establishment_accept(5, 1, "1 Gbps", "1 Gbps", 9, addr, std::nullopt);
    smf::nas5gsm::QosRule rule;
    rule.id = 2;
    rule.precedence = 10;
    rule.qfi = 2;
    rule.filters.push_back(
        *pfcp_core::parse_ip_filter_rule("permit out 17 from any 5004 to assigned"));
    smf::nas5gsm::QosFlowDescription d;
    d.qfi = 2;
    d.five_qi = 1;
    const auto voice = smf::nas5gsm::encode_establishment_accept(
        5, 1, "1 Gbps", "1 Gbps", 9, addr, std::nullopt, {rule}, {d});
    ASSERT_TRUE(voice.has_value());
    const auto rule_bytes = *smf::nas5gsm::encode_qos_rule(rule);
    // Authorized QoS rules length grew by exactly the voice rule; the default rule is unchanged.
    const auto len = [](const std::vector<std::uint8_t>& m) { return (m[5] << 8) | m[6]; };
    EXPECT_EQ(len(*voice), len(plain) + static_cast<int>(rule_bytes.size()));
    EXPECT_TRUE(std::equal(plain.begin() + 7, plain.begin() + 7 + len(plain), voice->begin() + 7));
    EXPECT_TRUE(std::equal(rule_bytes.begin(), rule_bytes.end(), voice->begin() + 7 + len(plain)));
    // Everything after the rules (session AMBR, PDU address) is unchanged, then IEI 0x79 TLV-E.
    const auto after_plain = plain.begin() + 7 + len(plain);
    const auto after_voice = voice->begin() + 7 + len(*voice);
    const auto tail = static_cast<std::size_t>(plain.end() - after_plain);
    EXPECT_TRUE(std::equal(after_plain, plain.end(), after_voice));
    const auto ie = after_voice + static_cast<std::ptrdiff_t>(tail);
    ASSERT_LT(ie, voice->end());
    EXPECT_EQ(*ie, 0x79);
    const auto desc = *smf::nas5gsm::encode_qos_flow_description(d);
    EXPECT_EQ((ie[1] << 8) | ie[2], static_cast<int>(desc.size()));
    EXPECT_TRUE(std::equal(desc.begin(), desc.end(), ie + 3));
    EXPECT_EQ(ie + 3 + static_cast<std::ptrdiff_t>(desc.size()), voice->end());
}

// ADR-0881, TS 24.501 9.11.4.13: component 21H, sixteen address octets and one prefix length octet.
TEST(Nas5gsmVoiceQos, AnIpv6RemoteAddressGoesIntoTheRuleWithItsPrefixLength) {
    smf::nas5gsm::QosRule rule;
    rule.id = 3;
    rule.qfi = 2;
    rule.direction = 2;
    rule.filters.push_back(
        *pfcp_core::parse_ip_filter_rule("permit out 17 from 2001:db8:5::/48 to assigned"));
    const auto bytes = smf::nas5gsm::encode_qos_rule(rule);
    ASSERT_TRUE(bytes.has_value());
    const std::vector<std::uint8_t> contents = {0x21, 0x20, 0x01, 0x0d, 0xb8, 0, 5, 0,  0,    0,
                                                0,    0,    0,    0,    0,    0, 0, 48, 0x30, 0x11};
    ASSERT_GE(bytes->size(), 6 + contents.size());
    EXPECT_EQ((*bytes)[5], contents.size());
    EXPECT_TRUE(std::equal(contents.begin(), contents.end(), bytes->begin() + 6));
}
