#pragma once

// ADR-0745 phase 2: the PCC rules the PCF derives from an N5 AF session (Npcf_PolicyAuthorization
// Create, TS29514_Npcf_PolicyAuthorization.yaml AppSessionContextReqData.medComponents), pushed
// to the SMF as an SM policy update (TS 23.502 4.16.5.2, then 4.3.3.2 trigger 1b).
//
// NOT the TS 29.513 mapping. TS 29.513 (Policy and Charging Control signalling flows and QoS
// parameter mapping) is not in this repository, so the media-to-QoS mapping is OPERATOR DATA:
// config/pcf.json `media_component_policies`, one entry per MediaType (TS 29.514 enum: AUDIO,
// VIDEO, ...) with the QosData and ChargingData the PCF puts in the rule and the rule's
// precedence and flowDirection. What the AF request does supply: the service data flow filters
// (each MediaSubComponent's fDescs) and the component number (medCompN). Not used: marBw*/mirBw*,
// codecs, flowUsage, fStatus -- the template's values stand instead (disclosed in the ADR).
//
// Rule ids: PCC rule "af-<appSessionId>-<medCompN>", its QosData "<rule>-qos", its ChargingData
// "<rule>-chg" -- unique per AF session and component, so a second call never reuses the first's.

#include <nlohmann/json.hpp>

#include <map>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "influence.hpp"

namespace pcf::media_policy {

struct Template {
    int precedence = 0;
    std::string flow_direction; // TS 29.512 FlowDirection
    nlohmann::json qos_data;    // QosData without qosId
    nlohmann::json charging;    // ChargingData without chgId; null when not charged per rule
};
using Templates = std::map<std::string, Template>; // by MediaType, or "qosReference <name>"

// config["media_component_policies"] and config["qos_reference_policies"] (ADR-0997: the QoS that
// an AF asks for by name, TS 29.514 qosReference); an empty map when both are absent.
tl::expected<Templates, std::string> parse(const nlohmann::json& config);

// The SmPolicyDecision fragment {pccRules, qosDecs, chgDecs} for the media components of
// `asc_req_data` whose medType or qosReference has a template; an empty object when none has. An
// error when a matching component carries no flow description (an SDF needs one). A component or
// sub-component whose fStatus is REMOVED (TS 29.514 FlowStatus) gives no rule. ADR-0883: a
// component with a routing requirement (afRoutReq) gets a rule with the locations that `routing`
// allows, and with the QoS and charging of `routing` when its medType has no template.
tl::expected<nlohmann::json, std::string> decision_for(const Templates& templates,
                                                       const std::string& app_session_id,
                                                       const nlohmann::json& asc_req_data,
                                                       const influence::Policy* routing = nullptr);

// ADR-0837: what an AF session's rules become when the AF changes or deletes it. `installed` and
// `wanted` are {pccRules, qosDecs, chgDecs, traffContDecs} fragments (either may be empty).
struct Change {
    nlohmann::json update;    // the SmPolicyDecision to send: new and changed entries, and null for
                              // each one that goes (TS 29.512 4.2.6.1); an empty object for none
    nlohmann::json installed; // the session's rules after it
};
// A new rule gets the lowest precedence from its template's on that is not in `used_precedences`,
// the ones of the PDU session's other rules: the UE takes equal ones as an error (TS 29.512
// 4.2.6.2.1 NOTE 2). A rule that stays keeps its own.
Change change_rules(const nlohmann::json& installed,
                    nlohmann::json wanted,
                    std::set<int> used_precedences);
// The precedence values in a fragment's pccRules.
std::set<int> precedences(const nlohmann::json& decision);

// The AF's flow description in this project's SDF filter form (libs/pfcp-core sdf_filter.hpp,
// TS 24.501 8.2.5 "as for downlink"): remote end as source, the UE as destination written
// "assigned". A filter written for the uplink (source = `ue_ipv4`) is flipped, so an AF's
// uplink/downlink pair of one flow becomes one filter (deduplicated in decision_for). A filter
// with neither end at `ue_ipv4` is returned unchanged (and the SMF will refuse it).
std::string normalize_flow_description(const std::string& description, const std::string& ue_ip);

} // namespace pcf::media_policy
