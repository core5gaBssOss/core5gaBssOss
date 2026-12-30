#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-0941: DISPERSION (TS 23.288 V19.8.0 6.10), Data Volume Dispersion Analytics: at which cells
// and on which slices the named UEs sent and received their data. Statistics only.
//
// Input: the UPF's usage reports (table 6.10.2-5, those of UE_COMMUNICATION) and the AMF's location
// reports (table 6.10.2-1, those of UE_MOBILITY). What was sent between two usage reports is
// divided among the cells the UE was in by the time it was in each, so it is an estimate for a UE
// that moved meanwhile. Data sent where the location is unknown is in no cell, but in the total.
//
// Transactions dispersion is refused: no NF here reports a UE's MM and SM messages. So are the
// percentile rank and the class TOP_HEAVY, which compare with all UEs of the place: only the usage
// of UEs that somebody asked about is collected.
namespace nwdaf {

// In percent of the UE's data. "The percentage values of N1 and N2 are subject to operator's
// configuration" (table 6.10.3.1-1 NOTE 2); 95 and 40 are the examples of 6.10.1.
struct DispersionConfig {
    std::int64_t fixed_above = 95;
    std::int64_t camper_above = 40;
    std::int64_t high_above = 50;
    std::int64_t low_below = 10;
};
std::optional<DispersionConfig> parse_dispersion_config(const nlohmann::json& config,
                                                        std::string& error);

struct DispersionPeriod {
    std::chrono::system_clock::time_point from;
    std::chrono::system_clock::time_point to;
    std::optional<std::int64_t> max_objects;
};

// `asked`: the JSON of the EventFilter or the EventSubscription. `usage`: UPF NotificationItems;
// `locations`: AmfEventNotifications.
std::vector<sbi_gen::DispersionInfo> dispersion(const std::vector<nlohmann::json>& usage,
                                                const std::vector<nlohmann::json>& locations,
                                                const nlohmann::json& asked,
                                                const std::vector<std::string>& supis,
                                                const DispersionPeriod& period,
                                                const DispersionConfig& config);

// The attribute that cannot be served, and why. "tgtUe" is the target's.
std::optional<std::pair<std::string, std::string>>
dispersion_request_error(const nlohmann::json& asked,
                         const std::optional<sbi_gen::TargetUeInformation>& target,
                         const DispersionConfig& config);

} // namespace nwdaf
