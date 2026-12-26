#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// What the PCF of the UE says about its access (Npcf_AMPolicyControl, TS 29.507), ADR-0917. The UE
// context has the members of the PolicyAssociation.
namespace amf {

// Takes a PolicyUpdate into the UE context. True when the RFSP index is another one now.
bool take_policy_update(nlohmann::json& ue_context, const nlohmann::json& policy_update);

// The RFSP index for the gNB, if the PCF gave one.
std::optional<long> rfsp_of(const nlohmann::json& ue_context);

// The PcfUeCallbackInfo for the SMF when the PCF asked for sessions of this DNN and S-NSSAI
// (matchPdus); null when it did not.
nlohmann::json pcf_to_tell_of(const nlohmann::json& ue_context,
                              const std::string& dnn,
                              const nlohmann::json& snssai);

namespace ngap {

// UE CONTEXT MODIFICATION REQUEST (TS 38.413 9.2.2.7) with an Index to RAT/Frequency Selection
// Priority; empty when it cannot be encoded.
std::vector<std::uint8_t>
encode_rfsp_change(std::uint32_t amf_ue_id, std::uint32_t ran_ue_id, long rfsp);

} // namespace ngap
} // namespace amf
