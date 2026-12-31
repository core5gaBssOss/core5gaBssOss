#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

#include "TS26510_CommonData_grp.hpp"

// ADR-0753: the PDU Session Charging Information the SMF sends to the CHF on N40 (TS 32.291
// ChargingDataRequest.pDUSessionChargingInformation; TS 32.255 table 6.2.1.2.1), built from the
// SM context the SMF stores at CreateSMContext. Until ADR-0753 the SMF left it unset, so no DNN or
// S-NSSAI reached the CHF and DNN- or slice-scoped prices (`chargingScope`, ADR-0303) never
// matched.
namespace smf {

// pduSessionInformation with the fields the SM context holds: pduSessionID and dnnId (the two
// `required` properties of PDUSessionInformation in TS32291_Nchf_ConvergedCharging.yaml) and
// networkSlicingInfo.sNSSAI (TS 32.255: "Network Slice Instance Identifier", OM; its S-NSSAI, M).
// std::nullopt when the context lacks pduSessionId or dnn: no value is invented for either.
// ADR-0851: servingCNPlmnId (the AMF's servingNetwork), hPlmnId and ratType, each when the context
// holds it, so roaming- and RAT-scoped prices can match.
// ADR-1004: userInformation.servedGPSI, when the AMF sent the GPSI.
// Not filled (the SMF holds no value for them): chargingId / sMFchargingId,
// userLocationinfo, uetimeZone, pduType, pduAddress, servingNetworkFunctionID.
std::optional<sbi_gen::PDUSessionChargingInformation_Nchf_ConvergedCharging>
pdu_session_charging_information_from(const nlohmann::json& sm_context);

// ADR-0851: the subscriber's home network: the longest of `home_plmns` (PlmnId objects) that starts
// the IMSI. std::nullopt when none does: a SUPI alone does not say how long its MNC is
// (TS 23.003 2.2), so an unknown home network stays unknown.
std::optional<nlohmann::json> home_plmn_of(const std::string& supi,
                                           const nlohmann::json& home_plmns);

} // namespace smf
