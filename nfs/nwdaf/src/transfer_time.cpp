#include "transfer_time.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "analytics.hpp"

namespace nwdaf {

namespace {

using nlohmann::json;
using Clock = std::chrono::system_clock;

constexpr const char* kClasses = "E2E_DATA_VOL_TRANS_TIME_FOR_UE_LIST";
constexpr const char* kPlaces = "UE_GEOG_DIST";

bool named(const std::optional<sbi_gen::TargetUeInformation>& target) {
    return target && target->supis && !target->supis->empty();
}

// A granularity period of a cell: kbit/s (TS 28.552), by direction.
struct Period {
    Clock::time_point end;
    std::optional<double> ul;
    std::optional<double> dl;
};
using Periods = std::map<std::size_t, std::map<Clock::time_point, Period>>; // by cell

Periods periods_of(const std::vector<json>& records,
                   const std::vector<OamCell>& cells,
                   const json& asked,
                   Clock::time_point from,
                   Clock::time_point to) {
    std::optional<sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl> area;
    asked.at("networkArea").get_to(area.emplace());
    std::optional<std::vector<sbi_gen::Snssai>> slices;
    for (const char* name : {"snssais", "snssaia"}) { // the filter's and the subscription's word
        if (asked.contains(name)) {
            slices = asked.at(name).get<std::vector<sbi_gen::Snssai>>();
        }
    }
    std::optional<std::int64_t> five_qi;
    if (const auto qos = asked.value("qosRequ", json::object()); !slices && qos.contains("5qi")) {
        five_qi = qos.at("5qi").get<std::int64_t>();
    }
    Periods out;
    for (const auto& r : records) {
        const auto name = r.value("name", "");
        const auto cell = std::ranges::find(cells, r.value("measObjDn", ""), &OamCell::dn);
        const auto begin = sbi_core::parse_rfc3339(r.value("beginTime", ""));
        const auto end = sbi_core::parse_rfc3339(r.value("endTime", ""));
        if ((name != "DRB.UEThpUl" && name != "DRB.UEThpDl") || cell == cells.end() ||
            !cell_in_area(*cell, area) || !begin || !end || *begin < from || *end > to) {
            continue;
        }
        try {
            const auto values = throughput_values(r, slices, five_qi);
            if (values.empty() || values[0].second <= 0) {
                continue;
            }
            auto& period = out[static_cast<std::size_t>(cell - cells.begin())][*begin];
            period.end = *end;
            (name == "DRB.UEThpUl" ? period.ul : period.dl) = values[0].second;
        } catch (const json::exception&) {
            continue; // a malformed record is skipped, never thrown into the notifier thread
        }
    }
    return out;
}

// What a phone needed in one granularity period, in the cell in which it was longest.
struct Taken {
    Clock::time_point begin, end;
    json where;
    std::optional<double> ul, dl; // ms
    double worst() const { return std::max(ul.value_or(0), dl.value_or(0)); }
};

void put(sbi_gen::DataVolumeTransferTime& out, const std::vector<double>& ms, bool up) {
    if (ms.empty()) {
        return;
    }
    double sum = 0;
    for (const auto v : ms) {
        sum += v;
    }
    const double mean = sum / static_cast<double>(ms.size());
    (up ? out.avgTransTimeUl : out.avgTransTimeDl) = std::llround(mean);
    if (ms.size() > 1) {
        double squares = 0;
        for (const auto v : ms) {
            squares += (v - mean) * (v - mean);
        }
        (up ? out.varTransTimeUl : out.varTransTimeDl) = squares / static_cast<double>(ms.size());
    }
}

} // namespace

std::vector<sbi_gen::E2eDataVolTransTimeInfo>
transfer_time(const std::vector<json>& locations,
              const std::vector<json>& oam_records,
              const std::vector<OamCell>& cells,
              const json& asked,
              const std::optional<sbi_gen::TargetUeInformation>& target,
              Clock::time_point from,
              Clock::time_point to) {
    const auto stays = nr_location_stays(locations, nullptr);
    const auto periods = periods_of(oam_records, cells, asked, from, to);
    if (stays.empty() || periods.empty()) {
        return {};
    }
    const auto subsets = asked.value("listOfAnaSubsets", std::vector<std::string>{});
    const auto subset = [&](const char* name) {
        return std::ranges::find(subsets, name) != subsets.end();
    };
    std::optional<json> slice;
    for (const char* name : {"snssais", "snssaia"}) {
        if (asked.contains(name)) {
            slice = asked.at(name).at(0);
        }
    }

    std::vector<sbi_gen::E2eDataVolTransTimeInfo> out;
    for (const auto& wish : asked.at("dataVlTrnsTmRqs")) {
        const auto volume = wish.at("dataVolume");
        const auto ms = [&](const char* direction, std::optional<double> kbps) {
            std::optional<double> v;
            if (kbps && volume.contains(direction)) {
                v = volume.at(direction).get<double>() * 8 / *kbps; // bit / (bit/ms)
            }
            return v;
        };
        std::map<std::string, std::vector<Taken>> by_phone;
        for (const auto& [supi, list] : stays) {
            if (named(target) && std::ranges::find(*target->supis, supi) == target->supis->end()) {
                continue;
            }
            std::map<Clock::time_point, std::pair<Clock::duration, Taken>> longest;
            for (std::size_t i = 0; i < list.size(); ++i) {
                const auto cell = std::ranges::find_if(cells, [&](const OamCell& c) {
                    return json(c.ncgi) == list[i].where.at("ncgi");
                });
                const auto known = periods.find(static_cast<std::size_t>(cell - cells.begin()));
                if (cell == cells.end() || known == periods.end()) {
                    continue;
                }
                const auto left = i + 1 < list.size() ? list[i + 1].at : to;
                for (const auto& [begin, period] : known->second) {
                    const auto stayed = std::min(left, period.end) - std::max(list[i].at, begin);
                    Taken taken{begin,
                                period.end,
                                list[i].where,
                                ms("uplinkVolume", period.ul),
                                ms("downlinkVolume", period.dl)};
                    if (stayed <= Clock::duration::zero() || (!taken.ul && !taken.dl)) {
                        continue;
                    }
                    auto& best = longest[begin];
                    if (stayed > best.first) {
                        best = {stayed, std::move(taken)};
                    }
                }
            }
            for (auto& [begin, best] : longest) {
                by_phone[supi].push_back(std::move(best.second));
            }
        }
        if (by_phone.empty()) {
            continue;
        }

        // Repeated transmissions: "an average value of the data volume transfer times within the
        // Analytics target period" (6.18.1), from all that was measured in it. Otherwise one
        // figure for each granularity period.
        const bool repeated =
            wish.contains("repeatDataTrans") || wish.contains("tsIntervalDataTrans");
        struct Row {
            std::string supi;
            const Taken* last;
            double worst;
            sbi_gen::DataVolumeTransferTime time;
        };
        std::map<std::pair<Clock::time_point, Clock::time_point>, std::vector<Row>> slots;
        for (const auto& [supi, takens] : by_phone) {
            const auto add = [&, &phone = supi](auto slot, const std::vector<const Taken*>& parts) {
                std::vector<double> up;
                std::vector<double> down;
                for (const auto* part : parts) {
                    if (part->ul) {
                        up.push_back(*part->ul);
                    }
                    if (part->dl) {
                        down.push_back(*part->dl);
                    }
                }
                Row row{phone, parts.back(), 0, {}};
                put(row.time, up, true);
                put(row.time, down, false);
                row.worst = static_cast<double>(std::max(row.time.avgTransTimeUl.value_or(0),
                                                         row.time.avgTransTimeDl.value_or(0)));
                for (const char* name : {"uplinkVolume", "downlinkVolume"}) {
                    if (volume.contains(name)) {
                        (name[0] == 'u' ? row.time.uplinkVolume : row.time.downlinkVolume) =
                            volume.at(name).get<std::int64_t>();
                    }
                }
                slots[slot].push_back(std::move(row));
            };
            std::vector<const Taken*> all;
            for (const auto& taken : takens) {
                if (repeated) {
                    all.push_back(&taken);
                } else {
                    add(std::pair{taken.begin, taken.end}, {&taken});
                }
            }
            if (repeated) {
                add(std::pair{from, to}, all);
            }
        }
        sbi_gen::E2eDataVolTransTimeInfo info;
        std::map<std::string, double> worst; // of each phone, over all slots
        std::map<std::string, json> last_place;
        const auto most = wish.value("maxNumberUes", std::int64_t{0});
        for (auto& [slot, rows] : slots) {
            if (wish.contains("criterion") || wish.contains("order")) {
                const bool descending = wish.value("order", "") == "DESCENDING";
                std::ranges::stable_sort(rows, [&](const Row& a, const Row& b) {
                    return descending ? a.worst > b.worst : a.worst < b.worst;
                });
            }
            if (most > 0 && static_cast<std::int64_t>(rows.size()) > most) {
                rows.resize(static_cast<std::size_t>(most));
            }
            sbi_gen::E2eDataVolTransTimePerTS per_slot;
            per_slot.tsStart = sbi_core::format_rfc3339(slot.first);
            per_slot.tsDuration =
                std::chrono::duration_cast<std::chrono::seconds>(slot.second - slot.first).count();
            for (const auto& row : rows) {
                sbi_gen::E2eDataVolTransTimePerUe one;
                one.supi = row.supi;
                const json place{{"nrLocation", row.last->where}};
                if (slice) { // the schema has one of the two
                    one.snssai = slice->get<sbi_gen::Snssai>();
                } else {
                    one.ueLoc = place.get<sbi_gen::UserLocation>();
                }
                one.dataVolTransTime = row.time;
                per_slot.e2eDataVolTransTimePerUe.push_back(std::move(one));
                worst[row.supi] = std::max(worst[row.supi], row.worst);
                last_place[row.supi] = place;
            }
            info.e2eDataVolTransTimes.push_back(std::move(per_slot));
        }
        if (subset(kClasses)) {
            const auto high = wish.at("highTransTmThr").get<double>();
            const auto low = wish.at("lowTransTmThr").get<double>();
            std::vector<sbi_gen::Supi> classes[3];
            for (const auto& [supi, time] : worst) {
                classes[time >= high ? 2 : time <= low ? 0 : 1].push_back(supi);
            }
            sbi_gen::E2eDataVolTransTimeUeList list;
            const auto share = [&](const std::vector<sbi_gen::Supi>& of) {
                return std::lround(100.0 * static_cast<double>(of.size()) /
                                   static_cast<double>(worst.size()));
            };
            if (!classes[2].empty()) {
                list.highRatio = share(classes[2]);
                list.highLevel = std::move(classes[2]);
            }
            if (!classes[1].empty()) {
                list.mediumRatio = share(classes[1]);
                list.mediumLevel = std::move(classes[1]);
            }
            if (!classes[0].empty()) {
                list.lowRatio = share(classes[0]);
                list.lowLevel = std::move(classes[0]);
            }
            info.e2eDataVolTransTimeUeLists = {std::move(list)};
        }
        if (subset(kPlaces)) {
            std::map<std::string, sbi_gen::GeoDistributionInfo> places;
            for (const auto& [supi, place] : last_place) {
                const auto& where = place.at("nrLocation").at("ncgi");
                auto& entry = places[where.dump()];
                entry.loc = place.get<sbi_gen::UserLocation>();
                if (!entry.supis) {
                    entry.supis.emplace();
                }
                entry.supis->push_back(supi);
            }
            info.geoDistrInfos.emplace();
            for (auto& [where, entry] : places) {
                info.geoDistrInfos->push_back(std::move(entry));
            }
        }
        out.push_back(std::move(info));
    }
    return out;
}

std::optional<std::pair<std::string, std::string>>
transfer_time_request_error(const json& asked,
                            const std::optional<sbi_gen::TargetUeInformation>& target) {
    using Error = std::pair<std::string, std::string>;
    if (named(target) == (target && target->anyUe.value_or(false))) {
        return Error{"tgtUe", "E2E_DATA_VOL_TRANS_TIME needs either anyUe or supis"};
    }
    const auto asks_more = json(*target);
    for (const auto& [name, value] : asks_more.items()) {
        if (name != "anyUe" && name != "supis") {
            return Error{"tgtUe", "only anyUe and supis are served, not " + name};
        }
    }
    const auto area = asked.value("networkArea", json::object());
    if (area.value("tais", json::array()).empty() && area.value("ncgis", json::array()).empty()) {
        return Error{"networkArea", "E2E_DATA_VOL_TRANS_TIME needs the tais or ncgis of an area"};
    }
    for (const char* name : {"ecgis", "gRanNodeIds"}) {
        if (area.contains(name)) {
            return Error{"networkArea", std::string("an area by ") + name + " is not served"};
        }
    }
    if (!asked.contains("qosRequ")) { // "shall be included", TS 29.520 table 5.1.6.2.3-1
        return Error{"qosRequ", "E2E_DATA_VOL_TRANS_TIME needs the QoS requirements"};
    }
    for (const char* name : {"snssais", "snssaia"}) {
        if (asked.value(name, json::array()).size() > 1) {
            return Error{name, "one slice at a time"};
        }
    }
    for (const char* name : {"appIds", "dnns"}) {
        if (asked.contains(name)) {
            return Error{
                name, "the throughput of a cell is not known for each of the " + std::string(name)};
        }
    }
    const auto subsets = asked.value("listOfAnaSubsets", std::vector<std::string>{});
    for (const auto& subset : subsets) {
        if (subset != kClasses && subset != kPlaces) {
            return Error{"listOfAnaSubsets", subset + " does not belong to this event"};
        }
    }
    const auto wishes = asked.value("dataVlTrnsTmRqs", json::array());
    if (wishes.empty()) {
        return Error{"dataVlTrnsTmRqs", "without a volume there is no time"};
    }
    for (const auto& wish : wishes) {
        const auto volume = wish.value("dataVolume", json::object());
        if (volume.value("uplinkVolume", 0.0) <= 0 && volume.value("downlinkVolume", 0.0) <= 0) {
            return Error{"dataVlTrnsTmRqs", "without a volume there is no time"};
        }
        if (wish.contains("repeatDataTrans") && wish.contains("tsIntervalDataTrans")) {
            return Error{"dataVlTrnsTmRqs",
                         "only one of repeatDataTrans and tsIntervalDataTrans may be present"};
        }
        const auto high = wish.value("highTransTmThr", std::int64_t{-1});
        const auto low = wish.value("lowTransTmThr", std::int64_t{-1});
        if (high >= 0 && low >= 0 && high < low) {
            return Error{"dataVlTrnsTmRqs", "highTransTmThr is less than lowTransTmThr"};
        }
        if (std::ranges::find(subsets, kClasses) != subsets.end() && (high < 0 || low < 0)) {
            return Error{"dataVlTrnsTmRqs",
                         std::string(kClasses) + " needs highTransTmThr and lowTransTmThr"};
        }
    }
    return std::nullopt;
}

} // namespace nwdaf
