#include "qos_sustainability.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <map>
#include <regex>
#include <tuple>

namespace nwdaf {

namespace {

using nlohmann::json;

bool cell_in_area(const OamCell& cell,
                  const std::optional<sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl>& area) {
    if (!area) {
        return true;
    }
    if (area->ncgis) {
        for (const auto& n : *area->ncgis) {
            if (json(n) == json(cell.ncgi)) {
                return true;
            }
        }
    }
    if (area->tais && cell.tai) {
        for (const auto& t : *area->tais) {
            if (json(t) == json(*cell.tai)) {
                return true;
            }
        }
    }
    return false;
}

// The (S-NSSAI, value) pairs of one throughput record the query asks about: the S-NSSAI
// subcounters (.SNSSAI) when slices are requested, else the 5QI subcounter (.QOS) when a 5QI is,
// else the cell total.
std::vector<std::pair<std::optional<json>, double>> values_of(const json& record,
                                                              const QosSustainabilityQuery& q) {
    std::vector<std::pair<std::optional<json>, double>> out;
    if (q.snssais && !q.snssais->empty()) {
        for (const auto& s : record.value("perSnssai", json::array())) {
            for (const auto& want : *q.snssais) {
                if (s.at("snssai") == json(want)) {
                    out.emplace_back(s.at("snssai"), s.at("value").get<double>());
                }
            }
        }
        return out;
    }
    if (q.five_qi) {
        for (const auto& f : record.value("perFiveQi", json::array())) {
            if (f.at("fiveQi").get<std::int64_t>() == *q.five_qi) {
                out.emplace_back(std::nullopt, f.at("value").get<double>());
            }
        }
        return out;
    }
    if (record.contains("value")) {
        out.emplace_back(std::nullopt, record.at("value").get<double>());
    }
    return out;
}

} // namespace

std::optional<double> bitrate_kbps(const std::string& bitrate) {
    static const std::regex kBitRate(R"(^(\d+(\.\d+)?) (bps|Kbps|Mbps|Gbps|Tbps)$)");
    std::smatch m;
    if (!std::regex_match(bitrate, m, kBitRate)) {
        return std::nullopt;
    }
    const double v = std::stod(m[1].str());
    const auto unit = m[3].str();
    if (unit == "bps") {
        return v / 1e3;
    }
    if (unit == "Kbps") {
        return v;
    }
    if (unit == "Mbps") {
        return v * 1e3;
    }
    if (unit == "Gbps") {
        return v * 1e6;
    }
    return v * 1e9; // Tbps
}

std::optional<std::string>
qos_sustainability_request_error(const sbi_gen::EventSubscription_Nnwdaf_EventsSubscription& es) {
    if (!es.ranUeThrouThds || es.ranUeThrouThds->empty()) {
        return std::string(
            "QOS_SUSTAINABILITY is computed for ranUeThrouThds only (TS 28.552 RAN UE "
            "throughput); qosFlowRetThds and e2eDelayThds are not computed by this "
            "NWDAF");
    }
    for (const auto& t : *es.ranUeThrouThds) {
        if (!bitrate_kbps(t)) {
            return "ranUeThrouThds: '" + t + "' is not a TS 29.571 BitRate";
        }
    }
    return std::nullopt;
}

std::vector<sbi_gen::QosSustainabilityInfo>
qos_sustainability(const std::vector<nlohmann::json>& oam_records,
                   const std::vector<OamCell>& cells,
                   const QosSustainabilityQuery& query) {
    const std::string measurement = query.direction == "UL" ? "DRB.UEThpUl" : "DRB.UEThpDl";
    // (startTs, endTs, threshold index, S-NSSAI) -> the cells below that threshold in that period.
    using Key = std::tuple<std::string, std::string, std::size_t, std::string>;
    std::map<Key, std::vector<sbi_gen::Ncgi>> crossed;
    std::map<Key, std::optional<json>> key_snssai;
    for (const auto& r : oam_records) {
        if (r.value("name", "") != measurement) {
            continue;
        }
        const auto cell = std::ranges::find(cells, r.value("measObjDn", ""), &OamCell::dn);
        if (cell == cells.end() || !cell_in_area(*cell, query.area)) {
            continue;
        }
        const auto begin = sbi_core::parse_rfc3339(r.value("beginTime", ""));
        const auto end = sbi_core::parse_rfc3339(r.value("endTime", ""));
        if (!begin || !end || *begin < query.from || *end > query.to) {
            continue;
        }
        std::vector<std::pair<std::optional<json>, double>> values;
        try {
            values = values_of(r, query);
        } catch (const json::exception&) {
            continue; // a malformed record is skipped, never thrown into the notifier thread
        }
        for (const auto& [snssai, value] : values) {
            for (std::size_t t = 0; t < query.thresholds.size(); ++t) {
                const auto threshold = bitrate_kbps(query.thresholds[t]);
                if (!threshold || value >= *threshold) {
                    continue;
                }
                const Key key{sbi_core::format_rfc3339(*begin),
                              sbi_core::format_rfc3339(*end),
                              t,
                              snssai ? snssai->dump() : ""};
                auto& list = crossed[key];
                if (std::ranges::none_of(list, [&](const sbi_gen::Ncgi& n) {
                        return json(n) == json(cell->ncgi);
                    })) {
                    list.push_back(cell->ncgi);
                }
                key_snssai[key] = snssai;
            }
        }
    }
    std::vector<sbi_gen::QosSustainabilityInfo> out;
    for (const auto& [key, ncgis] : crossed) {
        if (query.max_objects && static_cast<std::int64_t>(out.size()) >= *query.max_objects) {
            break;
        }
        sbi_gen::QosSustainabilityInfo info;
        info.areaInfo = sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl{};
        info.areaInfo->ncgis = ncgis;
        info.startTs = std::get<0>(key);
        info.endTs = std::get<1>(key);
        info.ranUeThrouThd = query.thresholds[std::get<2>(key)];
        if (const auto& s = key_snssai[key]) {
            info.snssai = s->get<sbi_gen::Snssai>();
        }
        out.push_back(std::move(info));
    }
    return out;
}

std::vector<OamCell> parse_oam_cells(const nlohmann::json& config) {
    std::vector<OamCell> out;
    for (const auto& c : config.value("oam_cells", json::array())) {
        OamCell cell;
        cell.dn = c.at("dn").get<std::string>();
        cell.ncgi = c.at("ncgi").get<sbi_gen::Ncgi>();
        if (c.contains("tai")) {
            cell.tai = c.at("tai").get<sbi_gen::Tai_CommonData>();
        }
        out.push_back(std::move(cell));
    }
    return out;
}

} // namespace nwdaf
