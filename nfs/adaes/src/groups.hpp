#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// Phones that travel together (ADR-1080): "UE group route analytics", TS 23.436 V19.5.0 8.15,
// SS_ADAE_LocationRelatedUeGroupAnalytics, TS 29.549 V19.9.0 7.10
// (TS29549_SS_ADAE_LocationRelatedUeGroupAnalytics.yaml).
namespace adaes {

// A time of a phone in one cell.
struct Stay {
    std::int64_t from = 0; // seconds since 1970
    std::int64_t to = 0;
    std::string cell;
};
using Way = std::vector<Stay>; // in order
// Of the AnalyticsData (TS29522_AnalyticsExposure.yaml) for UE_MOBILITY. Empty: no cell is known,
// which is also so when the NEF hides them.
Way way_of(const nlohmann::json& analytics_data);

// They were in two cells or more at the same time, and that for four fifths of the time that is
// known of both.
bool together(const Way& one, const Way& other);

std::optional<std::string> group_error(const nlohmann::json& subscription);
std::vector<std::string> members_of(const nlohmann::json& subscription); // GPSIs
// The LocRelUeGroupAnalytics. Nothing: the way of fewer than two phones is known.
std::optional<nlohmann::json> group_routes(const nlohmann::json& subscription,
                                           const std::map<std::string, Way>& ways);

} // namespace adaes
