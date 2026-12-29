#include "nearby.hpp"

#include <utility>

namespace uae {

using nlohmann::json;

json nearby(const std::string& host,
            double range,
            const std::map<std::string, UavState>& uavs,
            const Cells& cells) {
    json out = json::array();
    const auto it = uavs.find(host);
    const auto here = it == uavs.end() ? std::nullopt : coordinates_of(it->second.location, cells);
    if (!here.has_value()) {
        return out;
    }
    std::multimap<double, json> found;
    for (const auto& [gpsi, state] : uavs) {
        const auto there = coordinates_of(state.location, cells);
        if (gpsi == host || !there.has_value()) {
            continue;
        }
        const auto distance = metres_between(*here, *there);
        if (distance <= range) {
            found.emplace(distance,
                          json{{"nearbyUavId", {{"gpsi", gpsi}}},
                               {"nearbyUavLoc", state.location},
                               {"nearbyUavDist", distance}});
        }
    }
    for (auto& [distance, uav] : found) {
        out.push_back(std::move(uav));
    }
    return out;
}

} // namespace uae
