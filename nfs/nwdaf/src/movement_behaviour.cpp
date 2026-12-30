#include "movement_behaviour.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <set>

#include "analytics.hpp"

namespace nwdaf {

namespace {

using nlohmann::json;

std::string cell_key(const json& ncgi) {
    const auto plmn = ncgi.value("plmnId", json::object());
    auto cell = ncgi.value("nrCellId", std::string{});
    std::ranges::transform(
        cell, cell.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return plmn.value("mcc", "") + "-" + plmn.value("mnc", "") + "-" + cell;
}

bool named(const std::optional<sbi_gen::TargetUeInformation>& target) {
    return target && target->supis && !target->supis->empty();
}

} // namespace

std::vector<sbi_gen::MovBehavInfo>
movement_behaviour(const std::vector<json>& locations,
                   const json& asked,
                   const std::optional<sbi_gen::TargetUeInformation>& target,
                   std::chrono::system_clock::time_point from,
                   std::chrono::system_clock::time_point to) {
    const auto stays = nr_location_stays(locations, nullptr);
    if (stays.empty() || to <= from) {
        return {};
    }
    const auto area = asked.value("networkArea", json::object());
    std::set<std::string> tais;
    std::set<std::string> cells;
    for (const auto& tai : area.value("tais", json::array())) {
        tais.insert(tai_key(tai));
    }
    for (const auto& ncgi : area.value("ncgis", json::array())) {
        cells.insert(cell_key(ncgi));
    }
    const auto inside = [&](const json& where) {
        return tais.contains(tai_key(where.at("tai"))) ||
               cells.contains(cell_key(where.at("ncgi")));
    };

    std::vector<sbi_gen::Supi> present;
    std::int64_t moved = 0;
    for (const auto& [supi, list] : stays) {
        if (named(target) && std::ranges::find(*target->supis, supi) == target->supis->end()) {
            continue;
        }
        bool was_there = false;
        bool changed = false;
        for (std::size_t i = 0; i < list.size() && list[i].at < to; ++i) {
            const auto left = i + 1 < list.size() ? std::min(list[i + 1].at, to) : to;
            const bool here = inside(list[i].where);
            was_there = was_there || (here && left > from);
            changed = changed || (i > 0 && list[i].at > from &&
                                  cell_key(list[i].where.at("ncgi")) !=
                                      cell_key(list[i - 1].where.at("ncgi")) &&
                                  (here || inside(list[i - 1].where)));
        }
        if (was_there) {
            present.push_back(supi);
            moved += changed ? 1 : 0;
        }
    }

    const auto subsets = asked.value("listOfAnaSubsets", std::vector<std::string>{});
    const auto subset = [&](const char* name) {
        return subsets.empty() || std::ranges::find(subsets, name) != subsets.end();
    };
    sbi_gen::MovBehav slot;
    slot.tsStart = sbi_core::format_rfc3339(from);
    slot.tsDuration = std::chrono::duration_cast<std::chrono::seconds>(to - from).count();
    if (subset("NUM_OF_UE")) {
        slot.numOfUe = static_cast<std::int64_t>(present.size());
    }
    if (subset("MOV_UE_RATIO") && !present.empty()) {
        slot.ratio =
            std::lround(100.0 * static_cast<double>(moved) / static_cast<double>(present.size()));
    }
    std::vector<sbi_gen::MovBehavInfo> out(1);
    if (named(target) && !present.empty()) {
        out[0].supis = std::move(present);
    }
    out[0].movBehavs = {std::move(slot)};
    return out;
}

std::optional<std::pair<std::string, std::string>>
movement_request_error(const json& asked,
                       const std::optional<sbi_gen::TargetUeInformation>& target) {
    using Error = std::pair<std::string, std::string>;
    if (named(target) == (target && target->anyUe.value_or(false))) {
        return Error{"tgtUe", "MOVEMENT_BEHAVIOUR needs either anyUe or supis"};
    }
    const auto asks_more = json(*target);
    for (const auto& [name, value] : asks_more.items()) {
        if (name != "anyUe" && name != "supis") {
            return Error{"tgtUe", "only anyUe and supis are served, not " + name};
        }
    }
    const auto area = asked.value("networkArea", json::object());
    if (area.value("tais", json::array()).empty() && area.value("ncgis", json::array()).empty()) {
        return Error{"networkArea", "MOVEMENT_BEHAVIOUR needs the tais or ncgis of an area"};
    }
    for (const char* name : {"ecgis", "gRanNodeIds"}) {
        if (area.contains(name)) {
            return Error{"networkArea", std::string("an area by ") + name + " is not served"};
        }
    }
    for (const char* name : {"fineGranAreas", "locOrientation", "movBehavReqs"}) {
        if (asked.contains(name)) {
            return Error{name, std::string(name) + " needs positions finer than a cell (ADR-0944)"};
        }
    }
    for (const auto& subset : asked.value("listOfAnaSubsets", std::vector<std::string>{})) {
        if (subset != "NUM_OF_UE" && subset != "MOV_UE_RATIO") {
            return Error{"listOfAnaSubsets",
                         subset + " is not served: no NF here measures speed or direction"};
        }
    }
    return std::nullopt;
}

} // namespace nwdaf
