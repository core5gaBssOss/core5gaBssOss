#pragma once

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "analytics.hpp"

// ADR-0943: NSI_LOAD_LEVEL (TS 23.288 V19.8.0 6.3, tables 6.3.3A-1 and 6.3.3A-2), the load of
// network slices and their instance: level, registered UEs and PDU sessions. Statistics only.
//
// Input: the NSACF's reports of SLICE_LOAD_LEVEL. They are per slice, so a slice instance is told
// only for a slice that has one: the operator names it (`nsi_id` in slice_quotas, as in the NSSF's
// network_slices). Resource usage is not told: nothing measures it per slice.
namespace nwdaf {

// `asked`: the JSON of the EventFilter or the EventSubscription.
std::vector<sbi_gen::NsiLoadLevelInfo>
nsi_load_level(const std::vector<nlohmann::json>& sac_event_reports,
               const std::map<std::string, SliceQuota>& quotas,
               const nlohmann::json& asked);

// The nsiLevelThrds of a subscription, one for each of its nsiIdInfos (or one, for any slice). With
// EXCEED_LOAD_LEVEL_THR_IND each entry says whether it is met; else those that do not meet it go.
void apply_nsi_thresholds(std::vector<sbi_gen::NsiLoadLevelInfo>& infos,
                          const nlohmann::json& subscription);

// The attribute that cannot be served, and why.
std::optional<std::pair<std::string, std::string>>
nsi_load_request_error(const nlohmann::json& asked);

} // namespace nwdaf
