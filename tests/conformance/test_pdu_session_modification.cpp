// ADR-0745 phase 2: the network-requested PDU session modification that adds a call's voice QoS
// flow (TS 23.502 4.3.3.2). N1: TS 24.501 8.3.9 PDU SESSION MODIFICATION COMMAND, hand-derived
// bytes. N2: TS 38.413 9.3.4.3 PDU Session Resource Modify Request Transfer, reference bytes from
// an independent ASN.1 APER encoder (pycrate 0.8.1, NGAP module, script in the ADR).

#include <algorithm>
#include <string>

#include "pdu_session_modification.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"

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

// ADR-0837, TS 24.501 V19.8.0 9.11.4.13 / 9.11.4.12: "delete existing" is operation code 010. The
// rule has no packet filters and neither precedence nor QFI; the description no parameters.
TEST(PduSessionModification, CommandDeletesARuleAndItsFlowDescriptionBeforeItCreatesNewOnes) {
    const auto bytes = smf::modification::encode_command(5, 0, {}, {}, {3}, {2});
    ASSERT_TRUE(bytes.has_value());
    const std::vector<std::uint8_t> expected = {0x2E,
                                                0x05,
                                                0x00,
                                                0xCB, // header
                                                0x7A,
                                                0x00,
                                                0x04, // QoS rules
                                                0x03,
                                                0x00,
                                                0x01,
                                                0x40, // rule 3
                                                0x79,
                                                0x00,
                                                0x03,
                                                0x02,
                                                0x40,
                                                0x00}; // QFI 2
    EXPECT_EQ(*bytes, expected);

    const auto both = smf::modification::encode_command(5, 0, {voice_rule()}, {}, {3}, {});
    ASSERT_TRUE(both.has_value());
    const std::vector<std::uint8_t> rules(both->begin() + 7, both->end());
    ASSERT_EQ(rules.size(), 17U);
    EXPECT_EQ(rules[0], 3) << "the deletion comes first";
    EXPECT_EQ(rules[4], 2) << "then the new rule";
}

// Derived by hand from TS 38.413's ASN.1 (aligned PER): one IE, id 137, criticality reject, three
// octets: one item (6-bit count - 1), QFI 2, cause NAS "normal release".
TEST(PduSessionModification, ModifyRequestTransferReleasesAFlowWithNormalRelease) {
    EXPECT_EQ(smf::modification::encode_modify_request_transfer({}, {2}),
              from_hex("00000100890003000480"));
}

// ADR-0883. Derived by hand from TS 38.413's ASN.1 (aligned PER): IE 140, criticality reject, 20
// octets: one item (2-bit count - 1), then twice a GTP tunnel: a 32-bit address and its TEID.
TEST(PduSessionModification, ModifyRequestTransferGivesTheGnbANewUplinkTunnel) {
    const smf::modification::TunnelChange change{.uplink = {0x01020304, {10, 0, 0, 2}},
                                                 .gnb = {0x0a0b0c0d, {10, 0, 0, 9}}};
    EXPECT_EQ(smf::modification::encode_modify_request_transfer({}, {}, change),
              from_hex("000001008c0014"
                       "001f0a00000201020304"
                       "01f00a0000090a0b0c0d"));
}

namespace {

smf::pcc::SdfFlow sdf_flow(const std::string& id, std::uint8_t qfi, std::size_t index = 0) {
    smf::pcc::SdfFlow f;
    f.pcc_rule_id = id;
    f.precedence = 10;
    f.flow_descriptions = {"permit out 17 from any 5004 to assigned"};
    f.qos = voice_flow();
    f.qos.qfi = qfi;
    f.mbr_ul_bps = f.mbr_dl_bps = 128000;
    f.downlink_pdr_id = static_cast<std::uint16_t>(smf::pcc::kFirstDownlinkPdrId + index);
    f.qer_id = static_cast<std::uint32_t>(smf::pcc::kFirstQerId + index);
    f.urr_id = static_cast<std::uint32_t>(smf::pcc::kFirstUrrId + index);
    return f;
}

std::vector<pfcp_core::Ie> children(const pfcp_core::Ie& grouped) {
    return pfcp_core::decode_ies(grouped.value).value_or(std::vector<pfcp_core::Ie>{});
}

std::size_t count(const std::vector<pfcp_core::Ie>& ies, pfcp_core::IeType type) {
    return static_cast<std::size_t>(std::count_if(ies.begin(), ies.end(), [type](const auto& ie) {
        return ie.type == static_cast<std::uint16_t>(type);
    }));
}

} // namespace

TEST(PduSessionModification, PlanAddsOnlyNewRulesNumberedAfterTheSessionsFlows) {
    // The session already carries "call-1" on QFI 2 (default flow QFI 1); the notification
    // repeats "call-1" and adds "call-2", whose 5QI-derived QFI 2 is taken.
    const auto plan = smf::modification::plan_modification(
        {sdf_flow("call-1", 2)}, {}, {sdf_flow("call-1", 2), sdf_flow("call-2", 2)}, 1, 5);
    ASSERT_TRUE(plan.has_value()) << plan.error();
    ASSERT_EQ(plan->added.size(), 1U);
    const auto& added = plan->added[0];
    EXPECT_EQ(added.pcc_rule_id, "call-2");
    EXPECT_EQ(added.qos.qfi, 3);
    EXPECT_EQ(added.uplink_pdr_id, 0) << "a flow added later has no uplink SDF PDR (ADR-0750)";
    EXPECT_EQ(added.downlink_pdr_id, 21);
    EXPECT_EQ(added.qer_id, 11U);
    EXPECT_EQ(added.urr_id, 11U);
    // N1: EPD, PSI 5, PTI 0, 0xCB, then the rules IE whose first rule is QoS rule id 3 (2 + index).
    ASSERT_GE(plan->n1_command.size(), 8U);
    EXPECT_EQ(plan->n1_command[1], 5);
    EXPECT_EQ(plan->n1_command[3], 0xCB);
    EXPECT_EQ(plan->n1_command[4], 0x7A);
    EXPECT_EQ(plan->n1_command[7], 3);
    EXPECT_FALSE(plan->n2_transfer.empty());
}

TEST(PduSessionModification, TheFiltersThePcfDerivesFromAnAfSessionMakeAUeQosRule) {
    // nfs/pcf/src/media_policy.cpp's output for an AF call leg (test_pcf_media_policy.cpp).
    auto flow = sdf_flow("af-7-1", 2);
    flow.flow_descriptions = {"permit out 17 from 192.0.2.10 49000 to assigned 50000"};
    const auto plan = smf::modification::plan_modification({}, {}, {flow}, 1, 5);
    ASSERT_TRUE(plan.has_value()) << plan.error();
    EXPECT_EQ(plan->added.size(), 1U);
}

TEST(PduSessionModification, NothingNewIsAnEmptyPlanAndTooManyFlowsAnError) {
    const auto none = smf::modification::plan_modification(
        {sdf_flow("call-1", 2)}, {}, {sdf_flow("call-1", 2)}, 1, 5);
    ASSERT_TRUE(none.has_value());
    EXPECT_TRUE(none->added.empty());
    EXPECT_TRUE(none->n1_command.empty());
    std::vector<smf::pcc::SdfFlow> full;
    for (std::size_t i = 0; i < smf::pcc::kMaxFlows; ++i) {
        full.push_back(sdf_flow("rule-" + std::to_string(i), static_cast<std::uint8_t>(2 + i), i));
    }
    EXPECT_FALSE(smf::modification::plan_modification(full, {}, {sdf_flow("one-more", 2)}, 1, 5)
                     .has_value());
}

// ADR-0837: calls come and go in any order. "call-1" ended, "call-2" stays at position 1; the next
// call takes position 0 again, but not in the message that releases it.
TEST(PduSessionModification, AnEndedFlowsPositionIsFreeForALaterCallButNotInTheSameMessage) {
    const auto call_1 = sdf_flow("call-1", 2, 0);
    const auto call_2 = sdf_flow("call-2", 3, 1);
    const auto later =
        smf::modification::plan_modification({call_2}, {}, {sdf_flow("call-3", 2)}, 1, 5);
    ASSERT_TRUE(later.has_value()) << later.error();
    ASSERT_EQ(later->added.size(), 1U);
    EXPECT_EQ(later->added[0].downlink_pdr_id, 20);
    EXPECT_EQ(later->added[0].qer_id, 10U);
    EXPECT_EQ(later->added[0].qos.qfi, 2);

    const auto same =
        smf::modification::plan_modification({call_2}, {call_1}, {sdf_flow("call-3", 2)}, 1, 5);
    ASSERT_TRUE(same.has_value()) << same.error();
    ASSERT_EQ(same->added.size(), 1U);
    EXPECT_EQ(same->added[0].downlink_pdr_id, 22);
    EXPECT_EQ(same->added[0].qos.qfi, 4);
    ASSERT_EQ(same->released.size(), 1U);

    const auto only_release = smf::modification::plan_modification({call_2}, {call_1}, {}, 1, 5);
    ASSERT_TRUE(only_release.has_value());
    EXPECT_EQ(only_release->n1_command, from_hex("2e0500cb7a000402000140790003024000"));
    EXPECT_EQ(only_release->n2_transfer, from_hex("00000100890003000480"));
}

// ADR-0837, TS 29.244 7.5.4.6, 7.5.4.8, 7.5.4.9: a Remove IE only for a rule the UPF has.
TEST(PduSessionModification, N4RemovalNamesOnlyTheRulesTheFlowHas) {
    auto flow = sdf_flow("call-1", 2);
    flow.online = true;
    flow.rating_group = 2;
    const auto removed = [](const std::vector<std::uint8_t>& bytes) {
        return pfcp_core::decode_ies(bytes).value_or(std::vector<pfcp_core::Ie>{});
    };
    const auto added_later = removed(smf::modification::n4_removal_ies({flow}, true, {{2, 1000}}));
    EXPECT_EQ(count(added_later, pfcp_core::IeType::RemovePdr), 1U);
    EXPECT_EQ(count(added_later, pfcp_core::IeType::RemoveQer), 1U);
    EXPECT_EQ(count(added_later, pfcp_core::IeType::RemoveUrr), 1U);

    flow.uplink_pdr_id = 10;
    EXPECT_EQ(count(removed(smf::modification::n4_removal_ies({flow}, true, {})),
                    pfcp_core::IeType::RemovePdr),
              2U);
    const auto no_downlink = removed(smf::modification::n4_removal_ies({flow}, false, {}));
    EXPECT_EQ(count(no_downlink, pfcp_core::IeType::RemovePdr), 1U);
    EXPECT_EQ(count(no_downlink, pfcp_core::IeType::RemoveUrr), 0U) << "never granted, no URR";
}

// ADR-0750, TS 29.244 V19.6.0 5.5.1: the UP function rejects a CP-provided F-TEID, and a CHOOSE ID
// (5.5.3) only spans one request, so a modification adds no uplink SDF PDR: one Create PDR, the
// downlink one, with no F-TEID anywhere, onto the downlink FAR; the QER; a URR only when granted.
TEST(PduSessionModification, N4IesAddOnlyTheDownlinkSdfPdrAndAUrrOnlyForAGrantedRatingGroup) {
    auto flow = sdf_flow("call-1", 2);
    flow.uplink_pdr_id = 0;
    flow.downlink_pdr_id = 20;
    flow.qer_id = flow.urr_id = 10;
    flow.online = true;
    flow.rating_group = 100;
    const std::array<std::uint8_t, 4> ue{10, 45, 0, 7};

    const auto plain =
        pfcp_core::decode_ies(smf::modification::n4_modification_ies({flow}, ue, {}));
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(count(*plain, pfcp_core::IeType::CreatePdr), 1U);
    EXPECT_EQ(count(*plain, pfcp_core::IeType::CreateQer), 1U);
    EXPECT_EQ(count(*plain, pfcp_core::IeType::CreateUrr), 0U);
    const auto pdr = children((*plain)[0]);
    const auto* pdr_id =
        pfcp_core::find_ie(pdr, static_cast<std::uint16_t>(pfcp_core::IeType::PdrId));
    ASSERT_NE(pdr_id, nullptr);
    EXPECT_EQ(pfcp_core::decode_pdr_id(pdr_id->value), std::optional<std::uint16_t>(20));
    const auto pdi =
        children(*pfcp_core::find_ie(pdr, static_cast<std::uint16_t>(pfcp_core::IeType::Pdi)));
    EXPECT_EQ(pfcp_core::find_ie(pdi, static_cast<std::uint16_t>(pfcp_core::IeType::FTeid)),
              nullptr)
        << "a CP-provided F-TEID is the option TS 29.244 5.5.1 makes the UPF reject";
    const auto* source =
        pfcp_core::find_ie(pdi, static_cast<std::uint16_t>(pfcp_core::IeType::SourceInterface));
    ASSERT_NE(source, nullptr);
    EXPECT_EQ(source->value, pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Core));
    EXPECT_EQ(count(pdi, pfcp_core::IeType::SdfFilter), 1U);

    const auto charged =
        pfcp_core::decode_ies(smf::modification::n4_modification_ies({flow}, ue, {{100, 1000000}}));
    ASSERT_TRUE(charged.has_value());
    EXPECT_EQ(count(*charged, pfcp_core::IeType::CreateUrr), 1U);
    EXPECT_NE(pfcp_core::find_ie(children((*charged)[0]),
                                 static_cast<std::uint16_t>(pfcp_core::IeType::UrrId)),
              nullptr);
}

// ADR-0890: a call's speech goes both ways. At a UPF with Traffic Endpoints the flow gets both
// PDRs, counted and marked alike; the uplink one names the endpoint and has no F-TEID.
TEST(PduSessionModification, WithATrafficEndpointAFlowAddedLaterHasBothDirections) {
    auto flow = sdf_flow("call-1", 0);
    flow.online = true;
    flow.rating_group = 2;
    const auto plan = smf::modification::plan_modification({}, {}, {flow}, 1, 5, {}, true);
    ASSERT_TRUE(plan.has_value()) << plan.error();
    ASSERT_EQ(plan->added.size(), 1U);
    EXPECT_EQ(plan->added[0].uplink_pdr_id, smf::pcc::kFirstUplinkPdrId);

    const auto ies = pfcp_core::decode_ies(smf::modification::n4_modification_ies(
        plan->added, std::array<std::uint8_t, 4>{10, 46, 0, 1}, {{2, 1000000}}));
    ASSERT_TRUE(ies.has_value());
    EXPECT_EQ(count(*ies, pfcp_core::IeType::CreatePdr), 2U);
    EXPECT_EQ(count(*ies, pfcp_core::IeType::CreateUrr), 1U);
    const auto up = children((*ies)[0]);
    const auto find = [](const auto& in, pfcp_core::IeType type) {
        return pfcp_core::find_ie(in, static_cast<std::uint16_t>(type));
    };
    ASSERT_NE(find(up, pfcp_core::IeType::UrrId), nullptr);
    const auto pdi = children(*find(up, pfcp_core::IeType::Pdi));
    EXPECT_EQ(find(pdi, pfcp_core::IeType::FTeid), nullptr);
    ASSERT_NE(find(pdi, pfcp_core::IeType::TrafficEndpointId), nullptr);
    EXPECT_EQ(find(pdi, pfcp_core::IeType::TrafficEndpointId)->value,
              std::vector<std::uint8_t>{smf::pcc::kN3EndpointId});
    EXPECT_EQ(find(up, pfcp_core::IeType::FarId)->value,
              pfcp_core::encode_far_id(smf::pcc::kUplinkFarId));
}

// ADR-0879: TS 24.501 9.11.4.12 operation code 011 with all parameters (E=1), and the AN's list.
TEST(PduSessionModification, NewBitRatesOfAGbrFlowReachTheUeAndTheAnThoseOfAnotherDoNot) {
    auto flow = sdf_flow("call-1", 2);
    flow.qos.gbr = smf::n2::QosFlowSetup::Gbr{100000000, 100000000, 256000, 256000};
    const auto plan = smf::modification::plan_modification({flow}, {}, {flow}, 1, 5, {flow});
    ASSERT_TRUE(plan.has_value()) << plan.error();
    EXPECT_TRUE(plan->empty());
    ASSERT_GT(plan->n1_command.size(), 10u);
    EXPECT_EQ(plan->n1_command[4], 0x79) << "no QoS rule changes";
    EXPECT_EQ(plan->n1_command[7], flow.qos.qfi);
    EXPECT_EQ(plan->n1_command[8], 0b011 << 5);
    EXPECT_EQ(plan->n1_command[9], 0x40 | 5); // 5QI and four rates
    // 100 Mbit/s does not fit in units of 1 Kbps: 100 times 1 Mbps.
    const std::vector<std::uint8_t> mfbr_ul{0x04, 0x03, 0x06, 0x00, 0x64};
    EXPECT_NE(std::search(
                  plan->n1_command.begin(), plan->n1_command.end(), mfbr_ul.begin(), mfbr_ul.end()),
              plan->n1_command.end());
    EXPECT_FALSE(plan->n2_transfer.empty());

    flow.qos.gbr.reset();
    const auto quiet = smf::modification::plan_modification({flow}, {}, {flow}, 1, 5, {flow});
    ASSERT_TRUE(quiet.has_value());
    EXPECT_TRUE(quiet->n1_command.empty() && quiet->n2_transfer.empty());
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
