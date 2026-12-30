#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-0944: MOVEMENT_BEHAVIOUR (TS 23.288 V19.8.0 6.21), how many UEs were in an area and which
// share of them moved. Statistics only.
//
// Input: the AMF's location reports (table 6.21.2-1, those of UE_MOBILITY), which name the cell.
// Speed and direction need the "Velocity estimate" of the location services, which no NF here
// has, so those subsets are refused. A UE "moved" if it changed its cell in the period, from or to
// a cell of the area: the specification does not say what a moving UE is.
namespace nwdaf {

// `asked`: the JSON of the EventFilter or the EventSubscription. `locations`:
// AmfEventNotifications. Without `target.supis` any UE counts. Nothing if no location is known.
std::vector<sbi_gen::MovBehavInfo>
movement_behaviour(const std::vector<nlohmann::json>& locations,
                   const nlohmann::json& asked,
                   const std::optional<sbi_gen::TargetUeInformation>& target,
                   std::chrono::system_clock::time_point from,
                   std::chrono::system_clock::time_point to);

// The attribute that cannot be served, and why. "tgtUe" is the target's.
std::optional<std::pair<std::string, std::string>>
movement_request_error(const nlohmann::json& asked,
                       const std::optional<sbi_gen::TargetUeInformation>& target);

} // namespace nwdaf
