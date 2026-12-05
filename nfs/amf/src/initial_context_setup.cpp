#include "initial_context_setup.hpp"

#include <cstdlib>
#include <cstring>

#include "ngap_core/ngap_codec.hpp"

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <AllowedNSSAI-Item.h>
#include <AllowedNSSAI.h>
#include <Cause.h>
#include <GUAMI.h>
#include <InitialContextSetupFailure.h>
#include <InitialContextSetupRequest.h>
#include <InitialContextSetupResponse.h>
#include <InitiatingMessage.h>
#include <NAS-PDU.h>
#include <NGAP-PDU.h>
#include <RAN-UE-NGAP-ID.h>
#include <S-NSSAI.h>
#include <SecurityKey.h>
#include <SuccessfulOutcome.h>
#include <UESecurityCapabilities.h>
#include <UnsuccessfulOutcome.h>
}

namespace amf::ngap {

namespace {

// specs/NGAP/ngap-17.9.asn: id-InitialContextSetup ProcedureCode ::= 14 (CRITICALITY reject);
// ProtocolIE-IDs id-AllowedNSSAI 0, id-AMF-UE-NGAP-ID 10, id-Cause 15, id-GUAMI 28, id-NAS-PDU 38,
// id-RAN-UE-NGAP-ID 85, id-SecurityKey 94, id-UESecurityCapabilities 119. Criticalities are those
// of InitialContextSetupRequestIEs.
constexpr long kProcedureInitialContextSetup = 14;
constexpr long kIdAllowedNssai = 0;
constexpr long kIdAmfUeNgapId = 10;
constexpr long kIdCause = 15;
constexpr long kIdGuami = 28;
constexpr long kIdNasPdu = 38;
constexpr long kIdRanUeNgapId = 85;
constexpr long kIdSecurityKey = 94;
constexpr long kIdUeSecurityCapabilities = 119;

void set_octets(OCTET_STRING_t& out, const std::uint8_t* data, std::size_t len) {
    out.buf = static_cast<std::uint8_t*>(std::malloc(len == 0 ? 1 : len));
    if (len != 0) {
        std::memcpy(out.buf, data, len);
    }
    out.size = len;
}

// A BIT STRING of `bits` bits whose value is left-aligned in `bytes` (X.680 22: the first bit is
// the most significant bit of the first octet).
void set_bits(BIT_STRING_t& out, const std::uint8_t* bytes, std::size_t bits) {
    const std::size_t len = (bits + 7) / 8;
    out.buf = static_cast<std::uint8_t*>(std::calloc(len, 1));
    std::memcpy(out.buf, bytes, len);
    out.size = len;
    out.bits_unused = static_cast<int>(len * 8 - bits);
}

std::array<std::uint8_t, 2> shifted(std::uint8_t nas_octet) {
    return {static_cast<std::uint8_t>(nas_octet << 1), 0};
}

long read_amf_ue_id(const ConcreteProtocolIE_Container_t* ies) {
    long value = -1;
    if (const auto* ie = ::ngap::find_ie(ies, kIdAmfUeNgapId); ie != nullptr) {
        auto* v =
            static_cast<AMF_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_AMF_UE_NGAP_ID, *ie));
        if (v != nullptr) {
            if (asn_INTEGER2long(v, &value) != 0) {
                value = -1;
            }
            ASN_STRUCT_FREE(asn_DEF_AMF_UE_NGAP_ID, v);
        }
    }
    return value;
}

long read_ran_ue_id(const ConcreteProtocolIE_Container_t* ies) {
    long value = -1;
    if (const auto* ie = ::ngap::find_ie(ies, kIdRanUeNgapId); ie != nullptr) {
        auto* v =
            static_cast<RAN_UE_NGAP_ID_t*>(::ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ie));
        if (v != nullptr) {
            value = static_cast<long>(*v);
            ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, v);
        }
    }
    return value;
}

std::string cause_text(const Cause_t& cause) {
    switch (cause.present) {
        case Cause_PR_radioNetwork:
            return "radioNetwork/" + std::to_string(cause.choice.radioNetwork);
        case Cause_PR_transport:
            return "transport/" + std::to_string(cause.choice.transport);
        case Cause_PR_nas:
            return "nas/" + std::to_string(cause.choice.nas);
        case Cause_PR_protocol:
            return "protocol/" + std::to_string(cause.choice.protocol);
        case Cause_PR_misc:
            return "misc/" + std::to_string(cause.choice.misc);
        default:
            return "unknown";
    }
}

} // namespace

std::optional<UeSecurityCapabilityBits>
ngap_security_capabilities(const std::vector<std::uint8_t>& nas_value) {
    if (nas_value.size() < 2) {
        return std::nullopt;
    }
    UeSecurityCapabilityBits out;
    out.nr_encryption = shifted(nas_value[0]);
    out.nr_integrity = shifted(nas_value[1]);
    if (nas_value.size() >= 4) {
        out.eutra_encryption = shifted(nas_value[2]);
        out.eutra_integrity = shifted(nas_value[3]);
    }
    return out;
}

std::vector<std::uint8_t> encode_initial_context_setup_request(const InitialContextSetupInput& in) {
    InitialContextSetupRequest_t req{};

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

    GUAMI_t guami{};
    set_octets(guami.pLMNIdentity, in.plmn.data(), in.plmn.size());
    set_bits(guami.aMFRegionID, &in.amf_region_id, 8);
    const std::uint8_t set_id[2] = {static_cast<std::uint8_t>(in.amf_set_id >> 2),
                                    static_cast<std::uint8_t>((in.amf_set_id & 0x3) << 6)};
    set_bits(guami.aMFSetID, set_id, 10);
    const std::uint8_t pointer = static_cast<std::uint8_t>(in.amf_pointer << 2);
    set_bits(guami.aMFPointer, &pointer, 6);
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(kIdGuami, Criticality_reject, &asn_DEF_GUAMI, &guami));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_GUAMI, &guami);

    AllowedNSSAI_t allowed{};
    auto* item = static_cast<AllowedNSSAI_Item_t*>(std::calloc(1, sizeof(AllowedNSSAI_Item_t)));
    auto& s_nssai = ::ngap::ensure(item->s_NSSAI);
    set_octets(s_nssai.sST, &in.allowed_s_nssai.sst, 1);
    if (in.allowed_s_nssai.sd.has_value()) {
        set_octets(::ngap::ensure(s_nssai.sD), in.allowed_s_nssai.sd->data(), 3);
    }
    ASN_SEQUENCE_ADD(&allowed.list, item);
    ::ngap::add_ie(
        req.protocolIEs,
        ::ngap::make_ie(kIdAllowedNssai, Criticality_reject, &asn_DEF_AllowedNSSAI, &allowed));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AllowedNSSAI, &allowed);

    UESecurityCapabilities_t caps{};
    const auto& sc = in.security_capabilities;
    set_bits(caps.nRencryptionAlgorithms, sc.nr_encryption.data(), 16);
    set_bits(caps.nRintegrityProtectionAlgorithms, sc.nr_integrity.data(), 16);
    set_bits(caps.eUTRAencryptionAlgorithms, sc.eutra_encryption.data(), 16);
    set_bits(caps.eUTRAintegrityProtectionAlgorithms, sc.eutra_integrity.data(), 16);
    ::ngap::add_ie(
        req.protocolIEs,
        ::ngap::make_ie(
            kIdUeSecurityCapabilities, Criticality_reject, &asn_DEF_UESecurityCapabilities, &caps));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UESecurityCapabilities, &caps);

    SecurityKey_t key{};
    set_bits(key, in.kgnb.data(), 256);
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(kIdSecurityKey, Criticality_reject, &asn_DEF_SecurityKey, &key));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_SecurityKey, &key);

    if (!in.nas_pdu.empty()) {
        NAS_PDU_t nas{};
        set_octets(nas, in.nas_pdu.data(), in.nas_pdu.size());
        ::ngap::add_ie(req.protocolIEs,
                       ::ngap::make_ie(kIdNasPdu, Criticality_ignore, &asn_DEF_NAS_PDU, &nas));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NAS_PDU, &nas);
    }

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = kProcedureInitialContextSetup;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present =
        InitiatingMessage__value_PR_InitialContextSetupRequest;
    pdu.choice.initiatingMessage->value.choice.InitialContextSetupRequest = req;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

std::optional<InitialContextSetupOutcome>
decode_initial_context_setup_outcome(const std::vector<std::uint8_t>& pdu_bytes) {
    NGAP_PDU_t* pdu = ::ngap::decode_pdu(pdu_bytes);
    if (pdu == nullptr) {
        return std::nullopt;
    }
    std::optional<InitialContextSetupOutcome> out;
    if (pdu->present == NGAP_PDU_PR_successfulOutcome &&
        pdu->choice.successfulOutcome->procedureCode == kProcedureInitialContextSetup &&
        pdu->choice.successfulOutcome->value.present ==
            SuccessfulOutcome__value_PR_InitialContextSetupResponse) {
        const auto* ies =
            pdu->choice.successfulOutcome->value.choice.InitialContextSetupResponse.protocolIEs;
        out = InitialContextSetupOutcome{true, read_amf_ue_id(ies), read_ran_ue_id(ies), {}};
    } else if (pdu->present == NGAP_PDU_PR_unsuccessfulOutcome &&
               pdu->choice.unsuccessfulOutcome->procedureCode == kProcedureInitialContextSetup &&
               pdu->choice.unsuccessfulOutcome->value.present ==
                   UnsuccessfulOutcome__value_PR_InitialContextSetupFailure) {
        const auto* ies =
            pdu->choice.unsuccessfulOutcome->value.choice.InitialContextSetupFailure.protocolIEs;
        InitialContextSetupOutcome failure{false, read_amf_ue_id(ies), read_ran_ue_id(ies), {}};
        if (const auto* ie = ::ngap::find_ie(ies, kIdCause); ie != nullptr) {
            auto* cause = static_cast<Cause_t*>(::ngap::decode_ie_value(&asn_DEF_Cause, *ie));
            if (cause != nullptr) {
                failure.cause = cause_text(*cause);
                ASN_STRUCT_FREE(asn_DEF_Cause, cause);
            }
        }
        out = failure;
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

} // namespace amf::ngap
