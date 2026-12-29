#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <string>

#include "positions.hpp"
#include "tracker.hpp"

namespace uae {

// The other UAVs within `range` metres of the host, as UavInfo of TS29257_UAE_UAVDynamicInfo.yaml,
// the nearest first (TS 23.255 V19.5.0 7.8.2.2 step 2). A UAV whose place is not known is none.
nlohmann::json nearby(const std::string& host,
                      double range,
                      const std::map<std::string, UavState>& uavs,
                      const Cells& cells);

} // namespace uae
