#include "handover_messages.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "ngap_core/ngap_codec.hpp"
#include "ngap_nssai.hpp"

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <Cause.h>
#include <GUAMI.h>
#include <GlobalGNB-ID.h>
#include <GlobalRANNodeID.h>
#include <HandoverPreparationUnsuccessfulTransfer.h>
#include <HandoverType.h>
#include <InitiatingMessage.h>
#include <NGAP-PDU.h>
#include <PDUSessionResourceAdmittedItem.h>
#include <PDUSessionResourceAdmittedList.h>
#include <PDUSessionResourceFailedToSetupItemHOAck.h>
#include <PDUSessionResourceFailedToSetupItemPSReq.h>
#include <PDUSessionResourceFailedToSetupListHOAck.h>
#include <PDUSessionResourceFailedToSetupListPSReq.h>
#include <PDUSessionResourceHandoverItem.h>
#include <PDUSessionResourceHandoverList.h>
#include <PDUSessionResourceItemHORqd.h>
#include <PDUSessionResourceListHORqd.h>
#include <PDUSessionResourceReleasedItemPSAck.h>
#include <PDUSessionResourceReleasedItemPSFail.h>
#include <PDUSessionResourceReleasedListPSAck.h>
#include <PDUSessionResourceReleasedListPSFail.h>
#include <PDUSessionResourceSetupItemHOReq.h>
#include <PDUSessionResourceSetupListHOReq.h>
#include <PDUSessionResourceSwitchedItem.h>
#include <PDUSessionResourceSwitchedList.h>
#include <PDUSessionResourceToBeSwitchedDLItem.h>
#include <PDUSessionResourceToBeSwitchedDLList.h>
#include <PDUSessionResourceToReleaseItemHOCmd.h>
#include <PDUSessionResourceToReleaseListHOCmd.h>
#include <PathSwitchRequestUnsuccessfulTransfer.h>
#include <RAN-UE-NGAP-ID.h>
#include <SecurityContext.h>
#include <SourceToTarget-TransparentContainer.h>
#include <SuccessfulOutcome.h>
#include <TargetID.h>
#include <TargetRANNodeID.h>
#include <TargetToSource-TransparentContainer.h>
#include <UE-NGAP-ID-pair.h>
#include <UE-NGAP-IDs.h>
#include <UEAggregateMaximumBitRate.h>
#include <UESecurityCapabilities.h>
#include <UnsuccessfulOutcome.h>
}

namespace amf::ngap {

namespace {

// ProtocolIE-ID and ProcedureCode values of TS 38.413 9.4.7.
enum IeId : long {
    kAllowedNssai = 0,
    kAmfUeNgapId = 10,
    kCause = 15,
    kGuami = 28,
    kHandoverType = 29,
    kAdmittedList = 53,
    kFailedToSetupListHoAck = 56,
    kFailedToSetupListPsReq = 57,
    kHandoverList = 59,
    kListHoRqd = 61,
    kReleasedListPsAck = 68,
    kReleasedListPsFail = 69,
    kSetupListHoReq = 73,
    kToBeSwitchedDlList = 76,
    kSwitchedList = 77,
    kToReleaseListHoCmd = 78,
    kRanUeNgapId = 85,
    kSecurityContext = 93,
    kSourceAmfUeNgapId = 100,
    kSourceToTarget = 101,
    kTargetId = 105,
    kTargetToSource = 106,
    kUeAggregateMaximumBitRate = 110,
    kUeNgapIds = 114,
    kUeSecurityCapabilities = 119,
    kUserLocationInformation = 121,
};
enum Procedure : long {
    kErrorIndication = 9,
    kHandoverCancel = 10,
    kHandoverPreparation = 12,
    kHandoverResourceAllocation = 13,
    kPathSwitchRequest = 25,
    kUeContextRelease = 41,
};

using Container = ConcreteProtocolIE_Container_t;

template <typename T> T* make() {
    return static_cast<T*>(std::calloc(1, sizeof(T)));
}

void set(OCTET_STRING_t& out, const std::uint8_t* data, std::size_t size) {
    OCTET_STRING_fromBuf(&out, reinterpret_cast<const char*>(data), static_cast<int>(size));
}

void set_bits(BIT_STRING_t& out, const std::uint8_t* data, std::size_t size) {
    out.buf = static_cast<std::uint8_t*>(std::malloc(size));
    std::memcpy(out.buf, data, size);
    out.size = size;
    out.bits_unused = 0;
}

void set_bits(BIT_STRING_t& out, unsigned long value, std::size_t bits) {
    const std::size_t size = (bits + 7) / 8;
    out.buf = static_cast<std::uint8_t*>(std::calloc(size, 1));
    out.size = size;
    out.bits_unused = static_cast<int>(size * 8 - bits);
    const auto shifted = value << out.bits_unused;
    for (std::size_t i = 0; i < size; ++i) {
        out.buf[size - 1 - i] = static_cast<std::uint8_t>(shifted >> (8 * i));
    }
}

// --- reading ---

template <typename T> auto owned(void* decoded, const asn_TYPE_descriptor_t& type) {
    const auto free = [&type](T* p) { ASN_STRUCT_FREE(type, p); };
    return std::unique_ptr<T, decltype(free)>(static_cast<T*>(decoded), free);
}

template <typename T> auto read(const Container* ies, long id, const asn_TYPE_descriptor_t& type) {
    const auto* ie = ::ngap::find_ie(ies, id);
    return owned<T>(ie == nullptr ? nullptr : ::ngap::decode_ie_value(&type, *ie), type);
}

// An IE's value as it came, once it has shown to be one of its type.
Bytes read_raw(const Container* ies, long id, const asn_TYPE_descriptor_t& type) {
    const auto* ie = ::ngap::find_ie(ies, id);
    if (ie == nullptr || read<void>(ies, id, type) == nullptr) {
        return {};
    }
    return {ie->value.buf, ie->value.buf + ie->value.size};
}

std::optional<std::uint64_t> read_amf_ue_id(const Container* ies, long id = kAmfUeNgapId) {
    const auto value = read<AMF_UE_NGAP_ID_t>(ies, id, asn_DEF_AMF_UE_NGAP_ID);
    unsigned long out = 0;
    if (value == nullptr || asn_INTEGER2ulong(value.get(), &out) != 0) {
        return std::nullopt;
    }
    return out;
}

std::optional<std::uint32_t> read_ran_ue_id(const Container* ies) {
    const auto value = read<RAN_UE_NGAP_ID_t>(ies, kRanUeNgapId, asn_DEF_RAN_UE_NGAP_ID);
    return value == nullptr ? std::nullopt : std::optional(static_cast<std::uint32_t>(*value));
}

std::optional<UeIds> read_ue(const Container* ies) {
    const auto amf_ue_id = read_amf_ue_id(ies);
    const auto ran_ue_id = read_ran_ue_id(ies);
    if (!amf_ue_id.has_value() || !ran_ue_id.has_value()) {
        return std::nullopt;
    }
    return UeIds{*amf_ue_id, *ran_ue_id};
}

template <typename List, typename Item>
std::vector<SessionTransfer> read_sessions(const Container* ies,
                                           long id,
                                           const asn_TYPE_descriptor_t& type,
                                           OCTET_STRING_t Item::*transfer) {
    std::vector<SessionTransfer> out;
    const auto list = read<List>(ies, id, type);
    for (int i = 0; list != nullptr && i < list->list.count; ++i) {
        const auto* item = list->list.array[i];
        const auto& bytes = item->*transfer;
        SessionTransfer session;
        session.pdu_session_id = item->pDUSessionID;
        session.transfer.assign(bytes.buf, bytes.buf + bytes.size);
        out.push_back(std::move(session));
    }
    return out;
}

// --- writing ---

template <typename T>
void add(Container*& ies,
         long id,
         Criticality_t criticality,
         const asn_TYPE_descriptor_t& type,
         T value) {
    ::ngap::add_ie(ies, ::ngap::make_ie(id, criticality, &type, &value));
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &value);
}

void add_raw(Container*& ies, long id, Criticality_t criticality, const Bytes& value) {
    ConcreteProtocolIE_Field_t ie{};
    ie.id = id;
    ie.criticality = criticality;
    set(ie.value, value.data(), value.size());
    ::ngap::add_ie(ies, ie);
}

void add_ids(Container*& ies,
             std::uint64_t amf_ue_id,
             std::optional<std::uint32_t> ran_ue_id,
             Criticality_t criticality) {
    AMF_UE_NGAP_ID_t id{};
    asn_ulong2INTEGER(&id, amf_ue_id);
    add(ies, kAmfUeNgapId, criticality, asn_DEF_AMF_UE_NGAP_ID, id);
    if (ran_ue_id.has_value()) {
        add(ies,
            kRanUeNgapId,
            criticality,
            asn_DEF_RAN_UE_NGAP_ID,
            static_cast<RAN_UE_NGAP_ID_t>(*ran_ue_id));
    }
}

// The lists have at least one entry (SIZE(1..)): an empty one is left out.
template <typename List, typename Item>
void add_sessions(Container*& ies,
                  long id,
                  const asn_TYPE_descriptor_t& type,
                  OCTET_STRING_t Item::*transfer,
                  const std::vector<SessionTransfer>& sessions) {
    if (sessions.empty()) {
        return;
    }
    List list{};
    for (const auto& session : sessions) {
        auto* item = make<Item>();
        item->pDUSessionID = session.pdu_session_id;
        set(item->*transfer, session.transfer.data(), session.transfer.size());
        ASN_SEQUENCE_ADD(&list.list, item);
    }
    add(ies, id, Criticality_ignore, type, list);
}

void add_capabilities(Container*& ies, const UeSecurityCapabilityBits& bits) {
    UESecurityCapabilities_t out{};
    set_bits(out.nRencryptionAlgorithms, bits.nr_encryption.data(), 2);
    set_bits(out.nRintegrityProtectionAlgorithms, bits.nr_integrity.data(), 2);
    set_bits(out.eUTRAencryptionAlgorithms, bits.eutra_encryption.data(), 2);
    set_bits(out.eUTRAintegrityProtectionAlgorithms, bits.eutra_integrity.data(), 2);
    add(ies, kUeSecurityCapabilities, Criticality_reject, asn_DEF_UESecurityCapabilities, out);
}

void add_keys(Container*& ies, const AsKeys& keys) {
    SecurityContext_t out{};
    out.nextHopChainingCount = keys.ncc;
    set_bits(out.nextHopNH, keys.nh.data(), keys.nh.size());
    add(ies, kSecurityContext, Criticality_reject, asn_DEF_SecurityContext, out);
}

void add_allowed_nssai(Container*& ies, const Nssai& allowed) {
    AllowedNSSAI_t out{};
    set_allowed_nssai(out, allowed);
    add(ies, kAllowedNssai, Criticality_reject, asn_DEF_AllowedNSSAI, out);
}

Bytes finish(NGAP_PDU_t& pdu) {
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

InitiatingMessage_t& initiating(NGAP_PDU_t& pdu, long procedure, Criticality_t criticality) {
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = make<InitiatingMessage_t>();
    pdu.choice.initiatingMessage->procedureCode = procedure;
    pdu.choice.initiatingMessage->criticality = criticality;
    return *pdu.choice.initiatingMessage;
}

SuccessfulOutcome_t& successful(NGAP_PDU_t& pdu, long procedure) {
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    pdu.choice.successfulOutcome = make<SuccessfulOutcome_t>();
    pdu.choice.successfulOutcome->procedureCode = procedure;
    pdu.choice.successfulOutcome->criticality = Criticality_reject;
    return *pdu.choice.successfulOutcome;
}

UnsuccessfulOutcome_t& unsuccessful(NGAP_PDU_t& pdu, long procedure) {
    pdu.present = NGAP_PDU_PR_unsuccessfulOutcome;
    pdu.choice.unsuccessfulOutcome = make<UnsuccessfulOutcome_t>();
    pdu.choice.unsuccessfulOutcome->procedureCode = procedure;
    pdu.choice.unsuccessfulOutcome->criticality = Criticality_reject;
    return *pdu.choice.unsuccessfulOutcome;
}

template <typename Transfer>
Bytes cause_transfer(const asn_TYPE_descriptor_t& type, long radio_network) {
    Transfer transfer{};
    transfer.cause = make<Cause_t>();
    transfer.cause->present = Cause_PR_radioNetwork;
    transfer.cause->choice.radioNetwork = radio_network;
    auto bytes = ::ngap::encode_value(&type, &transfer);
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &transfer);
    return bytes;
}

} // namespace

Bytes radio_network_cause(long value) {
    Cause_t cause{};
    cause.present = Cause_PR_radioNetwork;
    cause.choice.radioNetwork = value;
    return ::ngap::encode_value(&asn_DEF_Cause, &cause);
}

Bytes protocol_semantic_error() {
    Cause_t cause{};
    cause.present = Cause_PR_protocol;
    cause.choice.protocol = CauseProtocol_semantic_error;
    return ::ngap::encode_value(&asn_DEF_Cause, &cause);
}

Bytes nas_normal_release() {
    Cause_t cause{};
    cause.present = Cause_PR_nas;
    cause.choice.nas = CauseNas_normal_release;
    return ::ngap::encode_value(&asn_DEF_Cause, &cause);
}

std::optional<HandoverRequired> parse_handover_required(const InitiatingMessage& msg) {
    const auto* ies = msg.value.choice.HandoverRequired.protocolIEs;
    const auto ue = read_ue(ies);
    const auto target = read<TargetID_t>(ies, kTargetId, asn_DEF_TargetID);
    if (!ue.has_value() || target == nullptr) {
        return std::nullopt;
    }
    HandoverRequired out;
    out.amf_ue_id = ue->amf_ue_id;
    out.ran_ue_id = ue->ran_ue_id;
    out.type = read_raw(ies, kHandoverType, asn_DEF_HandoverType);
    out.cause = read_raw(ies, kCause, asn_DEF_Cause);
    out.source_to_target =
        read_raw(ies, kSourceToTarget, asn_DEF_SourceToTarget_TransparentContainer);
    out.sessions = read_sessions<PDUSessionResourceListHORqd_t>(
        ies,
        kListHoRqd,
        asn_DEF_PDUSessionResourceListHORqd,
        &PDUSessionResourceItemHORqd_t::handoverRequiredTransfer);
    if (out.type.empty() || out.cause.empty() || out.source_to_target.empty() ||
        out.sessions.empty()) {
        return std::nullopt;
    }
    if (target->present == TargetID_PR_targetRANNodeID &&
        target->choice.targetRANNodeID != nullptr) {
        const auto* node = target->choice.targetRANNodeID->globalRANNodeID;
        if (node != nullptr && node->present == GlobalRANNodeID_PR_globalGNB_ID) {
            out.target_gnb_id =
                ::ngap::encode_value(&asn_DEF_GlobalGNB_ID, node->choice.globalGNB_ID);
        }
    }
    return out;
}

Bytes encode_handover_request(const HandoverRequest& in) {
    NGAP_PDU_t pdu{};
    auto& msg = initiating(pdu, kHandoverResourceAllocation, Criticality_reject);
    msg.value.present = InitiatingMessage__value_PR_HandoverRequest;
    auto*& ies = msg.value.choice.HandoverRequest.protocolIEs;
    add_ids(ies, in.amf_ue_id, std::nullopt, Criticality_reject);
    add_raw(ies, kHandoverType, Criticality_reject, in.type);
    add_raw(ies, kCause, Criticality_ignore, in.cause);
    UEAggregateMaximumBitRate_t ambr{};
    asn_ulong2INTEGER(&ambr.uEAggregateMaximumBitRateDL, kLabUeAmbrDlBitsPerSecond);
    asn_ulong2INTEGER(&ambr.uEAggregateMaximumBitRateUL, kLabUeAmbrUlBitsPerSecond);
    add(ies,
        kUeAggregateMaximumBitRate,
        Criticality_reject,
        asn_DEF_UEAggregateMaximumBitRate,
        ambr);
    if (in.security_capabilities.has_value()) {
        add_capabilities(ies, *in.security_capabilities);
    }
    add_keys(ies, in.keys);
    PDUSessionResourceSetupListHOReq_t sessions{};
    for (const auto& session : in.sessions) {
        auto* item = make<PDUSessionResourceSetupItemHOReq_t>();
        item->pDUSessionID = session.pdu_session_id;
        set_s_nssai(::ngap::ensure(item->s_NSSAI), session.s_nssai);
        set(item->handoverRequestTransfer, session.transfer.data(), session.transfer.size());
        ASN_SEQUENCE_ADD(&sessions.list, item);
    }
    add(ies,
        kSetupListHoReq,
        Criticality_reject,
        asn_DEF_PDUSessionResourceSetupListHOReq,
        sessions);
    add_allowed_nssai(ies, in.allowed_nssai);
    GUAMI_t guami{};
    set(guami.pLMNIdentity, in.plmn.data(), in.plmn.size());
    set_bits(guami.aMFRegionID, in.amf_region_id, 8);
    set_bits(guami.aMFSetID, in.amf_set_id, 10);
    set_bits(guami.aMFPointer, in.amf_pointer, 6);
    add(ies, kGuami, Criticality_reject, asn_DEF_GUAMI, guami);
    add_raw(ies, kSourceToTarget, Criticality_reject, in.source_to_target);
    if (in.time.has_value()) {
        add_access_time(ies, *in.time);
    }
    add_v2x(ies, in.v2x);
    return finish(pdu);
}

std::optional<HandoverReply> parse_handover_reply(const Bytes& bytes) {
    const auto pdu = owned<NGAP_PDU_t>(::ngap::decode_pdu(bytes), asn_DEF_NGAP_PDU);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    HandoverReply out;
    if (pdu->present == NGAP_PDU_PR_unsuccessfulOutcome &&
        pdu->choice.unsuccessfulOutcome->procedureCode == kHandoverResourceAllocation) {
        const auto* ies = pdu->choice.unsuccessfulOutcome->value.choice.HandoverFailure.protocolIEs;
        const auto amf_ue_id = read_amf_ue_id(ies);
        if (!amf_ue_id.has_value()) {
            return std::nullopt;
        }
        out.amf_ue_id = *amf_ue_id;
        out.cause = read_raw(ies, kCause, asn_DEF_Cause);
        return out;
    }
    if (pdu->present != NGAP_PDU_PR_successfulOutcome ||
        pdu->choice.successfulOutcome->procedureCode != kHandoverResourceAllocation) {
        return std::nullopt;
    }
    const auto* ies =
        pdu->choice.successfulOutcome->value.choice.HandoverRequestAcknowledge.protocolIEs;
    const auto ue = read_ue(ies);
    if (!ue.has_value()) {
        return std::nullopt;
    }
    out.amf_ue_id = ue->amf_ue_id;
    out.ran_ue_id = ue->ran_ue_id;
    out.admitted = read_sessions<PDUSessionResourceAdmittedList_t>(
        ies,
        kAdmittedList,
        asn_DEF_PDUSessionResourceAdmittedList,
        &PDUSessionResourceAdmittedItem_t::handoverRequestAcknowledgeTransfer);
    out.failed = read_sessions<PDUSessionResourceFailedToSetupListHOAck_t>(
        ies,
        kFailedToSetupListHoAck,
        asn_DEF_PDUSessionResourceFailedToSetupListHOAck,
        &PDUSessionResourceFailedToSetupItemHOAck_t::
            handoverResourceAllocationUnsuccessfulTransfer);
    out.target_to_source =
        read_raw(ies, kTargetToSource, asn_DEF_TargetToSource_TransparentContainer);
    // Without its mandatory container it is a failure of the target.
    out.accepted = !out.target_to_source.empty() && !out.admitted.empty();
    return out;
}

Bytes encode_handover_command(const HandoverCommand& in) {
    NGAP_PDU_t pdu{};
    auto& msg = successful(pdu, kHandoverPreparation);
    msg.value.present = SuccessfulOutcome__value_PR_HandoverCommand;
    auto*& ies = msg.value.choice.HandoverCommand.protocolIEs;
    add_ids(ies, in.amf_ue_id, in.ran_ue_id, Criticality_reject);
    add_raw(ies, kHandoverType, Criticality_reject, in.type);
    add_sessions<PDUSessionResourceHandoverList_t>(
        ies,
        kHandoverList,
        asn_DEF_PDUSessionResourceHandoverList,
        &PDUSessionResourceHandoverItem_t::handoverCommandTransfer,
        in.sessions);
    add_sessions<PDUSessionResourceToReleaseListHOCmd_t>(
        ies,
        kToReleaseListHoCmd,
        asn_DEF_PDUSessionResourceToReleaseListHOCmd,
        &PDUSessionResourceToReleaseItemHOCmd_t::handoverPreparationUnsuccessfulTransfer,
        in.to_release);
    add_raw(ies, kTargetToSource, Criticality_reject, in.target_to_source);
    return finish(pdu);
}

Bytes encode_handover_preparation_failure(std::uint64_t amf_ue_id,
                                          std::uint32_t ran_ue_id,
                                          const Bytes& cause) {
    NGAP_PDU_t pdu{};
    auto& msg = unsuccessful(pdu, kHandoverPreparation);
    msg.value.present = UnsuccessfulOutcome__value_PR_HandoverPreparationFailure;
    auto*& ies = msg.value.choice.HandoverPreparationFailure.protocolIEs;
    add_ids(ies, amf_ue_id, ran_ue_id, Criticality_ignore);
    add_raw(ies, kCause, Criticality_ignore, cause);
    return finish(pdu);
}

std::optional<UeIds> parse_handover_notify(const InitiatingMessage& msg) {
    const auto* ies = msg.value.choice.HandoverNotify.protocolIEs;
    return ::ngap::find_ie(ies, kUserLocationInformation) == nullptr ? std::nullopt : read_ue(ies);
}

std::optional<UeIds> parse_handover_cancel(const InitiatingMessage& msg) {
    const auto* ies = msg.value.choice.HandoverCancel.protocolIEs;
    return read_raw(ies, kCause, asn_DEF_Cause).empty() ? std::nullopt : read_ue(ies);
}

Bytes encode_handover_cancel_acknowledge(const UeIds& ue) {
    NGAP_PDU_t pdu{};
    auto& msg = successful(pdu, kHandoverCancel);
    msg.value.present = SuccessfulOutcome__value_PR_HandoverCancelAcknowledge;
    add_ids(msg.value.choice.HandoverCancelAcknowledge.protocolIEs,
            ue.amf_ue_id,
            ue.ran_ue_id,
            Criticality_ignore);
    return finish(pdu);
}

std::optional<PathSwitchRequest> parse_path_switch_request(const InitiatingMessage& msg) {
    const auto* ies = msg.value.choice.PathSwitchRequest.protocolIEs;
    const auto amf_ue_id = read_amf_ue_id(ies, kSourceAmfUeNgapId);
    const auto ran_ue_id = read_ran_ue_id(ies);
    const auto caps = read<UESecurityCapabilities_t>(
        ies, kUeSecurityCapabilities, asn_DEF_UESecurityCapabilities);
    if (!amf_ue_id.has_value() || !ran_ue_id.has_value() || caps == nullptr ||
        ::ngap::find_ie(ies, kUserLocationInformation) == nullptr) {
        return std::nullopt;
    }
    PathSwitchRequest out;
    out.amf_ue_id = *amf_ue_id;
    out.ran_ue_id = *ran_ue_id;
    const auto bits = [](const BIT_STRING_t& from, std::array<std::uint8_t, 2>& to) {
        std::copy_n(from.buf, std::min<std::size_t>(from.size, to.size()), to.begin());
    };
    bits(caps->nRencryptionAlgorithms, out.security_capabilities.nr_encryption);
    bits(caps->nRintegrityProtectionAlgorithms, out.security_capabilities.nr_integrity);
    bits(caps->eUTRAencryptionAlgorithms, out.security_capabilities.eutra_encryption);
    bits(caps->eUTRAintegrityProtectionAlgorithms, out.security_capabilities.eutra_integrity);
    out.sessions = read_sessions<PDUSessionResourceToBeSwitchedDLList_t>(
        ies,
        kToBeSwitchedDlList,
        asn_DEF_PDUSessionResourceToBeSwitchedDLList,
        &PDUSessionResourceToBeSwitchedDLItem_t::pathSwitchRequestTransfer);
    if (out.sessions.empty()) {
        return std::nullopt;
    }
    out.failed = read_sessions<PDUSessionResourceFailedToSetupListPSReq_t>(
        ies,
        kFailedToSetupListPsReq,
        asn_DEF_PDUSessionResourceFailedToSetupListPSReq,
        &PDUSessionResourceFailedToSetupItemPSReq_t::pathSwitchRequestSetupFailedTransfer);
    return out;
}

Bytes encode_path_switch_acknowledge(const PathSwitchAcknowledge& in) {
    NGAP_PDU_t pdu{};
    auto& msg = successful(pdu, kPathSwitchRequest);
    msg.value.present = SuccessfulOutcome__value_PR_PathSwitchRequestAcknowledge;
    auto*& ies = msg.value.choice.PathSwitchRequestAcknowledge.protocolIEs;
    add_ids(ies, in.ue.amf_ue_id, in.ue.ran_ue_id, Criticality_ignore);
    if (in.security_capabilities.has_value()) {
        add_capabilities(ies, *in.security_capabilities);
    }
    add_keys(ies, in.keys);
    add_sessions<PDUSessionResourceSwitchedList_t>(
        ies,
        kSwitchedList,
        asn_DEF_PDUSessionResourceSwitchedList,
        &PDUSessionResourceSwitchedItem_t::pathSwitchRequestAcknowledgeTransfer,
        in.switched);
    add_sessions<PDUSessionResourceReleasedListPSAck_t>(
        ies,
        kReleasedListPsAck,
        asn_DEF_PDUSessionResourceReleasedListPSAck,
        &PDUSessionResourceReleasedItemPSAck_t::pathSwitchRequestUnsuccessfulTransfer,
        in.released);
    add_allowed_nssai(ies, in.allowed_nssai);
    if (in.time.has_value()) {
        add_access_time(ies, *in.time);
    }
    add_v2x(ies, in.v2x);
    return finish(pdu);
}

Bytes encode_path_switch_failure(const UeIds& ue, const std::vector<SessionTransfer>& released) {
    NGAP_PDU_t pdu{};
    auto& msg = unsuccessful(pdu, kPathSwitchRequest);
    msg.value.present = UnsuccessfulOutcome__value_PR_PathSwitchRequestFailure;
    auto*& ies = msg.value.choice.PathSwitchRequestFailure.protocolIEs;
    add_ids(ies, ue.amf_ue_id, ue.ran_ue_id, Criticality_ignore);
    add_sessions<PDUSessionResourceReleasedListPSFail_t>(
        ies,
        kReleasedListPsFail,
        asn_DEF_PDUSessionResourceReleasedListPSFail,
        &PDUSessionResourceReleasedItemPSFail_t::pathSwitchRequestUnsuccessfulTransfer,
        released);
    return finish(pdu);
}

Bytes path_switch_unsuccessful_transfer(long radio_network) {
    return cause_transfer<PathSwitchRequestUnsuccessfulTransfer_t>(
        asn_DEF_PathSwitchRequestUnsuccessfulTransfer, radio_network);
}

Bytes handover_preparation_unsuccessful_transfer(long radio_network) {
    return cause_transfer<HandoverPreparationUnsuccessfulTransfer_t>(
        asn_DEF_HandoverPreparationUnsuccessfulTransfer, radio_network);
}

Bytes encode_error_indication_unknown_ue(std::uint32_t ran_ue_id) {
    NGAP_PDU_t pdu{};
    auto& msg = initiating(pdu, kErrorIndication, Criticality_ignore);
    msg.value.present = InitiatingMessage__value_PR_ErrorIndication;
    auto*& ies = msg.value.choice.ErrorIndication.protocolIEs;
    add(ies,
        kRanUeNgapId,
        Criticality_ignore,
        asn_DEF_RAN_UE_NGAP_ID,
        static_cast<RAN_UE_NGAP_ID_t>(ran_ue_id));
    add_raw(ies,
            kCause,
            Criticality_ignore,
            radio_network_cause(CauseRadioNetwork_unknown_local_UE_NGAP_ID));
    return finish(pdu);
}

Bytes encode_ue_context_release(std::uint64_t amf_ue_id,
                                std::optional<std::uint32_t> ran_ue_id,
                                const Bytes& cause) {
    NGAP_PDU_t pdu{};
    auto& msg = initiating(pdu, kUeContextRelease, Criticality_reject);
    msg.value.present = InitiatingMessage__value_PR_UEContextReleaseCommand;
    auto*& ies = msg.value.choice.UEContextReleaseCommand.protocolIEs;
    UE_NGAP_IDs_t ids{};
    if (ran_ue_id.has_value()) {
        ids.present = UE_NGAP_IDs_PR_uE_NGAP_ID_pair;
        ids.choice.uE_NGAP_ID_pair = make<UE_NGAP_ID_pair_t>();
        asn_ulong2INTEGER(&ids.choice.uE_NGAP_ID_pair->aMF_UE_NGAP_ID, amf_ue_id);
        ids.choice.uE_NGAP_ID_pair->rAN_UE_NGAP_ID = *ran_ue_id;
    } else {
        ids.present = UE_NGAP_IDs_PR_aMF_UE_NGAP_ID;
        asn_ulong2INTEGER(&ids.choice.aMF_UE_NGAP_ID, amf_ue_id);
    }
    add(ies, kUeNgapIds, Criticality_reject, asn_DEF_UE_NGAP_IDs, ids);
    add_raw(ies, kCause, Criticality_ignore, cause);
    return finish(pdu);
}

} // namespace amf::ngap
