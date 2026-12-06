// ADR-0745 phase 2: the network-requested PDU session modification that adds a call's voice QoS
// flow (TS 23.502 4.3.3.2). N1: TS 24.501 8.3.9 PDU SESSION MODIFICATION COMMAND, hand-derived
// bytes. N2: TS 38.413 9.3.4.3 PDU Session Resource Modify Request Transfer, reference bytes from
// an independent ASN.1 APER encoder (pycrate 0.8.1, NGAP module, script in the ADR).

#include "pdu_session_modification.hpp"
#include "pfcp_core/sdf_filter.hpp"

#include <gtest/gtest.h>

namespace {

smf::nas5gsm::QosRule voice_rule() {
    smf::nas5gsm::QosRule rule;
    rule.id = 2;
    rule.precedence = 10;
    rule.qfi = 2;
    rule.direction = 3;
    rule.filters.push_back(
        *pfcp_core::parse_ip_filter_rule("permit out 17 from any 5004 to assigned"));
    return rule;
}

smf::nas5gsm::QosFlowDescription voice_flow_description() {
    smf::nas5gsm::QosFlowDescription d;
    d.qfi = 2;
    d.five_qi = 1;
    d.gfbr_ul_kbps = d.gfbr_dl_kbps = d.mfbr_ul_kbps = d.mfbr_dl_kbps = 128;
    return d;
}

smf::n2::QosFlowSetup voice_flow() {
    smf::n2::QosFlowSetup flow;
    flow.qfi = 2;
    flow.five_qi = 1;
    flow.arp_priority_level = 2;
    flow.arp_may_trigger_pre_emption = true;
    flow.arp_pre_emptable = false;
    flow.gbr = smf::n2::QosFlowSetup::Gbr{128000, 128000, 128000, 128000};
    return flow;
}

std::vector<std::uint8_t> from_hex(const std::string& hex) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

} // namespace

TEST(PduSessionModification, CommandCarriesTheNewVoiceRuleAndItsGbrFlowDescription) {
    const auto bytes =
        smf::modification::encode_command(5, 0, {voice_rule()}, {voice_flow_description()});
    ASSERT_TRUE(bytes.has_value());
    const std::vector<std::uint8_t> expected = {
        0x2E,             // EPD: 5GS session management
        0x05,             // PDU session ID 5
        0x00,             // PTI: no procedure transaction identity assigned (network-initiated)
        0xCB,             // PDU SESSION MODIFICATION COMMAND
        0x7A, 0x00, 0x0D, // Authorized QoS rules, TLV-E, 13 octets
        0x02, 0x00, 0x0A, 0x21, 0x31, 0x05, 0x30, 0x11, 0x50, 0x13, 0x8C, 0x0A, 0x02,
        0x79, 0x00, 0x1A, // Authorized QoS flow descriptions, TLV-E, 26 octets
        0x02, 0x20, 0x45, 0x01, 0x01, 0x01, 0x02, 0x03, 0x01, 0x00, 0x80, 0x03, 0x03,
        0x01, 0x00, 0x80, 0x04, 0x03, 0x01, 0x00, 0x80, 0x05, 0x03, 0x01, 0x00, 0x80};
    EXPECT_EQ(*bytes, expected);
}

TEST(PduSessionModification, NothingToSendOrAnUnencodableRuleIsRefused) {
    EXPECT_FALSE(smf::modification::encode_command(5, 0, {}, {}).has_value());
    auto rule = voice_rule();
    rule.filters = {*pfcp_core::parse_ip_filter_rule("permit out 17 from any to 192.0.2.1")};
    EXPECT_FALSE(smf::modification::encode_command(5, 0, {rule}, {}).has_value());
}

TEST(PduSessionModification, ModifyRequestTransferMatchesReferenceBytes) {
    const auto bytes = smf::modification::encode_modify_request_transfer({voice_flow()});
    EXPECT_EQ(bytes, from_hex("00000100870017010120000105004001f4002001f4002001f4002001f400"));
    EXPECT_TRUE(smf::modification::encode_modify_request_transfer({}).empty());
}

TEST(PduSessionModification, UeAnswersCompleteOrRejectWithCause) {
    const auto complete = smf::modification::decode_ue_answer({0x2E, 0x05, 0x00, 0xCC});
    ASSERT_TRUE(complete.has_value());
    EXPECT_TRUE(complete->complete);
    EXPECT_EQ(complete->pdu_session_id, 5);
    const auto reject = smf::modification::decode_ue_answer({0x2E, 0x05, 0x00, 0xCD, 0x2C});
    ASSERT_TRUE(reject.has_value());
    EXPECT_FALSE(reject->complete);
    EXPECT_EQ(reject->cause, std::optional<std::uint8_t>(0x2C));
    EXPECT_FALSE(smf::modification::decode_ue_answer({0x2E, 0x05, 0x00, 0xCD}).has_value());
    EXPECT_FALSE(smf::modification::decode_ue_answer({0x2E, 0x05, 0x00, 0xC2}).has_value());
}
