#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct ConcreteProtocolIE_Container; // asn1c

// What the PCF of the UE says about its access (Npcf_AMPolicyControl, TS 29.507), ADR-0917. The UE
// context has the members of the PolicyAssociation.
namespace amf {

// ADR-0921: the network time over the radio (asTimeDisParam), for the gNB.
struct AccessTime {
    bool enabled = false;
    long error_budget_ns = 0; // with enabled
    bool operator==(const AccessTime&) const = default;
};
// nullopt: the PCF says nothing of it, or nothing a gNB can be told.
std::optional<AccessTime> access_time_of(const nlohmann::json& ue_context);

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

// The Time Synchronisation Assistance Information (9.3.1.220, id 326) at the end of a list of IEs.
void add_access_time(ConcreteProtocolIE_Container*& ies, const AccessTime& time);

// UE CONTEXT MODIFICATION REQUEST (TS 38.413 9.2.2.7) with an Index to RAT/Frequency Selection
// Priority, or the Time Synchronisation Assistance Information; empty when it cannot be encoded.
std::vector<std::uint8_t> encode_policy_change(std::uint32_t amf_ue_id,
                                               std::uint32_t ran_ue_id,
                                               std::optional<long> rfsp,
                                               const std::optional<AccessTime>& time);

} // namespace ngap
} // namespace amf
