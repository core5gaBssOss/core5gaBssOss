#include "places.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

#include "ue_tracking/areas.hpp"

namespace seal {

using nlohmann::json;
using ue_tracking::Coordinates;

namespace {

constexpr std::array kConditions{"CELL", "ECGI", "TA_RA", "GPS", "VAL_SERVICE_AREA"};

Coordinates corner(const json& point) {
    return {point.at("lat").get<double>(), point.at("lon").get<double>()};
}
// A ServArea for ue_tracking::in_area.
json as_service_area(const json& area) {
    json out = json::object();
    if (const auto shapes = area.find("geographicAreas"); shapes != area.end()) {
        out["geographicAreaList"] = *shapes;
    }
    if (const auto network = area.find("nwAreaInfo"); network != area.end()) {
        for (const auto& [from, to] : {std::pair{"ncgis", "ncgiList"}, {"tais", "taiList"}}) {
            if (network->contains(from)) {
                out[to] = network->at(from);
            }
        }
    }
    return out;
}

// On a plane around `at`, which is right for the distances that matter here.
double metres_to_side(const Coordinates& at, const Coordinates& a, const Coordinates& b) {
    constexpr double kMetresPerDegree = 6371008.8 * std::numbers::pi / 180;
    const double east = std::cos(at.latitude * std::numbers::pi / 180);
    const auto x = [&](const Coordinates& p) {
        return std::remainder(p.longitude - at.longitude, 360.0) * east * kMetresPerDegree;
    };
    const auto y = [&](const Coordinates& p) {
        return (p.latitude - at.latitude) * kMetresPerDegree;
    };
    const double dx = x(b) - x(a);
    const double dy = y(b) - y(a);
    const double length = dx * dx + dy * dy;
    const double part = length == 0 ? 0 : std::clamp(-(x(a) * dx + y(a) * dy) / length, 0.0, 1.0);
    return std::hypot(x(a) + part * dx, y(a) + part * dy);
}

Refusal bad(const std::string& why, const std::string& where) {
    return {.status = 400, .why = why, .where = where};
}

} // namespace

bool PlaceBook::set(const std::string& gpsi, json location, std::optional<Clock::time_point> at) {
    location.erase("ageOfLocationInfo"); // it is another one each time
    const std::lock_guard lock(mutex_);
    if (location.empty()) {
        return places_.erase(gpsi) > 0;
    }
    auto& place = places_[gpsi];
    if (place.location == location) {
        return false;
    }
    place = {.location = std::move(location), .since = at};
    return true;
}

std::optional<Place> PlaceBook::of(const std::string& gpsi) const {
    const std::lock_guard lock(mutex_);
    const auto found = places_.find(gpsi);
    return found == places_.end() ? std::nullopt : std::optional(found->second);
}

std::optional<std::string>
gpsi_of(const ValServices& services, const std::set<std::string>& of, const json& target) {
    for (const auto& id : of) {
        const auto* service = find_service(services, id);
        const auto* user = service == nullptr ? nullptr : service->find(target);
        if (user != nullptr && !user->gpsi.empty()) {
            return user->gpsi;
        }
    }
    return std::nullopt;
}

std::optional<std::string> unusable_shape(const json& shape) {
    if (shape.contains("pointList")) {
        return shape.at("pointList").size() >= 3
                   ? std::nullopt
                   : std::optional<std::string>("a polygon has three corners or more");
    }
    return shape.contains("point") && shape.contains("uncertainty")
               ? std::nullopt
               : std::optional<std::string>("only polygons and circles can be compared");
}

std::optional<std::string> unusable_area(const json& area) {
    if (area.contains("civicAddresses")) {
        return "street addresses cannot be compared";
    }
    for (const auto& shape : area.value("geographicAreas", json::array())) {
        if (const auto why = unusable_shape(shape)) {
            return why;
        }
    }
    const auto network = area.value("nwAreaInfo", json::object());
    if (network.contains("ecgis") || network.contains("gRanNodeIds")) {
        return "only NR cells and tracking areas can be compared";
    }
    if (as_service_area(area).empty()) {
        return "the area is empty";
    }
    return std::nullopt;
}

json area_of(json shape) {
    json area = json::object();
    area["geographicAreas"] = json::array({std::move(shape)});
    return json::array({std::move(area)});
}

std::optional<bool> inside(const json& areas, const json& location, const Cells& cells) {
    bool known = false;
    for (const auto& area : areas) {
        const auto is = ue_tracking::in_area(as_service_area(area), location, cells);
        if (is.value_or(false)) {
            return true;
        }
        known = known || is.has_value();
    }
    return known ? std::optional(false) : std::nullopt;
}

std::optional<double> metres_to(const json& areas, const json& location, const Cells& cells) {
    const auto at = ue_tracking::coordinates_of(location, cells);
    if (!at.has_value()) {
        return std::nullopt;
    }
    std::optional<double> nearest;
    for (const auto& area : areas) {
        for (const auto& shape : area.value("geographicAreas", json::array())) {
            double metres = 0;
            if (shape.contains("pointList")) {
                std::vector<Coordinates> corners;
                for (const auto& point : shape.at("pointList")) {
                    corners.push_back(corner(point));
                }
                if (!ue_tracking::in_polygon(*at, corners)) {
                    metres = metres_to_side(*at, corners.back(), corners.front());
                    for (std::size_t i = 1; i < corners.size(); ++i) {
                        metres = std::min(metres, metres_to_side(*at, corners[i - 1], corners[i]));
                    }
                }
            } else {
                metres = std::max(0.0,
                                  ue_tracking::metres_between(*at, corner(shape.at("point"))) -
                                      shape.at("uncertainty").get<double>());
            }
            nearest = std::min(metres, nearest.value_or(metres));
        }
    }
    return nearest;
}

tl::expected<Trigger, Refusal>
Trigger::parse(const json& criteria, bool in_area, std::chrono::seconds gap) {
    Trigger out;
    out.gap_ = gap;
    if (in_area) {
        out.side_ = true;
    }
    if (criteria.is_null()) {
        return out;
    }
    if (criteria.contains("repSchedules")) {
        return tl::make_unexpected(bad("a schedule is not offered", "/repSchedules"));
    }
    const auto mode = criteria.at("reportingMode").get<std::string>();
    if (mode == "PERIODIC") {
        const auto period = criteria.value("repPer", 0);
        if (period < 1) {
            return tl::make_unexpected(bad("the period is missing", "/repPer"));
        }
        out.period_ = std::max(std::chrono::seconds(period), gap);
    } else if (mode == "ON_EVENT_DETECTION") {
        out.condition_ = criteria.value("locChgCond", std::string{});
        if (std::ranges::find(kConditions, out.condition_) == kConditions.end()) {
            return tl::make_unexpected(bad("no such condition is offered", "/locChgCond"));
        }
        if (out.condition_ == "VAL_SERVICE_AREA") {
            if (!in_area) {
                return tl::make_unexpected(bad("it needs an area", "/locChgCond"));
            }
            out.side_.reset(); // the way in and the way out
        }
    } else {
        return tl::make_unexpected(bad("it is PERIODIC or ON_EVENT_DETECTION", "/reportingMode"));
    }
    if (const auto side = criteria.value("ioInd", std::string{}); !side.empty()) {
        if (!in_area || (side != "INSIDE" && side != "OUTSIDE")) {
            return tl::make_unexpected(bad("it is INSIDE or OUTSIDE of an area", "/ioInd"));
        }
        out.side_ = side == "INSIDE";
    }
    return out;
}

std::optional<std::string>
Trigger::compared(const json& location, std::optional<bool> is_inside, const Cells& cells) const {
    if (condition_.empty()) {
        return location.dump();
    }
    if (condition_ == "VAL_SERVICE_AREA") {
        return is_inside.has_value() ? std::optional<std::string>(*is_inside ? "in" : "out")
                                     : std::nullopt;
    }
    if (condition_ == "GPS") {
        const auto at = ue_tracking::coordinates_of(location, cells);
        return at.has_value() ? std::optional(json{at->latitude, at->longitude}.dump())
                              : std::nullopt;
    }
    const json::json_pointer part(condition_ == "TA_RA" ? "/userLocation/nrLocation/tai"
                                                        : "/userLocation/nrLocation/ncgi");
    return location.contains(part) ? std::optional(location.at(part).dump()) : std::nullopt;
}

bool Trigger::due(Past& past,
                  const json& location,
                  std::optional<bool> is_inside,
                  const Cells& cells,
                  Clock::time_point now) const {
    const bool right_side = !side_.has_value() || is_inside == side_;
    if (period_.has_value()) {
        return right_side && (!past.sent.has_value() || now - *past.sent >= *period_);
    }
    const auto what = compared(location, is_inside, cells);
    if (!what.has_value()) {
        return false;
    }
    past.due = right_side && (past.due || (past.last.has_value() && past.last != what));
    past.last = what;
    return past.due && (!past.sent.has_value() || now - *past.sent >= gap_);
}

void Trigger::done(Past& past, Clock::time_point now) {
    past.sent = now;
    past.due = false;
}

} // namespace seal
