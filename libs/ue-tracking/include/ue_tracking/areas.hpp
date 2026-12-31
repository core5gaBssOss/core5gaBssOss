#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

#include "ue_tracking/positions.hpp"

namespace ue_tracking {

// Whether a UE is in a ServArea (TS29257_UAE_ChangeUSSManagement.yaml): one of its cells, tracking
// areas or geographic areas (polygons and circles). `location` is a LocationInfo of
// TS29122_MonitoringEvent.yaml. Nothing: it cannot be told.
std::optional<bool>
in_area(const nlohmann::json& area, const nlohmann::json& location, const Cells& cells);

bool in_polygon(const Coordinates& at, const std::vector<Coordinates>& corners);

// tCoordinateType of TS 24.257 and TS 24.486: as in TS 23.032 6.1.
int latitude_code(double degrees);
int longitude_code(double degrees);

} // namespace ue_tracking
