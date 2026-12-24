// ADR-0745 phase 1: the SMF's mapping of a PCC rule with a service data flow (the PCF's IMS voice
// rule, config/pcf.json `dnn_policy_decisions`) onto its QoS flow, NAS QoS rule and the PFCP rules
// of TS 29.244 (uplink/downlink PDR with SDF Filter, QER, per-rating-group URR).

#include <algorithm>

#include "pcc_flows.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

// The SmPolicyDecision fragment config/pcf.json gives DNN "ims" (TS29512 SmPolicyDecision shape).
sbi_gen::SmPolicyDecision voice_decision() {
    return json::parse(R"({
      "pccRules": {"ims-voice-media": {
        "pccRuleId": "ims-voice-media", "precedence": 10,
        "flowInfos": [{"flowDescription": "permit out 17 from any 5004 to assigned",
                       "flowDirection": "BIDIRECTIONAL"}],
        "refQosData": ["qos-voice"], "refChgData": ["chg-voice"]}},
      "qosDecs": {"qos-voice": {"qosId": "qos-voice", "5qi": 1,
        "gbrUl": "128 Kbps", "gbrDl": "128 Kbps", "maxbrUl": "128 Kbps", "maxbrDl": "128 Kbps",
        "arp": {"priorityLevel": 2, "preemptCap": "MAY_PREEMPT", "preemptVuln": "NOT_PREEMPTABLE"}}},
      "chgDecs": {"chg-voice": {"chgId": "chg-voice", "ratingGroup": 2, "online": true,
                                "meteringMethod": "VOLUME"}}
    })")
        .get<sbi_gen::SmPolicyDecision>();
}

// Every top-level IE of `type` in an IE list.
std::vector<std::vector<std::uint8_t>> ies_of(const std::vector<std::uint8_t>& bytes,
                                              pfcp_core::IeType type) {
    std::vector<std::vector<std::uint8_t>> out;
    const auto ies = pfcp_core::decode_ies(bytes);
    if (!ies.has_value()) {
        return out;
    }
    for (const auto& ie : *ies) {
        if (ie.type == static_cast<std::uint16_t>(type)) {
            out.push_back(ie.value);
        }
    }
    return out;
}

const std::vector<std::uint8_t>* find(const std::vector<pfcp_core::Ie>& ies, pfcp_core::IeType t) {
    const auto* ie = pfcp_core::find_ie(ies, static_cast<std::uint16_t>(t));
    return ie != nullptr ? &ie->value : nullptr;
}

} // namespace

TEST(SmfPccFlows, BitRateFollowsTs29571Pattern) {
    EXPECT_EQ(smf::pcc::bit_rate_bps("128 Kbps"), std::optional<std::uint64_t>(128000));
    EXPECT_EQ(smf::pcc::bit_rate_bps("1.5 Mbps"), std::optional<std::uint64_t>(1500000));
    EXPECT_EQ(smf::pcc::bit_rate_bps("12 bps"), std::optional<std::uint64_t>(12));
    for (const char* bad :
         {"128Kbps", "128 kbps", "-1 Kbps", "1. Mbps", " 1 Mbps", "1 Mbps ", ""}) {
        EXPECT_FALSE(smf::pcc::bit_rate_bps(bad).has_value()) << bad;
    }
}

TEST(SmfPccFlows, TheImsVoiceRuleBecomesAGbrFlowWithItsRatingGroup) {
    const auto flows = smf::pcc::sdf_flows_from(voice_decision(), /*default_qfi=*/9);
    ASSERT_TRUE(flows.has_value()) << flows.error();
    ASSERT_EQ(flows->size(), 1u);
    const auto& f = flows->front();
    EXPECT_EQ(f.pcc_rule_id, "ims-voice-media");
    EXPECT_EQ(f.precedence, 10);
    EXPECT_EQ(f.direction, 3);
    EXPECT_EQ(f.qos.five_qi, 1);
    EXPECT_EQ(f.qos.qfi, 1); // 5QI 1 & 0x3F, distinct from the default flow's 9
    EXPECT_EQ(f.qos.arp_priority_level, 2);
    EXPECT_TRUE(f.qos.arp_may_trigger_pre_emption);
    EXPECT_FALSE(f.qos.arp_pre_emptable);
    ASSERT_TRUE(f.qos.gbr.has_value());
    EXPECT_EQ(f.qos.gbr->gfbr_ul_bps, 128000u);
    EXPECT_EQ(f.qos.gbr->mfbr_dl_bps, 128000u);
    EXPECT_EQ(f.rating_group, std::optional<std::int64_t>(2));
    EXPECT_TRUE(f.online);
    EXPECT_EQ(f.uplink_pdr_id, 10);
    EXPECT_EQ(f.downlink_pdr_id, 20);
    EXPECT_EQ(f.urr_id, 10u);
    EXPECT_EQ(f.qer_id, 10u);
}

TEST(SmfPccFlows, QfiAvoidsTheDefaultFlow) {
    const auto flows = smf::pcc::sdf_flows_from(voice_decision(), /*default_qfi=*/1);
    ASSERT_TRUE(flows.has_value());
    EXPECT_NE(flows->front().qos.qfi, 1);
    EXPECT_EQ(flows->front().qos.qfi, 2); // the lowest free one
}

TEST(SmfPccFlows, NasRuleAndFlowDescriptionCarryTheFlow) {
    const auto flows = smf::pcc::sdf_flows_from(voice_decision(), 9);
    ASSERT_TRUE(flows.has_value());
    const auto rule = smf::pcc::nas_qos_rule(flows->front(), 0);
    EXPECT_EQ(rule.id, 2);
    EXPECT_EQ(rule.precedence, 10);
    EXPECT_EQ(rule.qfi, 1);
    EXPECT_FALSE(rule.default_rule);
    ASSERT_EQ(rule.filters.size(), 1u);
    EXPECT_EQ(rule.filters[0].protocol, std::optional<std::uint8_t>(17));
    const auto desc = smf::pcc::nas_qos_flow_description(flows->front());
    EXPECT_EQ(desc.five_qi, 1);
    EXPECT_EQ(desc.gfbr_ul_kbps, std::optional<std::uint32_t>(128));
    EXPECT_EQ(desc.mfbr_dl_kbps, std::optional<std::uint32_t>(128));
}

TEST(SmfPccFlows, EstablishmentIesHaveTheUplinkSdfPdrQerAndRatingGroupUrr) {
    const auto flows = smf::pcc::sdf_flows_from(voice_decision(), 9);
    ASSERT_TRUE(flows.has_value());
    std::vector<std::uint8_t> ies;
    const std::array<std::uint8_t, 4> ue{10, 46, 0, 7};
    smf::pcc::append_establishment_ies(ies, *flows, ue, {{2, 1000000}});

    const auto pdrs = ies_of(ies, pfcp_core::IeType::CreatePdr);
    ASSERT_EQ(pdrs.size(), 1u);
    const auto pdr = pfcp_core::decode_ies(pdrs[0]);
    ASSERT_TRUE(pdr.has_value());
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::PdrId), pfcp_core::encode_pdr_id(10));
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::Precedence), pfcp_core::encode_precedence(10));
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::FarId), pfcp_core::encode_far_id(1));
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::UrrId), pfcp_core::encode_urr_id(10));
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::QerId), pfcp_core::encode_qer_id(10));
    const auto pdi = pfcp_core::decode_ies(*find(*pdr, pfcp_core::IeType::Pdi));
    ASSERT_TRUE(pdi.has_value());
    EXPECT_EQ(*find(*pdi, pfcp_core::IeType::SourceInterface),
              pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Access));
    // CH + CHID with the session's Choose ID, so the voice PDR shares the default PDR's F-TEID.
    const auto* fteid = find(*pdi, pfcp_core::IeType::FTeid);
    ASSERT_NE(fteid, nullptr);
    EXPECT_EQ(pfcp_core::decode_f_teid_choose_id(*fteid), std::optional<std::uint8_t>(1));
    EXPECT_EQ(*find(*pdi, pfcp_core::IeType::UeIpAddress),
              pfcp_core::encode_ue_ip_address_ipv4(ue, /*destination=*/false));
    const auto sdf = pfcp_core::decode_sdf_filter(*find(*pdi, pfcp_core::IeType::SdfFilter));
    ASSERT_TRUE(sdf.has_value());
    EXPECT_EQ(sdf->flow_description,
              std::optional<std::string>("permit out 17 from any 5004 to assigned"));
    EXPECT_EQ(*find(*pdi, pfcp_core::IeType::Qfi), pfcp_core::encode_qfi(1));

    const auto qers = ies_of(ies, pfcp_core::IeType::CreateQer);
    ASSERT_EQ(qers.size(), 1u);
    const auto qer = pfcp_core::decode_ies(qers[0]);
    ASSERT_TRUE(qer.has_value());
    EXPECT_EQ(*find(*qer, pfcp_core::IeType::Qfi), pfcp_core::encode_qfi(1));
    pfcp_core::Mbr mbr{};
    mbr.ul_kbps = 128;
    mbr.dl_kbps = 128;
    EXPECT_EQ(*find(*qer, pfcp_core::IeType::Mbr), pfcp_core::encode_mbr(mbr));

    const auto urrs = ies_of(ies, pfcp_core::IeType::CreateUrr);
    ASSERT_EQ(urrs.size(), 1u);
    const auto urr = pfcp_core::decode_ies(urrs[0]);
    ASSERT_TRUE(urr.has_value());
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::UrrId), pfcp_core::encode_urr_id(10));
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::VolumeQuota), pfcp_core::encode_volume_total(1000000));
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::VolumeThreshold),
              pfcp_core::encode_volume_total(900000));
}

// ADR-0806, TS 29.244 V19.6.0 5.2.2.2.1 and 7.5.2.4: a time grant (GrantedUnit.time, the
// per-minute voice price) gives the flow a URR that measures duration -- Measurement Method DURAT
// with VOLUM, Reporting Triggers TIMTH and TIMQU, Time Threshold at 90%, Time Quota at the grant
// and the configured Inactivity Detection Time -- and no Volume Threshold or Volume Quota.
TEST(SmfPccFlows, ATimeGrantGivesTheFlowADurationMeasuringUrr) {
    const auto flows = smf::pcc::sdf_flows_from(voice_decision(), 9);
    ASSERT_TRUE(flows.has_value());
    std::vector<std::uint8_t> ies;
    smf::pcc::append_establishment_ies(
        ies, *flows, std::nullopt, {}, smf::pcc::TimeGrants{{{2, 6000}}, 2});
    const auto urrs = ies_of(ies, pfcp_core::IeType::CreateUrr);
    ASSERT_EQ(urrs.size(), 1u);
    const auto urr = pfcp_core::decode_ies(urrs[0]);
    ASSERT_TRUE(urr.has_value());
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::UrrId), pfcp_core::encode_urr_id(10));
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::MeasurementMethod), (std::vector<std::uint8_t>{0x03}));
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::ReportingTriggers),
              (std::vector<std::uint8_t>{0x04, 0x02})); // TIMTH | TIMQU
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::TimeThreshold), pfcp_core::encode_seconds(5400));
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::TimeQuota), pfcp_core::encode_seconds(6000));
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::InactivityDetectionTime),
              pfcp_core::encode_seconds(2));
    EXPECT_EQ(find(*urr, pfcp_core::IeType::VolumeThreshold), nullptr);
    EXPECT_EQ(find(*urr, pfcp_core::IeType::VolumeQuota), nullptr);
    // The PDR references the URR and the gate stays open: the flow is charged, not dropped.
    const auto pdr = pfcp_core::decode_ies(ies_of(ies, pfcp_core::IeType::CreatePdr).at(0));
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::UrrId), pfcp_core::encode_urr_id(10));
    const auto qer = pfcp_core::decode_ies(ies_of(ies, pfcp_core::IeType::CreateQer).at(0));
    const auto gate = pfcp_core::decode_gate_status(*find(*qer, pfcp_core::IeType::GateStatus));
    ASSERT_TRUE(gate.has_value());
    EXPECT_FALSE(gate->ul_closed);
}

// ADR-0806: with a volume grant only, the URR is byte for byte the one sent before.
TEST(SmfPccFlows, AVolumeOnlyUrrIsUnchanged) {
    std::vector<std::uint8_t> legacy;
    const auto put = [&](pfcp_core::IeType t, const std::vector<std::uint8_t>& v) {
        pfcp_core::encode_ie(legacy, static_cast<std::uint16_t>(t), v);
    };
    put(pfcp_core::IeType::UrrId, pfcp_core::encode_urr_id(1));
    put(pfcp_core::IeType::MeasurementMethod, pfcp_core::encode_measurement_method_volume());
    put(pfcp_core::IeType::ReportingTriggers, pfcp_core::encode_reporting_triggers_volume());
    put(pfcp_core::IeType::VolumeThreshold, pfcp_core::encode_volume_total(900));
    put(pfcp_core::IeType::VolumeQuota, pfcp_core::encode_volume_total(1000));
    EXPECT_EQ(smf::pcc::urr_body(1, 1000, std::nullopt, 2), legacy);
}

// ADR-0806: an Inactivity Detection Time of 0 is not sent (the UPF then measures continuously).
TEST(SmfPccFlows, NoInactivityDetectionTimeWhenConfiguredZero) {
    const auto urr = pfcp_core::decode_ies(smf::pcc::urr_body(1, 1000, 60, 0));
    ASSERT_TRUE(urr.has_value());
    EXPECT_EQ(find(*urr, pfcp_core::IeType::InactivityDetectionTime), nullptr);
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::ReportingTriggers),
              (std::vector<std::uint8_t>{0x06, 0x03})); // VOLTH|TIMTH, VOLQU|TIMQU
    EXPECT_EQ(*find(*urr, pfcp_core::IeType::TimeThreshold), pfcp_core::encode_seconds(54));
}

TEST(SmfPccFlows, NoGrantForTheRatingGroupMeansNoUrr) {
    const auto flows = smf::pcc::sdf_flows_from(voice_decision(), 9);
    ASSERT_TRUE(flows.has_value());
    std::vector<std::uint8_t> ies;
    smf::pcc::append_establishment_ies(ies, *flows, std::nullopt, {{1, 5000}});
    EXPECT_TRUE(ies_of(ies, pfcp_core::IeType::CreateUrr).empty());
    const auto pdr = pfcp_core::decode_ies(ies_of(ies, pfcp_core::IeType::CreatePdr).at(0));
    EXPECT_EQ(find(*pdr, pfcp_core::IeType::UrrId), nullptr);
    // Online flow, no units: the QER closes the gate both ways (fail closed).
    const auto qer = pfcp_core::decode_ies(ies_of(ies, pfcp_core::IeType::CreateQer).at(0));
    ASSERT_TRUE(qer.has_value());
    const auto* gate_ie = find(*qer, pfcp_core::IeType::GateStatus);
    ASSERT_NE(gate_ie, nullptr);
    const auto gate = pfcp_core::decode_gate_status(*gate_ie);
    ASSERT_TRUE(gate.has_value());
    EXPECT_TRUE(gate->ul_closed);
    EXPECT_TRUE(gate->dl_closed);
}

TEST(SmfPccFlows, DownlinkPdrUsesTheDownlinkFarAndTheUeAsDestination) {
    const auto flows = smf::pcc::sdf_flows_from(voice_decision(), 9);
    ASSERT_TRUE(flows.has_value());
    std::vector<std::uint8_t> ies;
    const std::array<std::uint8_t, 4> ue{10, 46, 0, 7};
    smf::pcc::append_downlink_ies(ies, *flows, ue, {{2, 1000000}});
    const auto pdrs = ies_of(ies, pfcp_core::IeType::CreatePdr);
    ASSERT_EQ(pdrs.size(), 1u);
    const auto pdr = pfcp_core::decode_ies(pdrs[0]);
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::PdrId), pfcp_core::encode_pdr_id(20));
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::FarId), pfcp_core::encode_far_id(2));
    EXPECT_EQ(*find(*pdr, pfcp_core::IeType::UrrId), pfcp_core::encode_urr_id(10));
    const auto pdi = pfcp_core::decode_ies(*find(*pdr, pfcp_core::IeType::Pdi));
    EXPECT_EQ(*find(*pdi, pfcp_core::IeType::SourceInterface),
              pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Core));
    EXPECT_EQ(find(*pdi, pfcp_core::IeType::FTeid), nullptr);
    EXPECT_EQ(*find(*pdi, pfcp_core::IeType::UeIpAddress),
              pfcp_core::encode_ue_ip_address_ipv4(ue, /*destination=*/true));
}

TEST(SmfPccFlows, StoredFlowsRoundTrip) {
    const auto flows = smf::pcc::sdf_flows_from(voice_decision(), 9);
    ASSERT_TRUE(flows.has_value());
    const auto back = smf::pcc::flows_from_json(smf::pcc::to_json(*flows));
    ASSERT_EQ(back.size(), 1u);
    std::vector<std::uint8_t> a, b;
    smf::pcc::append_establishment_ies(a, *flows, std::nullopt, {{2, 7}});
    smf::pcc::append_establishment_ies(b, back, std::nullopt, {{2, 7}});
    EXPECT_EQ(a, b);
    EXPECT_EQ(back[0].rating_group, std::optional<std::int64_t>(2));
}

TEST(SmfPccFlows, RulesTheSmfCannotInstallAreRefusedNotGuessed) {
    auto d = json(voice_decision());
    const auto refused = [](json j) {
        return !smf::pcc::sdf_flows_from(j.get<sbi_gen::SmPolicyDecision>(), 9).has_value();
    };
    auto no_flows = d;
    no_flows["pccRules"]["ims-voice-media"].erase("flowInfos");
    EXPECT_TRUE(refused(no_flows));
    auto ipv6 = d;
    ipv6["pccRules"]["ims-voice-media"]["flowInfos"][0]["flowDescription"] =
        "permit out 17 from 2001:db8::1 to assigned";
    EXPECT_TRUE(refused(ipv6));
    auto unknown_qos = d;
    unknown_qos["pccRules"]["ims-voice-media"]["refQosData"] = json::array({"nope"});
    EXPECT_TRUE(refused(unknown_qos));
    auto bad_rate = d;
    bad_rate["qosDecs"]["qos-voice"]["gbrUl"] = "128kbps";
    EXPECT_TRUE(refused(bad_rate));
    auto half_gbr = d;
    half_gbr["qosDecs"]["qos-voice"].erase("gbrDl");
    EXPECT_TRUE(refused(half_gbr));
    auto high_precedence = d;
    high_precedence["pccRules"]["ims-voice-media"]["precedence"] = 300;
    EXPECT_TRUE(refused(high_precedence));
    // No PCC rules at all is the ordinary data-only session: no flows, no error.
    auto none = d;
    none.erase("pccRules");
    const auto empty = smf::pcc::sdf_flows_from(none.get<sbi_gen::SmPolicyDecision>(), 9);
    ASSERT_TRUE(empty.has_value());
    EXPECT_TRUE(empty->empty());
}

TEST(PfcpFTeid, ChooseIdIsBit4AndTheOctetAfterTheFlags) {
    // TS 29.244 V19.6.0 8.2.3: V4 bit 1, CH bit 3, CHID bit 4; with CH set no TEID/address follow,
    // so the Choose ID is the next octet.
    EXPECT_EQ(pfcp_core::encode_f_teid_choose_ipv4(1), (std::vector<std::uint8_t>{0x0D, 0x01}));
    EXPECT_EQ(pfcp_core::decode_f_teid_choose_id({0x0D, 0x07}), std::optional<std::uint8_t>(7));
    EXPECT_FALSE(pfcp_core::decode_f_teid_choose_id(pfcp_core::encode_f_teid_choose_ipv4()));
    EXPECT_FALSE(pfcp_core::decode_f_teid_choose_id({0x0D}).has_value());
    EXPECT_TRUE(pfcp_core::decode_f_teid_is_choose_request({0x0D, 0x01}));
}

// ADR-0837, TS 29.512 4.2.6.1: null removes a PCC rule, a rule the update does not name stays.
TEST(SmfPccFlows, ANullPccRuleInAnUpdateIsARemovalAndNotAFlow) {
    auto update = json(voice_decision());
    update["pccRules"]["af-1-1"] = nullptr;
    const auto decision = update.get<sbi_gen::SmPolicyDecision>();
    EXPECT_EQ(smf::pcc::removed_rule_ids(decision), std::set<std::string>{"af-1-1"});
    const auto flows = smf::pcc::sdf_flows_from(decision, 9);
    ASSERT_TRUE(flows.has_value()) << flows.error();
    EXPECT_EQ(flows->size(), smf::pcc::sdf_flows_from(voice_decision(), 9)->size());
    EXPECT_TRUE(smf::pcc::removed_rule_ids(voice_decision()).empty());
}

// ADR-0837: what makes an updated PCC rule a changed one.
TEST(SmfPccFlows, ANewPortIsAChangedAuthorizationAndTheSmfsOwnNumbersAreNot) {
    const auto flow = smf::pcc::sdf_flows_from(voice_decision(), 9)->front();
    auto renumbered = smf::pcc::flows_from_json(smf::pcc::to_json({flow})).front();
    renumbered.qos.qfi = 7;
    renumbered.downlink_pdr_id = 25;
    EXPECT_TRUE(smf::pcc::same_authorization(flow, renumbered));
    auto changed = flow;
    changed.flow_descriptions = {"permit out 17 from any 6004 to assigned"};
    EXPECT_FALSE(smf::pcc::same_authorization(flow, changed));
}

// ADR-0879: a non-GBR flow is part of the Session-AMBR (TS 23.501 5.7.2.6), a GBR flow is not.
TEST(SmfPccFlows, OnlyTheRulesOfANonGbrFlowNameTheSessionQer) {
    auto decision = voice_decision();
    const auto qers_of = [&](bool session_qer) {
        const auto flows = smf::pcc::sdf_flows_from(decision, 9).value();
        std::vector<std::uint8_t> ies;
        smf::pcc::append_establishment_ies(ies, flows, std::nullopt, {}, {}, session_qer);
        std::vector<std::uint32_t> ids;
        for (const auto& ie :
             pfcp_core::decode_ies(ies_of(ies, pfcp_core::IeType::CreatePdr)[0]).value()) {
            if (ie.type == static_cast<std::uint16_t>(pfcp_core::IeType::QerId)) {
                ids.push_back(pfcp_core::decode_qer_id(ie.value).value());
            }
        }
        return ids;
    };
    using Ids = std::vector<std::uint32_t>;
    EXPECT_EQ(qers_of(true), Ids{smf::pcc::kFirstQerId});
    decision.qosDecs = json::parse(
        R"({"qos-voice": {"qosId": "qos-voice", "5qi": 8, "maxbrUl": "5 Mbps", "maxbrDl": "5 Mbps"}})");
    EXPECT_EQ(qers_of(true), (Ids{smf::pcc::kFirstQerId, smf::pcc::kSessionQerId}));
    EXPECT_EQ(qers_of(false), Ids{smf::pcc::kFirstQerId}) << "the session has no QER to name";
}

TEST(SmfPccFlows, OtherBitRatesAreAnUpdateOfTheFlowsQer) {
    const auto flow = smf::pcc::sdf_flows_from(voice_decision(), 9).value().front();
    // The PCF sends the QosData only (TS 29.512 4.2.6.1), here as an operator's action does.
    const auto update = [](const char* qos) {
        return json{{"qosDecs", {{"qos-voice", json::parse(qos)}}}}
            .get<sbi_gen::SmPolicyDecision>();
    };
    const auto faster = smf::pcc::flows_with_new_qos({flow}, update(R"({"qosId": "qos-voice",
        "5qi": 1, "gbrUl": "256 Kbps", "gbrDl": "256 Kbps", "maxbrUl": "1 Mbps", "maxbrDl": "2 Mbps",
        "arp": {"priorityLevel": 2, "preemptCap": "MAY_PREEMPT", "preemptVuln": "NOT_PREEMPTABLE"}})"));
    ASSERT_EQ(faster.size(), 1u);
    EXPECT_TRUE(smf::pcc::only_rates_differ(flow, faster[0]));
    EXPECT_FALSE(smf::pcc::only_rates_differ(flow, flow));
    const auto ies = ies_of(smf::pcc::rate_update_ies(faster), pfcp_core::IeType::UpdateQer);
    ASSERT_EQ(ies.size(), 1u);
    const auto qer = pfcp_core::decode_ies(ies[0]).value();
    EXPECT_EQ(find(qer, pfcp_core::IeType::GateStatus), nullptr) << "it could open a closed gate";
    EXPECT_EQ(pfcp_core::decode_qer_id(*find(qer, pfcp_core::IeType::QerId)), flow.qer_id);
    const auto mbr = pfcp_core::decode_mbr(*find(qer, pfcp_core::IeType::Mbr)).value();
    EXPECT_EQ(mbr.ul_kbps, 1000u);
    EXPECT_EQ(mbr.dl_kbps, 2000u);
    const auto gbr = pfcp_core::decode_gbr(*find(qer, pfcp_core::IeType::Gbr)).value();
    EXPECT_EQ(gbr.ul_kbps, 256u);
    EXPECT_EQ(gbr.dl_kbps, 256u);
    // Another 5QI, or no guarantee any more: another QoS flow.
    const auto best_effort = smf::pcc::flows_with_new_qos(
        {flow},
        update(R"({"qosId": "qos-voice", "5qi": 9, "maxbrUl": "1 Mbps", "maxbrDl": "1 Mbps"})"));
    ASSERT_EQ(best_effort.size(), 1u);
    EXPECT_FALSE(smf::pcc::only_rates_differ(flow, best_effort[0]));
}
