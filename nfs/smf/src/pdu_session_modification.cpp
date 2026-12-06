#include "pdu_session_modification.hpp"

#include <cstdlib>

#include "ngap_core/ngap_codec.hpp"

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

} // namespace smf::modification
