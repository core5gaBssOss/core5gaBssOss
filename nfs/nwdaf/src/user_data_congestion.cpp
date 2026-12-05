#include "user_data_congestion.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>

namespace nwdaf {

using nlohmann::json;

tl::expected<std::optional<UserDataCongestionConfig>, std::string>
parse_user_data_congestion_config(const nlohmann::json& config) {
    if (!config.contains("user_data_congestion")) {
        return std::optional<UserDataCongestionConfig>{};
    }
    const auto& c = config.at("user_data_congestion");
    UserDataCongestionConfig out;
    try {
        out.direction = c.value("direction", std::string("DL"));
        if (out.direction != "DL" && out.direction != "UL") {
            return tl::unexpected("user_data_congestion.direction must be DL or UL");
        }
        for (const auto& l : c.at("levels")) {
            CongestionLevelBand band;
            band.level = l.at("level").get<std::int64_t>();
            band.below = l.at("below").get<std::string>();
            const auto kbps = bitrate_kbps(band.below);
            if (!kbps) {
                return tl::unexpected("user_data_congestion.levels: '" + band.below +
                                      "' is not a TS 29.571 BitRate");
            }
            if (band.level <= 0) {
                return tl::unexpected("user_data_congestion.levels: level must be above 0");
            }
            band.below_kbps = *kbps;
            out.levels.push_back(std::move(band));
        }
    } catch (const json::exception& e) {
        return tl::unexpected(std::string("user_data_congestion: ") + e.what());
    }
    if (out.levels.empty()) {
        return tl::unexpected("user_data_congestion.levels is empty");
    }
    return std::optional<UserDataCongestionConfig>(std::move(out));
}

std::int64_t congestion_level(double throughput_kbps, const UserDataCongestionConfig& cfg) {
    std::int64_t level = 0;
    for (const auto& band : cfg.levels) {
        if (throughput_kbps < band.below_kbps) {
            level = std::max(level, band.level);
        }
    }
    return level;
}

std::optional<std::string>
user_data_congestion_request_error(const sbi_gen::EventSubscription_Nnwdaf_EventsSubscription& es) {
    if (es.congThresholds) {
        for (const auto& t : *es.congThresholds) {
            if (!t.congLevel) {
                return std::string("congThresholds: USER_DATA_CONGESTION is reported against "
                                   "congLevel only; a threshold without congLevel cannot be "
                                   "applied by this NWDAF");
            }
        }
    }
    return std::nullopt;
}

std::vector<sbi_gen::UserDataCongestionInfo>
user_data_congestion(const std::vector<nlohmann::json>& oam_records,
                     const std::vector<OamCell>& cells,
                     const UserDataCongestionConfig& cfg,
                     const UserDataCongestionQuery& query) {
    const std::string measurement = cfg.direction == "UL" ? "DRB.UEThpUl" : "DRB.UEThpDl";
    std::vector<sbi_gen::UserDataCongestionInfo> out;
    std::vector<std::chrono::system_clock::time_point> starts; // parallel to out, for ordering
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
            values = throughput_values(r, query.snssais, std::nullopt);
        } catch (const json::exception&) {
            continue; // a malformed record is skipped, never thrown into the notifier thread
        }
        for (const auto& [snssai, value] : values) {
            const auto level = congestion_level(value, cfg);
            // congThresholds: report only where a requested congestion level is reached.
            if (query.thresholds && !query.thresholds->empty() &&
                std::ranges::none_of(*query.thresholds, [&](const sbi_gen::ThresholdLevel& t) {
                    return t.congLevel && level >= *t.congLevel;
                })) {
                continue;
            }
            sbi_gen::UserDataCongestionInfo info;
            info.networkArea.ncgis = std::vector{cell->ncgi};
            info.congestionInfo.congType.value =
                sbi_gen::CongestionType_Nnwdaf_EventsSubscription::USER_PLANE;
            info.congestionInfo.timeIntev.startTime = sbi_core::format_rfc3339(*begin);
            info.congestionInfo.timeIntev.stopTime = sbi_core::format_rfc3339(*end);
            info.congestionInfo.nsi.congLevel = level;
            if (snssai) {
                info.snssai = snssai->get<sbi_gen::Snssai>();
            }
            out.push_back(std::move(info));
            starts.push_back(*begin);
        }
    }
    // Ordering (UserDataCongestReq / userDataConOrderCri): by the time window (the default) or by
    // the congestion level ("network status indication"), ascending unless DESCENDING.
    std::vector<std::size_t> idx(out.size());
    for (std::size_t i = 0; i < idx.size(); ++i) {
        idx[i] = i;
    }
    const bool by_level =
        query.order_criterion &&
        *query.order_criterion == sbi_gen::UserDataConOrderCrit::NETWORK_STATUS_INDICATION;
    const bool descending =
        query.order_direction && *query.order_direction == sbi_gen::MatchingDirection::DESCENDING;
    std::ranges::stable_sort(idx, [&](std::size_t a, std::size_t b) {
        const auto ka = by_level ? std::pair{*out[a].congestionInfo.nsi.congLevel, starts[a]}
                                 : std::pair{std::int64_t{0}, starts[a]};
        const auto kb = by_level ? std::pair{*out[b].congestionInfo.nsi.congLevel, starts[b]}
                                 : std::pair{std::int64_t{0}, starts[b]};
        return descending ? kb < ka : ka < kb;
    });
    std::vector<sbi_gen::UserDataCongestionInfo> sorted;
    for (const auto i : idx) {
        if (query.max_objects && static_cast<std::int64_t>(sorted.size()) >= *query.max_objects) {
            break;
        }
        sorted.push_back(std::move(out[i]));
    }
    return sorted;
}

} // namespace nwdaf
