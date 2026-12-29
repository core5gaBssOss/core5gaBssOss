#include "ue_tracking/positions.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace ue_tracking {

using nlohmann::json;

namespace {

std::optional<Coordinates> point(const json& at) {
    if (!at.is_object() || !at.contains("lat") || !at.contains("lon")) {
        return std::nullopt;
    }
    return Coordinates{at.at("lat").get<double>(), at.at("lon").get<double>()};
}

} // namespace

tl::expected<Cells, std::string> parse_cells(const json& setting) {
    Cells out;
    try {
        for (const auto& one : setting) {
            const Coordinates at{one.at("latitude").get<double>(),
                                 one.at("longitude").get<double>()};
            if (std::abs(at.latitude) > 90 || std::abs(at.longitude) > 180) {
                throw std::out_of_range("no place on earth");
            }
            out[one.at("nr_cell_id").get<std::string>()] = at;
        }
    } catch (const std::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

std::optional<Coordinates> coordinates_of(const json& location, const Cells& cells) {
    if (const auto area = location.find("geographicArea"); area != location.end()) {
        if (area->contains("point")) {
            return point(area->at("point"));
        }
        if (const auto corners = area->find("pointList");
            corners != area->end() && !corners->empty()) {
            Coordinates sum;
            for (const auto& corner : *corners) {
                const auto at = point(corner);
                if (!at.has_value()) {
                    return std::nullopt;
                }
                sum.latitude += at->latitude;
                sum.longitude += at->longitude;
            }
            const auto count = static_cast<double>(corners->size());
            return Coordinates{sum.latitude / count, sum.longitude / count};
        }
    }
    const auto cell =
        location.value("/userLocation/nrLocation/ncgi/nrCellId"_json_pointer, std::string{});
    const auto known = cells.find(cell);
    return known == cells.end() ? std::nullopt : std::optional(known->second);
}

double metres_between(const Coordinates& a, const Coordinates& b) {
    constexpr double kEarthRadius = 6371008.8; // mean, in metres
    const auto radians = [](double degrees) { return degrees * std::numbers::pi / 180; };
    const double north = std::sin(radians(b.latitude - a.latitude) / 2);
    const double east = std::sin(radians(b.longitude - a.longitude) / 2);
    const double h =
        north * north + std::cos(radians(a.latitude)) * std::cos(radians(b.latitude)) * east * east;
    return 2 * kEarthRadius * std::asin(std::min(1.0, std::sqrt(h)));
}

std::vector<Near> near(const std::string& host,
                       double range,
                       const std::map<std::string, UeState>& ues,
                       const Cells& cells) {
    const auto it = ues.find(host);
    const auto here = it == ues.end() ? std::nullopt : coordinates_of(it->second.location, cells);
    std::vector<Near> out;
    if (!here.has_value()) {
        return out;
    }
    for (const auto& [gpsi, state] : ues) {
        const auto there = coordinates_of(state.location, cells);
        if (gpsi == host || !there.has_value()) {
            continue;
        }
        if (const auto metres = metres_between(*here, *there); metres <= range) {
            out.push_back({.gpsi = gpsi, .location = state.location, .metres = metres});
        }
    }
    std::ranges::stable_sort(out, {}, &Near::metres);
    return out;
}

} // namespace ue_tracking
