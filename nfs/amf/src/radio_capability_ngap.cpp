#include "radio_capability_ngap.hpp"

extern "C" {
#include <InitiatingMessage.h>
#include <NGAP-PDU.h>
#include <SuccessfulOutcome.h>
#include <UERadioCapability.h>
#include <UERadioCapabilityID.h>
}

#include <algorithm>
#include <cstdlib>
#include <memory>

#include "ngap_core/ngap_codec.hpp"
#include "tbcd_core/radio_capability_id.hpp"

namespace amf::ngap {

namespace {

// specs/NGAP/ngap-17.9.asn; criticalities of UERadioCapabilityIDMappingResponseIEs.
constexpr long kProcedureInfoIndication = 44, kProcedureIdMapping = 60;
constexpr long kIdCapability = 117, kIdForPaging = 118, kIdCapabilityId = 264;

struct FreePdu {
    void operator()(NGAP_PDU_t* pdu) const { ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu); }
};
std::unique_ptr<NGAP_PDU_t, FreePdu> decoded(const std::vector<std::uint8_t>& bytes) {
    return std::unique_ptr<NGAP_PDU_t, FreePdu>(::ngap::decode_pdu(bytes));
}

void set_octets(OCTET_STRING_t& out, const std::vector<std::uint8_t>& from) {
    out.buf = static_cast<std::uint8_t*>(std::malloc(from.empty() ? 1 : from.size()));
    std::copy(from.begin(), from.end(), out.buf);
    out.size = from.size();
}

std::vector<std::uint8_t>
octets(const ConcreteProtocolIE_Container_t* ies, long id, const asn_TYPE_descriptor_t* type) {
    const auto* ie = ::ngap::find_ie(ies, id);
    auto* value =
        ie == nullptr ? nullptr : static_cast<OCTET_STRING_t*>(::ngap::decode_ie_value(type, *ie));
    if (value == nullptr) {
        return {};
    }
    std::vector<std::uint8_t> out(value->buf, value->buf + value->size);
    ASN_STRUCT_FREE(*type, value);
    return out;
}

} // namespace

std::optional<RadioCapability>
decode_radio_capability_info_indication(const std::vector<std::uint8_t>& bytes) {
    const auto pdu = decoded(bytes);
    if (pdu == nullptr || pdu->present != NGAP_PDU_PR_initiatingMessage ||
        pdu->choice.initiatingMessage->procedureCode != kProcedureInfoIndication ||
        pdu->choice.initiatingMessage->value.present !=
            InitiatingMessage__value_PR_UERadioCapabilityInfoIndication) {
        return std::nullopt;
    }
    const auto* ies =
        pdu->choice.initiatingMessage->value.choice.UERadioCapabilityInfoIndication.protocolIEs;
    RadioCapability out{octets(ies, kIdCapability, &asn_DEF_UERadioCapability), {}};
    if (out.all.empty()) {
        return std::nullopt;
    }
    if (const auto* paging = ::ngap::find_ie(ies, kIdForPaging); paging != nullptr) {
        out.for_paging.assign(paging->value.buf, paging->value.buf + paging->value.size);
    }
    return out;
}

std::optional<std::string>
decode_radio_capability_id_mapping_request(const std::vector<std::uint8_t>& bytes) {
    const auto pdu = decoded(bytes);
    if (pdu == nullptr || pdu->present != NGAP_PDU_PR_initiatingMessage ||
        pdu->choice.initiatingMessage->procedureCode != kProcedureIdMapping ||
        pdu->choice.initiatingMessage->value.present !=
            InitiatingMessage__value_PR_UERadioCapabilityIDMappingRequest) {
        return std::nullopt;
    }
    const auto id = octets(
        pdu->choice.initiatingMessage->value.choice.UERadioCapabilityIDMappingRequest.protocolIEs,
        kIdCapabilityId,
        &asn_DEF_UERadioCapabilityID);
    return tbcd_core::radio_capability_id::unpack(id).value_or("");
}

std::vector<std::uint8_t>
encode_radio_capability_id_mapping_response(const std::string& id,
                                            const std::vector<std::uint8_t>& capability) {
    UERadioCapabilityIDMappingResponse_t answer{};
    UERadioCapabilityID_t radio_id{};
    set_octets(radio_id, tbcd_core::radio_capability_id::pack(id));
    ::ngap::add_ie(
        answer.protocolIEs,
        ::ngap::make_ie(
            kIdCapabilityId, Criticality_reject, &asn_DEF_UERadioCapabilityID, &radio_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UERadioCapabilityID, &radio_id);
    UERadioCapability_t all{};
    set_octets(all, capability);
    ::ngap::add_ie(
        answer.protocolIEs,
        ::ngap::make_ie(kIdCapability, Criticality_ignore, &asn_DEF_UERadioCapability, &all));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UERadioCapability, &all);

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_successfulOutcome;
    auto* outcome = static_cast<SuccessfulOutcome_t*>(std::calloc(1, sizeof(SuccessfulOutcome_t)));
    outcome->procedureCode = kProcedureIdMapping;
    outcome->criticality = Criticality_reject;
    outcome->value.present = SuccessfulOutcome__value_PR_UERadioCapabilityIDMappingResponse;
    outcome->value.choice.UERadioCapabilityIDMappingResponse = answer;
    pdu.choice.successfulOutcome = outcome;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

} // namespace amf::ngap
