#include "ue_tracking/areas.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ue_tracking {

using nlohmann::json;

bool in_polygon(const Coordinates& at, const std::vector<Coordinates>& corners) {
    // How often a line to the east crosses a side. Longitudes as seen from the point, so that a
    // polygon over the 180th meridian is right too.
    bool inside = false;
    for (std::size_t i = 0, j = corners.size() - 1; i < corners.size(); j = i++) {
        const double north = corners[i].latitude - at.latitude;
        const double before = corners[j].latitude - at.latitude;
        if ((north > 0) == (before > 0)) {
            continue;
        }
        const double east = std::remainder(corners[i].longitude - at.longitude, 360.0);
        const double other = std::remainder(corners[j].longitude - at.longitude, 360.0);
        if (east + (other - east) * north / (north - before) > 0) {
            inside = !inside;
        }
    }
    return inside;
}

std::optional<bool> in_area(const json& area, const json& location, const Cells& cells) {
    bool known = false;
    const auto nr =
        location.contains("userLocation") && location.at("userLocation").contains("nrLocation")
            ? location.at("userLocation").at("nrLocation")
            : json::object();
    if (nr.contains("tai") && area.contains("taiList")) {
        known = true;
        if (std::ranges::find(area.at("taiList"), nr.at("tai")) != area.at("taiList").end()) {
            return true;
        }
    }
    if (nr.contains("ncgi") && area.contains("ncgiList")) {
        known = true;
        for (const auto& group : area.at("ncgiList")) {
            // NcgiTai here, a bare Ncgi in the C2ServiceArea.
            if (group == nr.at("ncgi") || (group.contains("cellList") &&
                                           std::ranges::find(group.at("cellList"), nr.at("ncgi")) !=
                                               group.at("cellList").end())) {
                return true;
            }
        }
    }
    const auto at = coordinates_of(location, cells);
    if (!at.has_value() || !area.contains("geographicAreaList")) {
        return known ? std::optional(false) : std::nullopt;
    }
    for (const auto& one : area.at("geographicAreaList")) {
        if (one.contains("pointList")) {
            std::vector<Coordinates> corners;
            for (const auto& corner : one.at("pointList")) {
                corners.push_back({corner.at("lat").get<double>(), corner.at("lon").get<double>()});
            }
            if (corners.size() >= 3 && in_polygon(*at, corners)) {
                return true;
            }
        } else if (one.contains("point") && one.contains("uncertainty") &&
                   metres_between(*at,
                                  {one.at("point").at("lat").get<double>(),
                                   one.at("point").at("lon").get<double>()}) <=
                       one.at("uncertainty").get<double>()) {
            return true;
        }
    }
    return false;
}

int latitude_code(double degrees) {
    const int value = std::min(static_cast<int>(std::abs(degrees) * (1 << 23) / 90), (1 << 23) - 1);
    return degrees < 0 ? value | (1 << 23) : value;
}
int longitude_code(double degrees) {
    const int value = std::clamp(
        static_cast<int>(std::floor(degrees * (1 << 24) / 360)), -(1 << 23), (1 << 23) - 1);
    return value & 0xFFFFFF;
}

} // namespace ue_tracking
