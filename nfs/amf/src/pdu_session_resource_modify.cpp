#include "pdu_session_resource_modify.hpp"

#include <cstdlib>
#include <cstring>

#include "ngap_core/ngap_codec.hpp"

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <InitiatingMessage.h>
#include <NGAP-PDU.h>
#include <PDUSessionResourceFailedToModifyItemModRes.h>
#include <PDUSessionResourceFailedToModifyListModRes.h>
#include <PDUSessionResourceModifyItemModReq.h>
#include <PDUSessionResourceModifyItemModRes.h>
#include <PDUSessionResourceModifyListModReq.h>
#include <PDUSessionResourceModifyListModRes.h>
#include <PDUSessionResourceModifyRequest.h>
#include <PDUSessionResourceModifyResponse.h>
#include <RAN-UE-NGAP-ID.h>
#include <SuccessfulOutcome.h>
}

namespace amf::ngap {

namespace {

constexpr long kProcedurePduSessionResourceModify = 26;
constexpr long kIdAmfUeNgapId = 10;
constexpr long kIdRanUeNgapId = 85;
constexpr long kIdModifyListModReq = 64;
constexpr long kIdModifyListModRes = 65;
constexpr long kIdFailedToModifyListModRes = 54;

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

std::vector<std::uint8_t> encode_modify_request(const ModifyRequestInput& in) {
    PDUSessionResourceModifyRequest_t req{};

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

    PDUSessionResourceModifyListModReq_t list{};
    auto* item = static_cast<PDUSessionResourceModifyItemModReq_t*>(
        std::calloc(1, sizeof(PDUSessionResourceModifyItemModReq_t)));
    item->pDUSessionID = in.pdu_session_id;
    if (!in.nas_pdu.empty()) {
        item->nAS_PDU = static_cast<NAS_PDU_t*>(std::calloc(1, sizeof(NAS_PDU_t)));
        set_octets(*item->nAS_PDU, in.nas_pdu.data(), in.nas_pdu.size());
    }
    set_octets(item->pDUSessionResourceModifyRequestTransfer,
               in.modify_request_transfer.data(),
               in.modify_request_transfer.size());
    ASN_SEQUENCE_ADD(&list.list, item);
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(kIdModifyListModReq,
                                   Criticality_reject,
                                   &asn_DEF_PDUSessionResourceModifyListModReq,
                                   &list));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceModifyListModReq, &list);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcedurePduSessionResourceModify;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present =
        InitiatingMessage__value_PR_PDUSessionResourceModifyRequest;
    pdu.choice.initiatingMessage->value.choice.PDUSessionResourceModifyRequest = req;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::optional<ModifyResponse> decode_modify_response(const std::vector<std::uint8_t>& pdu_bytes) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    if (pdu->present != NGAP_PDU_PR_successfulOutcome ||
        pdu->choice.successfulOutcome->procedureCode != kProcedurePduSessionResourceModify ||
        pdu->choice.successfulOutcome->value.present !=
            SuccessfulOutcome__value_PR_PDUSessionResourceModifyResponse) {
        ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
        return std::nullopt;
    }
    const auto& ies =
        pdu->choice.successfulOutcome->value.choice.PDUSessionResourceModifyResponse.protocolIEs;
    ModifyResponse out;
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
    if (const auto* ie = ::ngap::find_ie(ies, kIdModifyListModRes); ie != nullptr) {
        auto* list = static_cast<PDUSessionResourceModifyListModRes_t*>(
            ::ngap::decode_ie_value(&asn_DEF_PDUSessionResourceModifyListModRes, *ie));
        if (list != nullptr) {
            for (int i = 0; i < list->list.count; ++i) {
                if (const auto* item = list->list.array[i]; item != nullptr) {
                    out.modified.push_back(
                        {item->pDUSessionID,
                         octets(item->pDUSessionResourceModifyResponseTransfer)});
                }
            }
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceModifyListModRes, list);
        }
    }
    if (const auto* ie = ::ngap::find_ie(ies, kIdFailedToModifyListModRes); ie != nullptr) {
        auto* list = static_cast<PDUSessionResourceFailedToModifyListModRes_t*>(
            ::ngap::decode_ie_value(&asn_DEF_PDUSessionResourceFailedToModifyListModRes, *ie));
        if (list != nullptr) {
            for (int i = 0; i < list->list.count; ++i) {
                if (const auto* item = list->list.array[i]; item != nullptr) {
                    out.failed.push_back(
                        {item->pDUSessionID,
                         octets(item->pDUSessionResourceModifyUnsuccessfulTransfer)});
                }
            }
            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceFailedToModifyListModRes, list);
        }
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    if (out.amf_ue_id < 0 || out.ran_ue_id < 0) {
        return std::nullopt;
    }
    return out;
}

} // namespace amf::ngap
