#include "dispersion.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "analytics.hpp"
#include "ue_communication.hpp"

namespace nwdaf {

namespace {

using nlohmann::json;
using Clock = std::chrono::system_clock;

struct Place {
    json where; // {"tai", "ncgi"}, or a Snssai
    bool slice = false;
    double octets = 0;
    std::set<std::string> supis;
};

// The operator's thresholds, or those of the request; and the classes it asks for (all if empty).
struct Criteria {
    DispersionConfig limits;
    std::set<std::string> classes;
};

Criteria criteria(const json& asked, const DispersionConfig& config) {
    Criteria out{config, {}};
    const auto reqs = asked.value("disperReqs", json::array());
    if (reqs.empty()) {
        return out;
    }
    for (const auto& one : reqs.front().value("classCriters", json::array())) {
        const auto name = one.at("disperClass").get<std::string>();
        const auto threshold = one.at("classThreshold").get<std::int64_t>();
        // A traveller is below the threshold of the camper (TS 29.520 DispersionClass).
        (name == "FIXED" ? out.limits.fixed_above : out.limits.camper_above) = threshold;
        out.classes.insert(name);
    }
    for (const auto& one : reqs.front().value("rankCriters", json::array())) {
        out.limits.high_above = one.at("highBase").get<std::int64_t>();
        out.limits.low_below = one.at("lowBase").get<std::int64_t>();
    }
    return out;
}

const char* class_of(double percent, const DispersionConfig& limits) {
    return percent > static_cast<double>(limits.fixed_above)    ? "FIXED"
           : percent > static_cast<double>(limits.camper_above) ? "CAMPER"
                                                                : "TRAVELLER";
}

std::int64_t rank_of(double percent, const DispersionConfig& limits) {
    return percent > static_cast<double>(limits.high_above)  ? 1
           : percent < static_cast<double>(limits.low_below) ? 3
                                                             : 2;
}

// An area without cells is of its tracking areas, and the other way round.
bool in_area(const json& where, const json& area) {
    return std::ranges::any_of(
               area.value("tais", json::array()),
               [&](const json& tai) { return tai_key(tai) == tai_key(where.at("tai")); }) ||
           std::ranges::any_of(area.value("ncgis", json::array()), [&](const json& cell) {
               const auto id = [](const json& ncgi) {
                   auto made = ncgi.value("plmnId", json()).dump() + ncgi.value("nrCellId", "");
                   std::ranges::transform(made, made.begin(), [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
                   return made;
               };
               return id(cell) == id(where.at("ncgi"));
           });
}

} // namespace

std::optional<DispersionConfig> parse_dispersion_config(const json& config, std::string& error) {
    DispersionConfig out;
    try {
        const auto given = config.value("dispersion", json::object());
        out.fixed_above = given.value("fixed_above_percent", out.fixed_above);
        out.camper_above = given.value("camper_above_percent", out.camper_above);
        out.high_above = given.value("high_above_percent", out.high_above);
        out.low_below = given.value("low_below_percent", out.low_below);
    } catch (const json::exception& e) {
        error = std::string("dispersion: ") + e.what();
        return std::nullopt;
    }
    if (out.camper_above < 1 || out.fixed_above <= out.camper_above || out.fixed_above > 100 ||
        out.low_below < 1 || out.high_above < out.low_below || out.high_above > 100) {
        error = "dispersion: percentages from 1 to 100, with camper_above_percent less than "
                "fixed_above_percent and low_below_percent not more than high_above_percent";
        return std::nullopt;
    }
    return out;
}

std::vector<sbi_gen::DispersionInfo> dispersion(const std::vector<json>& usage,
                                                const std::vector<json>& locations,
                                                const json& asked,
                                                const std::vector<std::string>& supis,
                                                const DispersionPeriod& period,
                                                const DispersionConfig& config) {
    const std::set<std::string> targets(supis.begin(), supis.end());
    const auto stays = nr_location_stays(locations, nullptr);
    std::map<std::string, Place> places;
    double total = 0;
    auto first = Clock::time_point::max();
    auto last = Clock::time_point::min();
    const auto add = [&](const json& where, bool slice, const std::string& supi, double octets) {
        auto& place = places[(slice ? "s" : "l") + where.dump()];
        place.where = where;
        place.slice = slice;
        place.octets += octets;
        place.supis.insert(supi);
    };
    for (const auto& supi : targets) {
        const auto found = stays.find(supi);
        for (const auto& session : usage_sessions(usage, supi)) {
            for (std::size_t i = 1; i < session.reports.size(); ++i) {
                const auto& from = session.reports[i - 1];
                const auto& to = session.reports[i];
                const auto [ul, dl] = usage_growth(from, to);
                const double octets = static_cast<double>(ul) + static_cast<double>(dl);
                if (from.at < period.from || to.at > period.to || octets <= 0) {
                    continue;
                }
                first = std::min(first, from.at);
                last = std::max(last, to.at);
                total += octets;
                if (session.snssai) {
                    add(*session.snssai, true, supi, octets);
                }
                if (found == stays.end()) {
                    continue;
                }
                const auto& cells = found->second;
                for (std::size_t c = 0; c < cells.size(); ++c) {
                    const auto entered = std::max(cells[c].at, from.at);
                    const auto left =
                        c + 1 < cells.size() ? std::min(cells[c + 1].at, to.at) : to.at;
                    if (left > entered) {
                        add(cells[c].where,
                            false,
                            supi,
                            octets * std::chrono::duration<double>(left - entered).count() /
                                std::chrono::duration<double>(to.at - from.at).count());
                    }
                }
            }
        }
    }

    std::optional<std::vector<sbi_gen::Snssai>> slices;
    for (const char* name : {"snssais", "snssaia"}) { // the EventSubscription spells it so
        if (asked.contains(name)) {
            slices = asked.at(name).get<std::vector<sbi_gen::Snssai>>();
        }
    }
    const auto area = asked.find("networkArea");
    std::vector<Place> chosen;
    for (auto& [key, place] : places) {
        const bool wanted =
            place.slice           ? slices && std::ranges::any_of(*slices,
                                                        [&](const auto& one) {
                                                            return same_snssai(place.where, one);
                                                        })
            : area == asked.end() ? !slices
                                  : in_area(place.where, *area);
        if (wanted) {
            chosen.push_back(std::move(place));
        }
    }

    const auto [limits, classes] = criteria(asked, config);
    const auto reqs = asked.value("disperReqs", json::array());
    const auto req = reqs.empty() ? json::object() : reqs.front();
    if (req.contains("dispOrderCriter") && req.at("dispOrderCriter") != "TIME_SLOT_START") {
        // Rank 1 is the highest, so the ranks ascend from the most data to the least.
        const bool most_first = (req.value("order", std::string{}) == "DESCENDING") !=
                                (req.at("dispOrderCriter") == "RANKING");
        std::ranges::stable_sort(chosen, [&](const Place& a, const Place& b) {
            return most_first ? a.octets > b.octets : a.octets < b.octets;
        });
    }
    const auto subsets = asked.value("listOfAnaSubsets", std::vector<std::string>{});
    const auto subset = [&](const char* name) {
        return subsets.empty() || std::ranges::find(subsets, name) != subsets.end();
    };

    sbi_gen::DispersionInfo info;
    for (const auto& place : chosen) {
        if (period.max_objects &&
            std::cmp_greater_equal(info.disperCollects.size(), *period.max_objects)) {
            break;
        }
        const double percent = 100.0 * place.octets / total;
        const std::string is = class_of(percent, limits);
        if (!classes.empty() && !classes.contains(is)) {
            continue;
        }
        sbi_gen::DispersionCollection_Nnwdaf_EventsSubscription one;
        try {
            if (place.slice) {
                one.snssai = place.where.get<sbi_gen::Snssai>();
            } else {
                one.ueLoc = json{{"nrLocation", place.where}}.get<sbi_gen::UserLocation>();
            }
        } catch (const json::exception&) {
            continue; // not the shape of TS 29.571
        }
        if (subset("DISPER_AMOUNT")) {
            one.disperAmount = std::llround(place.octets);
        }
        if (subset("RANKING")) {
            one.usageRank = rank_of(percent, limits);
        }
        if (targets.size() == 1) {
            if (subset("DISPER_CLASS")) {
                one.disperClass = json(is).get<sbi_gen::DispersionClass>();
            }
        } else {
            one.supis.emplace(place.supis.begin(), place.supis.end());
            one.ueRatio = std::max<std::int64_t>(
                1,
                std::llround(100.0 * static_cast<double>(place.supis.size()) /
                             static_cast<double>(targets.size())));
        }
        info.disperCollects.push_back(std::move(one));
    }
    if (info.disperCollects.empty()) {
        return {};
    }
    info.tsStart = sbi_core::format_rfc3339(first);
    info.tsDuration = std::chrono::duration_cast<std::chrono::seconds>(last - first).count();
    info.disperType.value = "DVDA";
    return {std::move(info)};
}

std::optional<std::pair<std::string, std::string>>
dispersion_request_error(const json& asked,
                         const std::optional<sbi_gen::TargetUeInformation>& target,
                         const DispersionConfig& config) {
    using Error = std::pair<std::string, std::string>;
    if (!target || !target->supis || target->supis->empty() || target->gpsis ||
        target->intGroupIds || target->anyUe.value_or(false)) {
        return Error{"tgtUe",
                     "DISPERSION is computed for the UEs named by supis: the usage of any UE or of "
                     "a group is not collected (ADR-0941)"};
    }
    const bool one_ue = std::set(target->supis->begin(), target->supis->end()).size() == 1;
    for (const char* name : {"appIds",
                             "fineGranAreas",
                             "visitedAreas",
                             "spatialGranSizeTa",
                             "spatialGranSizeCell",
                             "temporalGranSize"}) {
        if (asked.contains(name)) {
            return Error{name,
                         "the dispersion is known per cell and S-NSSAI over the whole period, so " +
                             std::string(name) + " is not served (ADR-0941)"};
        }
    }
    if (asked.value("locGranularity", std::string("CELL_LEVEL")) != "CELL_LEVEL") {
        return Error{"locGranularity", "locations are served at CELL_LEVEL"};
    }
    if (const auto area = asked.find("networkArea"); area != asked.end()) {
        if (area->contains("ecgis") || area->contains("gRanNodeIds") ||
            (!area->contains("tais") && !area->contains("ncgis"))) {
            return Error{"networkArea", "an area is served as tais and ncgis"};
        }
    }
    for (const auto& subset : asked.value("listOfAnaSubsets", std::vector<std::string>{})) {
        if (subset != "DISPER_AMOUNT" && subset != "RANKING" &&
            !(subset == "DISPER_CLASS" && one_ue)) {
            return Error{"listOfAnaSubsets",
                         subset + " is not served: DISPER_AMOUNT and RANKING are, and DISPER_CLASS "
                                  "for one UE"};
        }
    }
    const auto reqs = asked.value("disperReqs", json::array());
    if (reqs.empty()) {
        return std::nullopt;
    }
    const auto& req = reqs.front();
    const auto by = req.value("dispOrderCriter", std::string("DISPERSION"));
    if (reqs.size() > 1 || req.at("disperType") != "DVDA" || by == "PERCENTILE_RANKING" ||
        req.value("order", std::string{}) == "CROSSED" ||
        req.value("rankCriters", json::array()).size() > 1) {
        return Error{"disperReqs",
                     "one requirement is served, of the type DVDA, with one ranking criterion and "
                     "any order but by percentile rank: transactions are not counted (ADR-0941)"};
    }
    std::set<std::string> named;
    for (const auto& one : req.value("classCriters", json::array())) {
        const auto name = one.at("disperClass").get<std::string>();
        const bool below = name == "TRAVELLER";
        if (!one_ue || (name != "FIXED" && name != "CAMPER" && !below) ||
            one.at("thresMatch") != (below ? "DESCENDING" : "ASCENDING") ||
            !named.insert(name).second) {
            return Error{"disperReqs",
                         "classCriters are served for one UE: FIXED and CAMPER above their "
                         "threshold (ASCENDING), TRAVELLER below it (DESCENDING), each once"};
        }
    }
    const auto limits = criteria(asked, config).limits;
    if (limits.camper_above >= limits.fixed_above || limits.low_below > limits.high_above) {
        return Error{"disperReqs",
                     "the threshold of FIXED must be above that of the others, and highBase not "
                     "below lowBase"};
    }
    return std::nullopt;
}

} // namespace nwdaf
