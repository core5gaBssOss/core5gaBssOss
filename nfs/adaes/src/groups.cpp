#include "groups.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <chrono>
#include <set>

namespace adaes {

using nlohmann::json;

Way way_of(const json& analytics_data) {
    Way out;
    for (const auto& slot : analytics_data.value("ueMobilityInfos", json::array())) {
        const auto from = sbi_core::parse_rfc3339(slot.value("ts", ""));
        if (!from.has_value() || !slot.contains("duration")) {
            continue;
        }
        // Here a slot is of one cell; one of several says not which.
        const auto& places = slot.at("locInfo");
        const auto cells =
            places.size() == 1
                ? places.at(0).at("loc").value("/nwAreaInfo/ncgis"_json_pointer, json::array())
                : json::array();
        if (cells.size() != 1) {
            continue;
        }
        const auto begin =
            std::chrono::duration_cast<std::chrono::seconds>(from->time_since_epoch()).count();
        out.push_back({.from = begin,
                       .to = begin + slot.at("duration").get<std::int64_t>(),
                       .cell = cells.at(0).dump()});
    }
    std::ranges::sort(out, {}, &Stay::from);
    return out;
}

bool together(const Way& one, const Way& other) {
    std::int64_t known = 0;
    std::int64_t same = 0;
    std::set<std::string> cells;
    for (const auto& a : one) {
        for (const auto& b : other) {
            const auto both = std::min(a.to, b.to) - std::max(a.from, b.from);
            if (both <= 0) {
                continue;
            }
            known += both;
            if (a.cell == b.cell) {
                same += both;
                cells.insert(a.cell);
            }
        }
    }
    return cells.size() >= 2 && same * 5 >= known * 4;
}

std::vector<std::string> members_of(const json& subscription) {
    return subscription.value("/analyticsFilt/valTrgUes"_json_pointer, std::vector<std::string>{});
}

std::optional<std::string> group_error(const json& subscription) {
    if (subscription.at("analyticsType").at("category") != "STATISTICS") {
        return "analyticsType: only STATISTICS are supported";
    }
    if (subscription.value("analyticsId", "GROUP_ROUTE") != "GROUP_ROUTE") {
        return "analyticsId: only GROUP_ROUTE is supported";
    }
    for (const char* name : {"confLevel", "timeInterval"}) {
        if (subscription.contains(name)) {
            return std::string(name) + " is not supported";
        }
    }
    for (const char* name : {"groupId", "area", "profiles", "deviation"}) {
        if (subscription.value("analyticsFilt", json::object()).contains(name)) {
            return "analyticsFilt: " + std::string(name) + " is not supported";
        }
    }
    const auto members = members_of(subscription);
    constexpr std::size_t kMost = 100;
    if (std::set(members.begin(), members.end()).size() < 2 || members.size() > kMost) {
        return "analyticsFilt: valTrgUes with 2 to 100 phones is needed";
    }
    if (std::ranges::any_of(members, [](const std::string& phone) {
            return !phone.starts_with("msisdn-") && !phone.starts_with("extid-");
        })) {
        return "analyticsFilt: valTrgUes have to be GPSIs (msisdn- or extid-)";
    }
    if (!subscription.at("notifUri").get<std::string>().starts_with("https://")) {
        return "notifUri: an https URI is needed";
    }
    return std::nullopt;
}

std::optional<json> group_routes(const json& subscription, const std::map<std::string, Way>& ways) {
    std::vector<std::string> phones;
    for (const auto& phone : members_of(subscription)) {
        const auto found = ways.find(phone);
        if (found != ways.end() && !found->second.empty()) {
            phones.push_back(phone);
        }
    }
    std::ranges::sort(phones);
    phones.erase(std::ranges::unique(phones).begin(), phones.end());
    if (phones.size() < 2) {
        return std::nullopt;
    }
    // A group begins with the first phone that is in none yet. Each of it travels with that one.
    json groups = json::array();
    std::set<std::string> placed;
    for (auto first = phones.begin(); first != phones.end(); ++first) {
        if (placed.contains(*first)) {
            continue;
        }
        json group = json::array({*first});
        for (auto next = std::next(first); next != phones.end(); ++next) {
            if (!placed.contains(*next) && together(ways.at(*first), ways.at(*next))) {
                placed.insert(*next);
                group.push_back(*next);
            }
        }
        if (group.size() > 1) {
            groups.push_back({{"routeId", "route-" + std::to_string(groups.size() + 1)},
                              {"valUes", std::move(group)}});
        }
    }
    json out{{"analyticsId", "GROUP_ROUTE"}};
    if (!groups.empty()) {
        out["ueGroupRoute"] = std::move(groups);
    }
    return std::optional<json>(std::in_place, std::move(out));
}

} // namespace adaes
