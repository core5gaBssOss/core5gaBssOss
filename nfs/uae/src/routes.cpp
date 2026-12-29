#include "routes.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <numbers>
#include <queue>
#include <stdexcept>
#include <utility>

namespace uae {

using nlohmann::json;

namespace {

struct Spot { // metres east and north of the start
    double east = 0;
    double north = 0;
};

double between(const Spot& a, const Spot& b) {
    return std::hypot(a.east - b.east, a.north - b.north);
}

// Good for the some ten kilometres of a flight.
class Plane {
public:
    explicit Plane(const ue_tracking::Coordinates& origin)
        : origin_(origin),
          per_longitude_(kPerDegree * std::cos(origin.latitude * std::numbers::pi / 180)) {}
    Spot spot(const ue_tracking::Coordinates& at) const {
        const double east = std::remainder(at.longitude - origin_.longitude, 360.0);
        return {east * per_longitude_, (at.latitude - origin_.latitude) * kPerDegree};
    }
    ue_tracking::Coordinates coordinates(const Spot& at) const {
        return {origin_.latitude + at.north / kPerDegree,
                std::remainder(origin_.longitude + at.east / per_longitude_, 360.0)};
    }

private:
    static constexpr double kPerDegree = 6371008.8 * std::numbers::pi / 180;
    ue_tracking::Coordinates origin_;
    double per_longitude_;
};

struct Circle {
    Spot middle;
    double radius = 0;
};

double from_line(const Spot& point, const Spot& a, const Spot& b) {
    const double east = b.east - a.east;
    const double north = b.north - a.north;
    const double square = east * east + north * north;
    double along = 0;
    if (square > 0) {
        along = std::clamp(
            ((point.east - a.east) * east + (point.north - a.north) * north) / square, 0.0, 1.0);
    }
    return between(point, {a.east + along * east, a.north + along * north});
}

class Search {
public:
    Search(const Plane& plane, const Sky& sky, const std::vector<Coverage>& usable)
        : step_(sky.step) {
        for (const auto& area : sky.closed) {
            closed_.push_back({plane.spot(area.middle), area.radius});
        }
        for (const auto& cell : usable) {
            covered_.push_back({plane.spot(cell.middle), cell.radius});
        }
    }

    bool open(const Spot& at) const {
        return std::ranges::none_of(
                   closed_, [&](const Circle& c) { return between(at, c.middle) <= c.radius; }) &&
               std::ranges::any_of(
                   covered_, [&](const Circle& c) { return between(at, c.middle) <= c.radius; });
    }
    // The closed areas exactly, the coverage at a quarter of the step.
    bool clear(const Spot& a, const Spot& b) const {
        if (std::ranges::any_of(
                closed_, [&](const Circle& c) { return from_line(c.middle, a, b) <= c.radius; })) {
            return false;
        }
        const int parts = std::max(1, static_cast<int>(std::ceil(between(a, b) * 4 / step_)));
        for (int i = 0; i <= parts; ++i) {
            const double t = static_cast<double>(i) / parts;
            const Spot at{a.east + t * (b.east - a.east), a.north + t * (b.north - a.north)};
            if (std::ranges::none_of(
                    covered_, [&](const Circle& c) { return between(at, c.middle) <= c.radius; })) {
                return false;
            }
        }
        return true;
    }

    // A* over a grid that has the start on one of its points.
    std::vector<Spot> way(const Spot& start, const Spot& end, double detour) const {
        const auto low = [&](double a, double b) {
            return static_cast<int>(std::floor((std::min(a, b) - detour) / step_));
        };
        const auto high = [&](double a, double b) {
            return static_cast<int>(std::ceil((std::max(a, b) + detour) / step_));
        };
        const int west = low(start.east, end.east);
        const int south = low(start.north, end.north);
        const int columns = high(start.east, end.east) - west + 1;
        const int rows = high(start.north, end.north) - south + 1;
        const auto nodes = static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows);
        const std::size_t goal = nodes; // the end itself, reached from the points around it
        const auto spot = [&](std::size_t node) {
            if (node == goal) {
                return end;
            }
            const auto column = static_cast<int>(node % static_cast<std::size_t>(columns));
            const auto row = static_cast<int>(node / static_cast<std::size_t>(columns));
            return Spot{(west + column) * step_, (south + row) * step_};
        };
        std::vector<double> cost(nodes + 1, std::numeric_limits<double>::infinity());
        std::vector<std::size_t> before(nodes + 1, goal);
        using Next = std::pair<double, std::size_t>;
        std::priority_queue<Next, std::vector<Next>, std::greater<>> queue;
        const std::size_t first =
            static_cast<std::size_t>(-south) * static_cast<std::size_t>(columns) +
            static_cast<std::size_t>(-west);
        cost[first] = 0;
        queue.emplace(between(start, end), first);
        while (!queue.empty()) {
            const auto [estimate, node] = queue.top();
            queue.pop();
            const Spot here = spot(node);
            if (node == goal) {
                break;
            }
            if (estimate > cost[node] + between(here, end) + 1e-6) {
                continue; // a shorter way was found since
            }
            const auto visit = [&](std::size_t next) {
                const Spot there = spot(next);
                const double sum = cost[node] + between(here, there);
                if (sum < cost[next] - 1e-9 && clear(here, there)) {
                    cost[next] = sum;
                    before[next] = node;
                    queue.emplace(sum + between(there, end), next);
                }
            };
            if (between(here, end) <= 1.5 * step_) {
                visit(goal);
            }
            const auto column = static_cast<int>(node % static_cast<std::size_t>(columns));
            const auto row = static_cast<int>(node / static_cast<std::size_t>(columns));
            for (int up = -1; up <= 1; ++up) {
                for (int right = -1; right <= 1; ++right) {
                    if ((up != 0 || right != 0) && row + up >= 0 && row + up < rows &&
                        column + right >= 0 && column + right < columns) {
                        visit(static_cast<std::size_t>(row + up) *
                                  static_cast<std::size_t>(columns) +
                              static_cast<std::size_t>(column + right));
                    }
                }
            }
        }
        if (cost[goal] == std::numeric_limits<double>::infinity()) {
            return {};
        }
        std::vector<Spot> out{end};
        for (auto node = before[goal]; node != first; node = before[node]) {
            out.push_back(spot(node));
        }
        out.push_back(start);
        std::ranges::reverse(out);
        return straight(out);
    }

private:
    // Leaves out what is between two places that see each other.
    std::vector<Spot> straight(const std::vector<Spot>& way) const {
        std::vector<Spot> out{way.front()};
        for (std::size_t at = 0; at + 1 < way.size();) {
            std::size_t next = way.size() - 1;
            while (next > at + 1 && !clear(way[at], way[next])) {
                --next;
            }
            out.push_back(way[next]);
            at = next;
        }
        return out;
    }

    double step_;
    std::vector<Circle> closed_;
    std::vector<Circle> covered_;
};

ue_tracking::Coordinates middle_of(const json& one) {
    const ue_tracking::Coordinates at{one.at("latitude").get<double>(),
                                      one.at("longitude").get<double>()};
    if (std::abs(at.latitude) > 90 || std::abs(at.longitude) > 180) {
        throw std::out_of_range("no place on earth");
    }
    return at;
}

double positive(const json& of, const char* name) {
    const auto value = of.at(name).get<double>();
    if (!(value > 0)) {
        throw std::out_of_range(std::string(name) + " must be more than 0");
    }
    return value;
}

std::optional<int> number(const json& of, const char* name) {
    const auto it = of.find(name);
    return it == of.end() ? std::nullopt : std::optional(it->get<int>());
}

} // namespace

tl::expected<Sky, std::string> parse_sky(const json& setting) {
    try {
        Sky out{.step = positive(setting, "step_metres"),
                .detour = positive(setting, "detour_metres"),
                .longest = positive(setting, "longest_flight_metres"),
                .top_speed = positive(setting, "top_speed_metres_per_second"),
                .closed = {},
                .coverage = {}};
        // Bounds the search: (longest + 2 detour)^2 / step^2 points.
        if ((out.longest + 2 * out.detour) / out.step > 500) {
            throw std::out_of_range("step_metres is too small for flights that long");
        }
        for (const auto& one : setting.at("closed_areas")) {
            out.closed.push_back({middle_of(one), positive(one, "radius_metres")});
        }
        for (const auto& one : setting.at("coverage")) {
            out.coverage.push_back({.middle = middle_of(one),
                                    .radius = positive(one, "radius_metres"),
                                    .rsrp = number(one, "nr_rsrp"),
                                    .rsrq = number(one, "nr_rsrq"),
                                    .packet_loss = number(one, "packet_loss_rate"),
                                    .availability = number(one, "availability_percent")});
        }
        return out;
    } catch (const std::exception& e) {
        return tl::make_unexpected(e.what());
    }
}

bool good_enough(const Coverage& cell, const json& wanted, std::optional<int> available) {
    const auto least = [&](const char* name, const std::optional<int>& has) {
        const auto wish = number(wanted, name);
        return !wish.has_value() || (has.has_value() && *has >= *wish);
    };
    const auto loss = number(wanted, "packetLossThrldHigh");
    return least("nrRsrpThrldLow", cell.rsrp) && least("nrRsrqThrldLow", cell.rsrq) &&
           (!loss.has_value() || (cell.packet_loss.has_value() && *cell.packet_loss <= *loss)) &&
           (!available.has_value() ||
            (cell.availability.has_value() && *cell.availability >= *available));
}

tl::expected<std::vector<Place>, std::string>
plan(const Place& start, const Place& end, const Sky& sky, const std::vector<Coverage>& usable) {
    if (ue_tracking::metres_between(start.at, end.at) > sky.longest) {
        return tl::make_unexpected("the flight is longer than the operator plans");
    }
    const Plane plane(start.at);
    const Search search(plane, sky, usable);
    const Spot from = plane.spot(start.at);
    const Spot to = plane.spot(end.at);
    if (!search.open(from) || !search.open(to)) {
        return tl::make_unexpected(
            "the start or the end is in a closed area or has not the wanted radio quality");
    }
    const auto way = search.way(from, to, sky.detour);
    if (way.empty()) {
        return tl::make_unexpected(
            "no way with the wanted radio quality goes around the closed areas");
    }
    double length = 0;
    for (std::size_t i = 1; i < way.size(); ++i) {
        length += between(way[i - 1], way[i]);
    }
    if (length > sky.top_speed * (end.time - start.time)) {
        return tl::make_unexpected("the way cannot be flown in the time given");
    }
    std::vector<Place> out;
    const auto add = [&](const Spot& at, double flown) {
        const double part = length > 0 ? flown / length : 0.5;
        Place place{.at = plane.coordinates(at),
                    .altitude = std::nullopt,
                    .time = start.time + part * (end.time - start.time)};
        if (start.altitude.has_value() && end.altitude.has_value()) {
            place.altitude = *start.altitude + part * (*end.altitude - *start.altitude);
        }
        out.push_back(place);
    };
    double flown = 0;
    for (std::size_t i = 1; i + 1 < way.size(); ++i) {
        flown += between(way[i - 1], way[i]);
        add(way[i], flown);
    }
    if (out.empty()) { // the straight way: the answer needs one place at least
        add({(from.east + to.east) / 2, (from.north + to.north) / 2}, length / 2);
    }
    return out;
}

} // namespace uae
