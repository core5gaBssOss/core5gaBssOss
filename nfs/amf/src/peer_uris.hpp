#pragma once

// ADR-0605 (ADR-0570 class, AMF part): every URI the AMF builds from a subscriber-derived value.
// The SUPI is not ours to trust as a URI segment: TS 29.571 lets a SUPI carry any character, and
// the AMF's own NAS decoder (nas_codec.cpp bcd_digit) turns an MSIN nibble 0xA..0xE into '?'. So
// each such value is percent-encoded as one path segment (sbi_core::uri::encode_path_segment)
// where the URI is built; the peer's sbi_core server decodes it back after splitting the path
// (ADR-0549). Kept header-only so tests/integration can call the exact builders the AMF uses.
//
// Not here, on purpose: SM context refs and the PCF policy association id are the last segment
// of the peer's own Location header (already URI form; encoding them again would double-encode a
// '%'), and the AUSF's 5g-aka href is a link the AUSF chose. Both are used as given.

#include "sbi_core/uri.hpp"

#include <cstdint>
#include <string>
#include <string_view>

#include "access.hpp"

namespace amf::peer_uris {

// Nsmsf_SMService_Activate / UpdateSMSContext: PUT {apiRoot}/nsmsf-sms/v2/ue-contexts/{supi}
// (TS29540_Nsmsf_SMService.yaml path `/ue-contexts/{supi}`).
inline std::string smsf_ue_context(std::string_view smsf_base, std::string_view supi) {
    return std::string(smsf_base) + "/nsmsf-sms/v2/ue-contexts/" +
           sbi_core::uri::encode_path_segment(supi);
}

// Nsmsf_SMService_UplinkSMS: POST {apiRoot}/nsmsf-sms/v2/ue-contexts/{supi}/sendsms
// (TS29540_Nsmsf_SMService.yaml path `/ue-contexts/{supi}/sendsms`).
inline std::string smsf_send_sms(std::string_view smsf_base, std::string_view supi) {
    return smsf_ue_context(smsf_base, supi) + "/sendsms";
}

// The smContextStatusUri the AMF gives the SMF (ADR-0523): the AMF's own callback route
// `/namf-callback/v1/sm-context-status/{supi}/{pduSessionId}` in main.cpp.
inline std::string sm_context_status_callback(std::string_view self_base,
                                              std::string_view supi,
                                              std::uint32_t pdu_session_id) {
    return std::string(self_base) + "/namf-callback/v1/sm-context-status/" +
           sbi_core::uri::encode_path_segment(supi) + "/" + std::to_string(pdu_session_id);
}

// The notificationUri the AMF gives the PCF of the UE (TS 29.507, ADR-0917); the PCF appends
// "/update".
inline std::string ue_policy_callback(std::string_view self_base, std::string_view supi) {
    return std::string(self_base) + "/namf-callback/v1/ue-policy-notify/" +
           sbi_core::uri::encode_path_segment(supi);
}

inline std::string am_policy_callback(std::string_view self_base, std::string_view supi) {
    return std::string(self_base) + "/namf-callback/v1/am-policy-notify/" +
           sbi_core::uri::encode_path_segment(supi);
}

// Nudm_SDM_Get of the Slice Selection Subscription Data: GET {apiRoot}/nudm-sdm/v2/{supi}/nssai
// (TS29503_Nudm_SDM.yaml path `/{supi}/nssai`).
inline std::string udm_nssai(std::string_view udm_base, std::string_view supi) {
    return std::string(udm_base) + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) +
           "/nssai";
}

// Nudm_SDM_Get of the Access and Mobility Subscription Data (path `/{supi}/am-data`).
inline std::string udm_am_data(std::string_view udm_base, std::string_view supi) {
    return std::string(udm_base) + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) +
           "/am-data";
}

inline std::string udm_smf_select_data(std::string_view udm_base, std::string_view supi) {
    return std::string(udm_base) + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) +
           "/smf-select-data";
}

inline std::string udm_v2x_data(std::string_view udm_base, std::string_view supi) {
    return std::string(udm_base) + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) +
           "/v2x-data";
}

// Nudm_SDM id-translation (path `/{ueId}/id-translation-result`): the SUPI of a GPSI.
inline std::string udm_id_translation(std::string_view udm_base, std::string_view gpsi) {
    return std::string(udm_base) + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(gpsi) +
           "/id-translation-result";
}

// Nudm_UECM Registration and Update of an AMF (TS29503_Nudm_UECM.yaml paths
// `/{ueId}/registrations/amf-3gpp-access` and `/{ueId}/registrations/amf-non-3gpp-access`).
inline std::string
udm_amf_registration(std::string_view udm_base, std::string_view supi, Access access) {
    return std::string(udm_base) + "/nudm-uecm/v1/" + sbi_core::uri::encode_path_segment(supi) +
           "/registrations/" +
           (access == Access::NonThreeGpp ? "amf-non-3gpp-access" : "amf-3gpp-access");
}

// The deregCallbackUri the AMF gives the UDM (ADR-0896): its own route
// `/namf-callback/v1/deregistration/{supi}/{registrationId}` in main.cpp.
inline std::string deregistration_callback(std::string_view self_base,
                                           std::string_view supi,
                                           std::string_view registration_id) {
    return std::string(self_base) + "/namf-callback/v1/deregistration/" +
           sbi_core::uri::encode_path_segment(supi) + "/" + std::string(registration_id);
}

// The authNotificationURI the AMF gives the NEF for the UUAA of a UE: its own route
// `/namf-callback/v1/uuaa/{supi}` in main.cpp.
inline std::string uuaa_callback(std::string_view self_base, std::string_view supi) {
    return std::string(self_base) + "/namf-callback/v1/uuaa/" +
           sbi_core::uri::encode_path_segment(supi);
}

// N5g-eir_EquipmentIdentityCheck_Get: GET {apiRoot}/n5g-eir-eic/v1/equipment-status?pei=&supi=
// (TS29511_N5g-eir_EquipmentIdentityCheck.yaml).
inline std::string
eir_equipment_status(std::string_view eir_base, std::string_view pei, std::string_view supi) {
    return std::string(eir_base) +
           "/n5g-eir-eic/v1/equipment-status?pei=" + sbi_core::uri::encode_query_value(pei) +
           "&supi=" + sbi_core::uri::encode_query_value(supi);
}

} // namespace amf::peer_uris
