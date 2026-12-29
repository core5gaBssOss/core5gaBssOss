#pragma once

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>
#include <tl/expected.hpp>

namespace uae {

struct Coordinates {
    double latitude = 0;
    double longitude = 0;
};

// Of the operator, by NR cell identity: the NEF of this core gives the cell of a UE, no
// coordinates.
using Cells = std::map<std::string, Coordinates>;
tl::expected<Cells, std::string> parse_cells(const nlohmann::json& setting);

// Where a LocationInfo (TS29122_MonitoringEvent.yaml) is: its geographic area, or its cell. The
// middle of a polygon is the mean of its corners.
std::optional<Coordinates> coordinates_of(const nlohmann::json& location, const Cells& cells);

double metres_between(const Coordinates& a, const Coordinates& b); // on a sphere

} // namespace uae
