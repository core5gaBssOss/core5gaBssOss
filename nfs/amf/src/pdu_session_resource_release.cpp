#include "pdu_session_resource_release.hpp"

#include <cstdlib>
#include <cstring>

#include "ngap_core/ngap_codec.hpp"

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <Cause.h>
#include <InitiatingMessage.h>
#include <NAS-PDU.h>
#include <NGAP-PDU.h>
#include <PDUSessionResourceReleaseCommand.h>
#include <PDUSessionResourceReleaseCommandTransfer.h>
#include <PDUSessionResourceReleaseResponse.h>
#include <PDUSessionResourceReleasedItemRelRes.h>
#include <PDUSessionResourceReleasedListRelRes.h>
#include <PDUSessionResourceToReleaseItemRelCmd.h>
#include <PDUSessionResourceToReleaseListRelCmd.h>
#include <RAN-UE-NGAP-ID.h>
#include <SuccessfulOutcome.h>
}

namespace amf::ngap {

namespace {

constexpr long kProcedurePduSessionResourceRelease = 28;
constexpr long kIdAmfUeNgapId = 10;
constexpr long kIdRanUeNgapId = 85;
constexpr long kIdNasPdu = 38;
constexpr long kIdToReleaseListRelCmd = 79;
constexpr long kIdReleasedListRelRes = 70;

void set_octets(OCTET_STRING_t& out, const std::uint8_t* data, std::size_t len) {
    out.buf = static_cast<std::uint8_t*>(std::malloc(len == 0 ? 1 : len));
    if (len != 0) {
        std::memcpy(out.buf, data, len);
    }
    out.size = len;
}

std::vector<std::uint8_t> octets(const OCTET_STRING_t& s) {
    if (s.buf == nullptr) {
        return {};
    }
    return {s.buf, s.buf + s.size};
}

} // namespace

std::vector<std::uint8_t> encode_release_command(const ReleaseCommandInput& in) {
    PDUSessionResourceReleaseCommand_t req{};

    AMF_UE_NGAP_ID_t amf_ue_id{};
    asn_ulong2INTEGER(&amf_ue_id, in.amf_ue_id);
    ::ngap::add_ie(
        req.protocolIEs,
        ::ngap::make_ie(kIdAmfUeNgapId, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_ue_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_ue_id);

    RAN_UE_NGAP_ID_t ran_ue_id = in.ran_ue_id;
    ::ngap::add_ie(
        req.protocolIEs,
        ::ngap::make_ie(kIdRanUeNgapId, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_ue_id));

    if (!in.nas_pdu.empty()) {
        NAS_PDU_t nas{};
        set_octets(nas, in.nas_pdu.data(), in.nas_pdu.size());
        ::ngap::add_ie(req.protocolIEs,
                       ::ngap::make_ie(kIdNasPdu, Criticality_ignore, &asn_DEF_NAS_PDU, &nas));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NAS_PDU, &nas);
    }

    PDUSessionResourceToReleaseListRelCmd_t list{};
    auto* item = static_cast<PDUSessionResourceToReleaseItemRelCmd_t*>(
        std::calloc(1, sizeof(PDUSessionResourceToReleaseItemRelCmd_t)));
    item->pDUSessionID = in.pdu_session_id;
    set_octets(item->pDUSessionResourceReleaseCommandTransfer,
               in.release_command_transfer.data(),
               in.release_command_transfer.size());
    ASN_SEQUENCE_ADD(&list.list, item);
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(kIdToReleaseListRelCmd,
                                   Criticality_reject,
                                   &asn_DEF_PDUSessionResourceToReleaseListRelCmd,
                                   &list));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceToReleaseListRelCmd, &list);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcedurePduSessionResourceRelease;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present =
        InitiatingMessage__value_PR_PDUSessionResourceReleaseCommand;
    pdu.choice.initiatingMessage->value.choice.PDUSessionResourceReleaseCommand = req;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::vector<std::uint8_t> normal_release_transfer() {
    PDUSessionResourceReleaseCommandTransfer_t transfer{};
    Cause_t cause{};
    cause.present = Cause_PR_nas;
    cause.choice.nas = CauseNas_normal_release;
    transfer.cause = &cause;
    return ::ngap::encode_value(&asn_DEF_PDUSessionResourceReleaseCommandTransfer, &transfer);
}

std::optional<ReleaseResponse> decode_release_response(const std::vector<std::uint8_t>& pdu_bytes) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    if (pdu->present != NGAP_PDU_PR_successfulOutcome ||
        pdu->choice.successfulOutcome->procedureCode != kProcedurePduSessionResourceRelease ||
        pdu->choice.successfulOutcome->value.present !=
            SuccessfulOutcome__value_PR_PDUSessionResourceReleaseResponse) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return std::nullopt;
    }
    const auto& ies =
        pdu->choice.successfulOutcome->value.choice.PDUSessionResourceReleaseResponse.protocolIEs;
    ReleaseResponse out;
    if (const auto* ie = ::ngap::find_ie(ies, kIdAmfUeNgapId); ie != nullptr) {
        auto* v =
            static_cast<AMF_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *ie));
        if (v != nullptr) {
            long value = -1;
            if (asn_INTEGER2long(v, &value) == 0) {
                out.amf_ue_id = value;
            }
            ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, v);
        }
    }
    if (const auto* ie = ::ngap::find_ie(ies, kIdRanUeNgapId); ie != nullptr) {
        auto* v =
            static_cast<RAN_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ie));
        if (v != nullptr) {
            out.ran_ue_id = static_cast<long>(*v);
            ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, v);
        }
    }
    if (const auto* ie = ::ngap::find_ie(ies, kIdReleasedListRelRes); ie != nullptr) {
        auto* list = static_cast<PDUSessionResourceReleasedListRelRes_t*>(
            ::ngap::decode_ie_value(&asn_DEF_PDUSessionResourceReleasedListRelRes, *ie));
        if (list != nullptr) {
            for (int i = 0; i < list->list.count; ++i) {
                if (const auto* item = list->list.array[i]; item != nullptr) {
                    out.released.push_back(
                        {item->pDUSessionID,
                         octets(item->pDUSessionResourceReleaseResponseTransfer)});
                }
            }
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceReleasedListRelRes, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    if (out.amf_ue_id < 0 || out.ran_ue_id < 0) {
        return std::nullopt;
    }
    return out;
}

} // namespace amf::ngap
