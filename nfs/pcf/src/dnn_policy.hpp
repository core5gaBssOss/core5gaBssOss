#pragma once

// ADR-0745 phase 1: PCC rules per DNN, as operator configuration (P7: no recompile for a policy
// change). config/pcf.json's `dnn_policy_decisions` is a list of
//   {"dnn": "<DNN>", "smPolicyDecision": { "pccRules": {...}, "qosDecs": {...}, "chgDecs": {...} }}
// where the fragment has exactly the TS29512_Npcf_SMPolicyControl.yaml SmPolicyDecision shape. On
// Npcf_SMPolicyControl_Create (TS 29.512 4.2.2) for that DNN, the PCF adds the fragment's PCC
// rules and the QoS and charging decisions they reference to its decision, so the SMF can set up
// the rule's QoS flow, SDF-filtered PDR and per-rating-group URR at establishment (TS 23.502
// 4.3.2.2.1).
//
// ADR-0878: "traffContDecs" as well: a rule's DNAIs, where its traffic can leave.
// Only these are read from a fragment; any other key is refused, so a
// configuration that expects more from this PCF fails at startup rather than being ignored.

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <tl/expected.hpp>

#include "TS26510_CommonData_grp.hpp"

namespace pcf::dnn_policy {

struct DnnDecision {
    nlohmann::json pcc_rules; // {pccRuleId: PccRule}
    nlohmann::json qos_decs;  // {qosId: QosData}
    nlohmann::json chg_decs;  // {chgId: ChargingData}
    nlohmann::json tc_decs;   // {tcId: TrafficControlData}, ADR-0878
};

using DnnDecisions = std::map<std::string, DnnDecision>;

// Parses and checks `dnn_policy_decisions`. Absent = no DNN gets PCC rules. Refused, with the
// reason: a malformed entry, a DNN listed twice, a map key that differs from the id inside its
// value (TS29512_Npcf_SMPolicyControl.yaml, SmPolicyDecision: "The key used in this map for each
// entry is the pccRuleId / qosId / chgId / tcId attribute"), a PccRule that does
// not parse as the generated PccRule, or a refQosData / refChgData / refTcData naming a decision
// the same fragment does not define.
tl::expected<DnnDecisions, std::string> parse(const nlohmann::json& config);

// Adds the DNN's PCC rules and decisions to `decision`. No-op for a DNN without an entry.
void apply(const DnnDecisions& decisions,
           const std::string& dnn,
           sbi_gen::SmPolicyDecision& decision);

// ADR-0947: `default_session_ambr`, {"uplink", "downlink"} as TS 29.571 BitRate: the authorized
// Session-AMBR of a request that has no subsSessAmbr. Absent = 1 Gbps each way.
tl::expected<sbi_gen::Ambr, std::string> default_session_ambr(const nlohmann::json& config);

} // namespace pcf::dnn_policy
