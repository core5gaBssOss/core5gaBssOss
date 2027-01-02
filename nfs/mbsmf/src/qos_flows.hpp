#pragma once

// The QoS flows of a session, as the base stations and the UPF both have them (ADR-1096,
// ADR-1097).

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "ngap_core/broadcast.hpp"

namespace mbsmf {

// One MbsQosDec, without a QFI.
ngap::broadcast::QosFlow flow_of(const nlohmann::json& qos);

// The flows of an MbsPolicyDecision: those that are not in `out` are added with the next QFI. Its
// flow is `standard` when it has none.
void add_flows(const nlohmann::json& decision,
               const ngap::broadcast::QosFlow& standard,
               std::vector<ngap::broadcast::QosFlow>& out);

// By area number, so that a new area does not number the flows on the air anew. `all`: as
// Sessions::all().
std::vector<std::pair<std::string, nlohmann::json>>
in_order(const std::map<std::string, nlohmann::json>& all);

} // namespace mbsmf
