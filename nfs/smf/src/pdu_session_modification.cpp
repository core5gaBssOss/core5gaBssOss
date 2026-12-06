#include "pdu_session_modification.hpp"

#include <algorithm>
#include <cstdlib>
#include <set>

#include "ngap_core/ngap_codec.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"

extern "C" {
#include <AllocationAndRetentionPriority.h>
#include <GBR-QosInformation.h>
#include <NonDynamic5QIDescriptor.h>
#include <PDUSessionResourceModifyRequestTransfer.h>
#include <QosCharacteristics.h>
#include <QosFlowAddOrModifyRequestItem.h>
#include <QosFlowAddOrModifyRequestList.h>
#include <QosFlowLevelQosParameters.h>
}

namespace smf::modification {

namespace {

constexpr std::uint8_t kEpdSessionManagement = 0x2E; // TS 24.007 11.2.3.1.1A
constexpr std::uint8_t kIeiAuthorizedQosRules = 0x7A;
constexpr std::uint8_t kIeiAuthorizedQosFlowDescriptions = 0x79;
constexpr long kIdQosFlowAddOrModifyRequestList = 135; // specs/NGAP/ngap-17.9.asn

bool put_tlv_e(std::vector<std::uint8_t>& out,
               std::uint8_t iei,
               const std::vector<std::uint8_t>& value) {
    if (value.size() > 0xFFFF) {
        return false;
    }
    out.push_back(iei);
    out.push_back(static_cast<std::uint8_t>(value.size() >> 8));
    out.push_back(static_cast<std::uint8_t>(value.size() & 0xFF));
    out.insert(out.end(), value.begin(), value.end());
    return true;
}

// TS 38.413 9.3.1.12 QoS Flow Level QoS Parameters: non-dynamic 5QI, ARP, and the GBR QoS Flow
// Information of a GBR flow (9.3.1.10). Same content as the Setup Request Transfer's (n2_sm_info).
bool fill_qos_parameters(QosFlowLevelQosParameters_t& params, const smf::n2::QosFlowSetup& flow) {
    auto& characteristics = ::ngap::ensure(params.qosCharacteristics);
    characteristics.present = QosCharacteristics_PR_nonDynamic5QI;
    auto* non_dynamic =
        static_cast<NonDynamic5QIDescriptor_t*>(std::calloc(1, sizeof(NonDynamic5QIDescriptor_t)));
    non_dynamic->fiveQI = flow.five_qi;
    characteristics.choice.nonDynamic5QI = non_dynamic;
    auto& arp = ::ngap::ensure(params.allocationAndRetentionPriority);
    arp.priorityLevelARP = flow.arp_priority_level;
    arp.pre_emptionCapability = flow.arp_may_trigger_pre_emption
                                    ? Pre_emptionCapability_may_trigger_pre_emption
                                    : Pre_emptionCapability_shall_not_trigger_pre_emption;
    arp.pre_emptionVulnerability = flow.arp_pre_emptable
                                       ? Pre_emptionVulnerability_pre_emptable
                                       : Pre_emptionVulnerability_not_pre_emptable;
    if (!flow.gbr.has_value()) {
        return true;
    }
    auto* gbr = static_cast<GBR_QosInformation_t*>(std::calloc(1, sizeof(GBR_QosInformation_t)));
    params.gBR_QosInformation = gbr;
    return asn_ulong2INTEGER(&gbr->maximumFlowBitRateDL,
                             static_cast<unsigned long>(flow.gbr->mfbr_dl_bps)) == 0 &&
           asn_ulong2INTEGER(&gbr->maximumFlowBitRateUL,
                             static_cast<unsigned long>(flow.gbr->mfbr_ul_bps)) == 0 &&
           asn_ulong2INTEGER(&gbr->guaranteedFlowBitRateDL,
                             static_cast<unsigned long>(flow.gbr->gfbr_dl_bps)) == 0 &&
           asn_ulong2INTEGER(&gbr->guaranteedFlowBitRateUL,
                             static_cast<unsigned long>(flow.gbr->gfbr_ul_bps)) == 0;
}

} // namespace

std::optional<std::vector<std::uint8_t>>
encode_command(std::uint8_t pdu_session_id,
               std::uint8_t pti,
               const std::vector<smf::nas5gsm::QosRule>& rules,
               const std::vector<smf::nas5gsm::QosFlowDescription>& descriptions) {
    if (rules.empty() && descriptions.empty()) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out{kEpdSessionManagement, pdu_session_id, pti, kMessageTypeCommand};
    if (!rules.empty()) {
        std::vector<std::uint8_t> value;
        for (const auto& rule : rules) {
            const auto bytes = smf::nas5gsm::encode_qos_rule(rule);
            if (!bytes.has_value()) {
                return std::nullopt;
            }
            value.insert(value.end(), bytes->begin(), bytes->end());
        }
        if (!put_tlv_e(out, kIeiAuthorizedQosRules, value)) {
            return std::nullopt;
        }
    }
    if (!descriptions.empty()) {
        std::vector<std::uint8_t> value;
        for (const auto& d : descriptions) {
            const auto bytes = smf::nas5gsm::encode_qos_flow_description(d);
            if (!bytes.has_value()) {
                return std::nullopt;
            }
            value.insert(value.end(), bytes->begin(), bytes->end());
        }
        if (!put_tlv_e(out, kIeiAuthorizedQosFlowDescriptions, value)) {
            return std::nullopt;
        }
    }
    return out;
}

std::vector<std::uint8_t>
encode_modify_request_transfer(const std::vector<smf::n2::QosFlowSetup>& flows) {
    if (flows.empty()) {
        return {};
    }
    PDUSessionResourceModifyRequestTransfer_t transfer{};
    QosFlowAddOrModifyRequestList_t list{};
    bool encoded = true;
    for (const auto& flow : flows) {
        auto* item = static_cast<QosFlowAddOrModifyRequestItem_t*>(
            std::calloc(1, sizeof(QosFlowAddOrModifyRequestItem_t)));
        item->qosFlowIdentifier = flow.qfi & 0x3F;
        encoded =
            fill_qos_parameters(::ngap::ensure(item->qosFlowLevelQosParameters), flow) && encoded;
        ASN_SEQUENCE_ADD(&list.list, item);
    }
    if (!encoded) {
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_QosFlowAddOrModifyRequestList, &list);
        return {};
    }
    ::ngap::add_ie(transfer.protocolIEs,
                   ::ngap::make_ie(kIdQosFlowAddOrModifyRequestList,
                                   Criticality_reject,
                                   &asn_DEF_QosFlowAddOrModifyRequestList,
                                   &list));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_QosFlowAddOrModifyRequestList, &list);
    auto bytes = ::ngap::encode_value(&asn_DEF_PDUSessionResourceModifyRequestTransfer, &transfer);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceModifyRequestTransfer, &transfer);
    return bytes;
}

std::optional<UeAnswer> decode_ue_answer(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() < 4 || bytes[0] != kEpdSessionManagement) {
        return std::nullopt;
    }
    UeAnswer answer;
    answer.pdu_session_id = bytes[1];
    answer.pti = bytes[2];
    if (bytes[3] == kMessageTypeComplete) {
        answer.complete = true;
        return answer;
    }
    if (bytes[3] == kMessageTypeCommandReject && bytes.size() >= 5) {
        answer.cause = bytes[4];
        return answer;
    }
    return std::nullopt;
}

namespace {

void put(std::vector<std::uint8_t>& out,
         pfcp_core::IeType type,
         const std::vector<std::uint8_t>& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

std::uint64_t kbps(std::uint64_t bps) {
    return bps / 1000; // pcc_flows.cpp's rounding, so establishment and modification QERs agree
}

} // namespace

tl::expected<Plan, std::string> plan_added_flows(const std::vector<smf::pcc::SdfFlow>& existing,
                                                 std::vector<smf::pcc::SdfFlow> candidates,
                                                 std::uint8_t default_qfi,
                                                 std::uint8_t pdu_session_id) {
    Plan plan;
    plan.first_index = existing.size();
    std::set<std::string> installed;
    std::set<std::uint8_t> used_qfi{default_qfi};
    for (const auto& f : existing) {
        installed.insert(f.pcc_rule_id);
        used_qfi.insert(f.qos.qfi);
    }
    for (auto& flow : candidates) {
        if (installed.contains(flow.pcc_rule_id)) {
            continue;
        }
        const auto index = plan.first_index + plan.added.size();
        if (index >= smf::pcc::kMaxFlows) {
            return tl::unexpected("more than " + std::to_string(smf::pcc::kMaxFlows) +
                                  " SDF flows on one PDU session");
        }
        std::uint8_t qfi = flow.qos.qfi;
        for (std::uint8_t candidate = 1; qfi == 0 || used_qfi.contains(qfi); ++candidate) {
            if (candidate > 63) {
                return tl::unexpected(std::string("no free QFI on the PDU session"));
            }
            qfi = candidate;
        }
        used_qfi.insert(qfi);
        flow.qos.qfi = qfi;
        flow.uplink_pdr_id = static_cast<std::uint16_t>(smf::pcc::kFirstUplinkPdrId + index);
        flow.downlink_pdr_id = static_cast<std::uint16_t>(smf::pcc::kFirstDownlinkPdrId + index);
        flow.qer_id = static_cast<std::uint32_t>(smf::pcc::kFirstQerId + index);
        flow.urr_id = static_cast<std::uint32_t>(smf::pcc::kFirstUrrId + index);
        installed.insert(flow.pcc_rule_id);
        plan.added.push_back(std::move(flow));
    }
    if (plan.added.empty()) {
        return plan;
    }
    std::vector<smf::nas5gsm::QosRule> rules;
    std::vector<smf::nas5gsm::QosFlowDescription> descriptions;
    std::vector<smf::n2::QosFlowSetup> n2_flows;
    for (std::size_t i = 0; i < plan.added.size(); ++i) {
        const auto& flow = plan.added[i];
        rules.push_back(smf::pcc::nas_qos_rule(flow, plan.first_index + i));
        descriptions.push_back(smf::pcc::nas_qos_flow_description(flow));
        n2_flows.push_back(flow.qos);
    }
    auto command = encode_command(pdu_session_id, kNoPtiAssigned, rules, descriptions);
    if (!command.has_value()) {
        return tl::unexpected(
            std::string("a UE QoS rule cannot express the PCC rule's flow description"));
    }
    plan.n1_command = std::move(*command);
    plan.n2_transfer = encode_modify_request_transfer(n2_flows);
    if (plan.n2_transfer.empty()) {
        return tl::unexpected(
            std::string("the PDU Session Resource Modify Request Transfer did not encode"));
    }
    return plan;
}

std::vector<std::uint8_t>
n4_modification_ies(const std::vector<smf::pcc::SdfFlow>& flows,
                    std::uint32_t ul_teid,
                    std::array<std::uint8_t, 4> ul_ipv4,
                    std::optional<std::array<std::uint8_t, 4>> ue_ipv4,
                    const std::map<std::int64_t, std::uint64_t>& granted_octets) {
    std::vector<std::uint8_t> ies;
    for (const auto& flow : flows) {
        const bool with_urr = flow.online && flow.rating_group.has_value() &&
                              granted_octets.contains(*flow.rating_group);
        for (const bool uplink : {true, false}) {
            std::vector<std::uint8_t> pdi;
            put(pdi,
                pfcp_core::IeType::SourceInterface,
                pfcp_core::encode_source_interface(uplink ? pfcp_core::InterfaceValue::Access
                                                          : pfcp_core::InterfaceValue::Core));
            if (uplink) {
                put(pdi,
                    pfcp_core::IeType::FTeid,
                    pfcp_core::encode_f_teid_allocated_ipv4(ul_teid, ul_ipv4));
            }
            if (ue_ipv4.has_value()) {
                put(pdi,
                    pfcp_core::IeType::UeIpAddress,
                    pfcp_core::encode_ue_ip_address_ipv4(*ue_ipv4, /*destination=*/!uplink));
            }
            for (const auto& description : flow.flow_descriptions) {
                pfcp_core::SdfFilter filter;
                filter.flow_description = description;
                put(pdi, pfcp_core::IeType::SdfFilter, pfcp_core::encode_sdf_filter(filter));
            }
            if (uplink) {
                put(pdi, pfcp_core::IeType::Qfi, pfcp_core::encode_qfi(flow.qos.qfi));
            }
            std::vector<std::uint8_t> pdr;
            put(pdr,
                pfcp_core::IeType::PdrId,
                pfcp_core::encode_pdr_id(uplink ? flow.uplink_pdr_id : flow.downlink_pdr_id));
            put(pdr, pfcp_core::IeType::Precedence, pfcp_core::encode_precedence(flow.precedence));
            put(pdr, pfcp_core::IeType::Pdi, pdi);
            put(pdr,
                pfcp_core::IeType::FarId,
                pfcp_core::encode_far_id(uplink ? smf::pcc::kUplinkFarId
                                                : smf::pcc::kDownlinkFarId));
            if (with_urr) {
                put(pdr, pfcp_core::IeType::UrrId, pfcp_core::encode_urr_id(flow.urr_id));
            }
            put(pdr, pfcp_core::IeType::QerId, pfcp_core::encode_qer_id(flow.qer_id));
            put(ies, pfcp_core::IeType::CreatePdr, pdr);
        }
        std::vector<std::uint8_t> qer;
        put(qer, pfcp_core::IeType::QerId, pfcp_core::encode_qer_id(flow.qer_id));
        put(qer, pfcp_core::IeType::GateStatus, pfcp_core::encode_gate_status({}));
        if (flow.mbr_ul_bps.has_value() || flow.mbr_dl_bps.has_value()) {
            pfcp_core::Mbr mbr{};
            mbr.ul_kbps = kbps(flow.mbr_ul_bps.value_or(0));
            mbr.dl_kbps = kbps(flow.mbr_dl_bps.value_or(0));
            put(qer, pfcp_core::IeType::Mbr, pfcp_core::encode_mbr(mbr));
        }
        put(qer, pfcp_core::IeType::Qfi, pfcp_core::encode_qfi(flow.qos.qfi));
        put(ies, pfcp_core::IeType::CreateQer, qer);
        if (with_urr) {
            const auto quota = granted_octets.at(*flow.rating_group);
            std::vector<std::uint8_t> urr;
            put(urr, pfcp_core::IeType::UrrId, pfcp_core::encode_urr_id(flow.urr_id));
            put(urr,
                pfcp_core::IeType::MeasurementMethod,
                pfcp_core::encode_measurement_method_volume());
            put(urr,
                pfcp_core::IeType::ReportingTriggers,
                pfcp_core::encode_reporting_triggers_volume());
            put(urr,
                pfcp_core::IeType::VolumeThreshold,
                pfcp_core::encode_volume_total(smf::pcc::volume_threshold(quota)));
            put(urr, pfcp_core::IeType::VolumeQuota, pfcp_core::encode_volume_total(quota));
            put(ies, pfcp_core::IeType::CreateUrr, urr);
        }
    }
    return ies;
}

} // namespace smf::modification
