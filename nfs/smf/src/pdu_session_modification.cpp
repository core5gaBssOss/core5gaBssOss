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
#include <Cause.h>
#include <GBR-QosInformation.h>
#include <GTPTunnel.h>
#include <NonDynamic5QIDescriptor.h>
#include <PDUSessionResourceModifyRequestTransfer.h>
#include <QosCharacteristics.h>
#include <QosFlowAddOrModifyRequestItem.h>
#include <QosFlowAddOrModifyRequestList.h>
#include <QosFlowLevelQosParameters.h>
#include <QosFlowListWithCause.h>
#include <QosFlowWithCauseItem.h>
#include <UL-NGU-UP-TNLModifyItem.h>
#include <UL-NGU-UP-TNLModifyList.h>
#include <UPTransportLayerInformation.h>
}

namespace smf::modification {

namespace {

constexpr std::uint8_t kEpdSessionManagement = 0x2E; // TS 24.007 11.2.3.1.1A
constexpr std::uint8_t kIeiAuthorizedQosRules = 0x7A;
constexpr std::uint8_t kIeiAuthorizedQosFlowDescriptions = 0x79;
constexpr long kIdQosFlowAddOrModifyRequestList = 135; // specs/NGAP/ngap-17.9.asn
constexpr long kIdQosFlowToReleaseList = 137;
constexpr long kIdUlNguUpTnlModifyList = 140;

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

void fill_tunnel(UPTransportLayerInformation_t& info, const smf::ulcl::Tunnel& tunnel) {
    auto* gtp = static_cast<GTPTunnel_t*>(std::calloc(1, sizeof(GTPTunnel_t)));
    gtp->gTP_TEID.buf = static_cast<std::uint8_t*>(std::malloc(4));
    gtp->gTP_TEID.size = 4;
    for (int i = 0; i < 4; ++i) {
        gtp->gTP_TEID.buf[i] = static_cast<std::uint8_t>(tunnel.teid >> (24 - 8 * i));
    }
    gtp->transportLayerAddress.buf = static_cast<std::uint8_t*>(std::malloc(4));
    gtp->transportLayerAddress.size = 4;
    std::copy_n(tunnel.ipv4.begin(), 4, gtp->transportLayerAddress.buf);
    info.present = UPTransportLayerInformation_PR_gTPTunnel;
    info.choice.gTPTunnel = gtp;
}

} // namespace

std::optional<std::vector<std::uint8_t>>
encode_command(std::uint8_t pdu_session_id,
               std::uint8_t pti,
               const std::vector<smf::nas5gsm::QosRule>& rules,
               const std::vector<smf::nas5gsm::QosFlowDescription>& descriptions,
               const std::vector<std::uint8_t>& deleted_rule_ids,
               const std::vector<std::uint8_t>& deleted_qfis) {
    if (rules.empty() && descriptions.empty() && deleted_rule_ids.empty() && deleted_qfis.empty()) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out{kEpdSessionManagement, pdu_session_id, pti, kMessageTypeCommand};
    // The UE processes both lists in order (6.3.2.3), so the deletions go first.
    if (!rules.empty() || !deleted_rule_ids.empty()) {
        std::vector<std::uint8_t> value;
        for (const auto id : deleted_rule_ids) {
            const auto bytes = smf::nas5gsm::encode_qos_rule_deletion(id);
            value.insert(value.end(), bytes.begin(), bytes.end());
        }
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
    if (!descriptions.empty() || !deleted_qfis.empty()) {
        std::vector<std::uint8_t> value;
        for (const auto qfi : deleted_qfis) {
            const auto bytes = smf::nas5gsm::encode_qos_flow_description_deletion(qfi);
            value.insert(value.end(), bytes.begin(), bytes.end());
        }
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
encode_modify_request_transfer(const std::vector<smf::n2::QosFlowSetup>& flows,
                               const std::vector<std::uint8_t>& released_qfis,
                               const std::optional<TunnelChange>& tunnel) {
    if (flows.empty() && released_qfis.empty() && !tunnel.has_value()) {
        return {};
    }
    PDUSessionResourceModifyRequestTransfer_t transfer{};
    if (tunnel.has_value()) {
        UL_NGU_UP_TNLModifyList_t list{};
        auto* item = static_cast<UL_NGU_UP_TNLModifyItem_t*>(
            std::calloc(1, sizeof(UL_NGU_UP_TNLModifyItem_t)));
        fill_tunnel(::ngap::ensure(item->uL_NGU_UP_TNLInformation), tunnel->uplink);
        fill_tunnel(::ngap::ensure(item->dL_NGU_UP_TNLInformation), tunnel->gnb);
        ASN_SEQUENCE_ADD(&list.list, item);
        ::ngap::add_ie(transfer.protocolIEs,
                       ::ngap::make_ie(kIdUlNguUpTnlModifyList,
                                       Criticality_reject,
                                       &asn_DEF_UL_NGU_UP_TNLModifyList,
                                       &list));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UL_NGU_UP_TNLModifyList, &list);
    }
    if (!flows.empty()) {
        QosFlowAddOrModifyRequestList_t list{};
        bool encoded = true;
        for (const auto& flow : flows) {
            auto* item = static_cast<QosFlowAddOrModifyRequestItem_t*>(
                std::calloc(1, sizeof(QosFlowAddOrModifyRequestItem_t)));
            item->qosFlowIdentifier = flow.qfi & 0x3F;
            encoded = fill_qos_parameters(::ngap::ensure(item->qosFlowLevelQosParameters), flow) &&
                      encoded;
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
    }
    if (!released_qfis.empty()) {
        QosFlowListWithCause_t list{};
        for (const auto qfi : released_qfis) {
            auto* item = static_cast<QosFlowWithCauseItem_t*>(
                std::calloc(1, sizeof(QosFlowWithCauseItem_t)));
            item->qosFlowIdentifier = qfi & 0x3F;
            auto& cause = ::ngap::ensure(item->cause);
            cause.present = Cause_PR_nas;
            cause.choice.nas = CauseNas_normal_release;
            ASN_SEQUENCE_ADD(&list.list, item);
        }
        ::ngap::add_ie(
            transfer.protocolIEs,
            ::ngap::make_ie(
                kIdQosFlowToReleaseList, Criticality_reject, &asn_DEF_QosFlowListWithCause, &list));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_QosFlowListWithCause, &list);
    }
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

} // namespace

tl::expected<Plan, std::string> plan_modification(const std::vector<smf::pcc::SdfFlow>& existing,
                                                  std::vector<smf::pcc::SdfFlow> released,
                                                  std::vector<smf::pcc::SdfFlow> candidates,
                                                  std::uint8_t default_qfi,
                                                  std::uint8_t pdu_session_id,
                                                  const std::vector<smf::pcc::SdfFlow>& new_rates) {
    Plan plan;
    std::set<std::string> installed;
    std::set<std::uint8_t> used_qfi{default_qfi};
    std::set<std::size_t> used_index;
    for (const auto& f : existing) {
        installed.insert(f.pcc_rule_id);
        used_qfi.insert(f.qos.qfi);
        used_index.insert(smf::pcc::flow_index(f));
    }
    std::vector<std::uint8_t> deleted_rule_ids;
    std::vector<std::uint8_t> deleted_qfis;
    for (const auto& f : released) {
        used_qfi.insert(f.qos.qfi);
        used_index.insert(smf::pcc::flow_index(f));
        deleted_rule_ids.push_back(smf::pcc::nas_qos_rule_id(smf::pcc::flow_index(f)));
        deleted_qfis.push_back(f.qos.qfi);
    }
    plan.released = std::move(released);
    for (auto& flow : candidates) {
        if (installed.contains(flow.pcc_rule_id)) {
            continue;
        }
        std::size_t index = 0;
        while (used_index.contains(index)) {
            ++index;
        }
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
        used_index.insert(index);
        flow.qos.qfi = qfi;
        // ADR-0750: at the anchor UPF a flow added later has a downlink PDR only. At a classifier
        // it needs both (ADR-0883).
        flow.uplink_pdr_id =
            flow.local ? static_cast<std::uint16_t>(smf::pcc::kFirstUplinkPdrId + index) : 0;
        flow.downlink_pdr_id = static_cast<std::uint16_t>(smf::pcc::kFirstDownlinkPdrId + index);
        flow.qer_id = static_cast<std::uint32_t>(smf::pcc::kFirstQerId + index);
        flow.urr_id = static_cast<std::uint32_t>(smf::pcc::kFirstUrrId + index);
        installed.insert(flow.pcc_rule_id);
        plan.added.push_back(std::move(flow));
    }
    std::vector<smf::nas5gsm::QosRule> rules;
    std::vector<smf::nas5gsm::QosFlowDescription> descriptions;
    std::vector<smf::n2::QosFlowSetup> n2_flows;
    for (const auto& flow : new_rates) {
        if (flow.qos.gbr.has_value()) { // the UE and the AN have only the rates of a GBR flow
            descriptions.push_back(smf::pcc::nas_qos_flow_description(flow));
            descriptions.back().modify = true;
            n2_flows.push_back(flow.qos);
        }
    }
    if (plan.empty() && descriptions.empty()) {
        return plan;
    }
    for (const auto& flow : plan.added) {
        rules.push_back(smf::pcc::nas_qos_rule(flow, smf::pcc::flow_index(flow)));
        descriptions.push_back(smf::pcc::nas_qos_flow_description(flow));
        n2_flows.push_back(flow.qos);
    }
    auto command = encode_command(
        pdu_session_id, kNoPtiAssigned, rules, descriptions, deleted_rule_ids, deleted_qfis);
    if (!command.has_value()) {
        return tl::unexpected(
            std::string("a UE QoS rule cannot express the PCC rule's flow description"));
    }
    plan.n1_command = std::move(*command);
    plan.n2_transfer = encode_modify_request_transfer(n2_flows, deleted_qfis);
    plan.n2_flows = std::move(n2_flows);
    plan.n2_released = std::move(deleted_qfis);
    if (plan.n2_transfer.empty()) {
        return tl::unexpected(
            std::string("the PDU Session Resource Modify Request Transfer did not encode"));
    }
    return plan;
}

std::vector<std::uint8_t>
n4_removal_ies(const std::vector<smf::pcc::SdfFlow>& flows,
               bool downlink_installed,
               const std::map<std::int64_t, std::uint64_t>& granted_octets) {
    std::vector<std::uint8_t> ies;
    const auto remove = [&ies](pfcp_core::IeType group,
                               pfcp_core::IeType id_type,
                               const std::vector<std::uint8_t>& id) {
        std::vector<std::uint8_t> value;
        put(value, id_type, id);
        put(ies, group, value);
    };
    for (const auto& flow : flows) {
        if (flow.uplink_pdr_id != 0) {
            remove(pfcp_core::IeType::RemovePdr,
                   pfcp_core::IeType::PdrId,
                   pfcp_core::encode_pdr_id(flow.uplink_pdr_id));
        }
        if (downlink_installed) {
            remove(pfcp_core::IeType::RemovePdr,
                   pfcp_core::IeType::PdrId,
                   pfcp_core::encode_pdr_id(flow.downlink_pdr_id));
        }
        if (flow.online && flow.rating_group.has_value() &&
            granted_octets.contains(*flow.rating_group)) {
            remove(pfcp_core::IeType::RemoveUrr,
                   pfcp_core::IeType::UrrId,
                   pfcp_core::encode_urr_id(flow.urr_id));
        }
        remove(pfcp_core::IeType::RemoveQer,
               pfcp_core::IeType::QerId,
               pfcp_core::encode_qer_id(flow.qer_id));
    }
    return ies;
}

std::vector<std::uint8_t>
n4_modification_ies(const std::vector<smf::pcc::SdfFlow>& flows,
                    const pfcp_core::UeAddresses& ue,
                    const std::map<std::int64_t, std::uint64_t>& granted_octets,
                    const smf::pcc::TimeGrants& time_grants) {
    std::vector<std::uint8_t> ies;
    for (const auto& flow : flows) {
        const bool with_urr = smf::pcc::granted(flow, granted_octets, time_grants);
        if (flow.local) { // ADR-0883
            put(ies,
                pfcp_core::IeType::CreatePdr,
                smf::pcc::uplink_pdr_at_endpoint(flow, with_urr));
        }
        // ADR-0750: downlink only -- see the declaration.
        for (const bool uplink : {false}) {
            std::vector<std::uint8_t> pdi;
            put(pdi,
                pfcp_core::IeType::SourceInterface,
                pfcp_core::encode_source_interface(uplink ? pfcp_core::InterfaceValue::Access
                                                          : pfcp_core::InterfaceValue::Core));
            if (!ue.empty()) {
                put(pdi,
                    pfcp_core::IeType::UeIpAddress,
                    pfcp_core::encode_ue_ip_address(
                        {.ipv4 = ue.ipv4, .ipv6 = ue.ipv6_prefix, .destination = !uplink}));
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
            if (!flow.qos.gbr.has_value()) { // in the Session-AMBR (TS 23.501 5.7.2.6)
                put(pdr,
                    pfcp_core::IeType::QerId,
                    pfcp_core::encode_qer_id(smf::pcc::kSessionQerId));
            }
            put(ies, pfcp_core::IeType::CreatePdr, pdr);
        }
        std::vector<std::uint8_t> qer;
        put(qer, pfcp_core::IeType::QerId, pfcp_core::encode_qer_id(flow.qer_id));
        // ADR-0745: charged online without units: its packets are dropped, not let through
        // uncounted.
        pfcp_core::GateStatus gate{};
        gate.ul_closed = flow.online && !with_urr;
        gate.dl_closed = gate.ul_closed;
        put(qer, pfcp_core::IeType::GateStatus, pfcp_core::encode_gate_status(gate));
        smf::pcc::append_bit_rates(qer, flow);
        put(qer, pfcp_core::IeType::Qfi, pfcp_core::encode_qfi(flow.qos.qfi));
        put(ies, pfcp_core::IeType::CreateQer, qer);
        if (with_urr) {
            const auto rg = *flow.rating_group;
            const auto octets = granted_octets.find(rg);
            const auto seconds = time_grants.seconds.find(rg);
            put(ies,
                pfcp_core::IeType::CreateUrr,
                smf::pcc::urr_body(
                    flow.urr_id,
                    octets != granted_octets.end() ? std::optional(octets->second) : std::nullopt,
                    seconds != time_grants.seconds.end() ? std::optional(seconds->second)
                                                         : std::nullopt,
                    time_grants.inactivity_detection_s));
        }
    }
    return ies;
}

} // namespace smf::modification
