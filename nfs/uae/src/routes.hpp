#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "ue_tracking/positions.hpp"

namespace uae {

// ADR-0975: what the operator has said about the sky (`flight_routes` in config/uae.json).
struct ClosedArea {
    ue_tracking::Coordinates middle;
    double radius = 0; // metres
};
// What a cell gives to a drone, of the operator's radio planning. RSRP and RSRQ are the reported
// values of TS 38.133, 0 to 127, as in C2LinkQualityThrlds; the loss is in tenths of a percent.
struct Coverage {
    ue_tracking::Coordinates middle;
    double radius = 0; // metres
    std::optional<int> rsrp;
    std::optional<int> rsrq;
    std::optional<int> packet_loss;
    std::optional<int> availability; // percent
};
struct Sky {
    double step = 200; // metres between the points of the search
    double detour = 5000;
    double longest = 20000;
    double top_speed = 20; // metres per second
    std::vector<ClosedArea> closed;
    std::vector<Coverage> coverage;
};
tl::expected<Sky, std::string> parse_sky(const nlohmann::json& setting);

struct Place {
    ue_tracking::Coordinates at;
    std::optional<double> altitude;
    double time = 0; // seconds since the epoch
};

// C2LinkQualityThrlds as a minimum: at least the lower RSRP and RSRQ, at most the upper loss. A
// cell for which the operator gives no value does not meet a wish for it.
bool good_enough(const Coverage& cell, const nlohmann::json& wanted, std::optional<int> available);

// The places between start and end of the shortest way that stays out of the closed areas and
// within the cells of `usable`, at one speed, one place at least; or why there is none.
tl::expected<std::vector<Place>, std::string>
plan(const Place& start, const Place& end, const Sky& sky, const std::vector<Coverage>& usable);

} // namespace uae
