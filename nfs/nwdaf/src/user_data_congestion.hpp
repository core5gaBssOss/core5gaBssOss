#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "qos_sustainability.hpp"

// ADR-0743: USER_DATA_CONGESTION (TS 23.288 6.8), statistics, user plane only.
// Input: the collected OAM records (ADR-0741) of TS 28.552 DRB.UEThpDl (5.1.1.3.1) or DRB.UEThpUl
// (5.1.1.3.3) per NRCellDU and granularity period -- today from the SIMULATED OAM source
// (ADR-0740). The congestion level is the operator's configured mapping from that throughput to
// an integer (TS 29.520 ThresholdLevel.congLevel has no defined scale); it is configuration, not
// a 3GPP formula.
// Output: TS 29.520 UserDataCongestionInfo per cell, granularity period (and S-NSSAI).

namespace nwdaf {

struct CongestionLevelBand {
    std::int64_t level = 0;
    std::string below; // TS 29.571 BitRate: throughput below this is at least `level`
    double below_kbps = 0;
};

struct UserDataCongestionConfig {
    std::string direction = "DL";            // DRB.UEThpDl or DRB.UEThpUl
    std::vector<CongestionLevelBand> levels; // any order; the highest matching level wins
};

// config.user_data_congestion {direction, levels[{level, below}]}; absent: nullopt (the analytic
// is not served).
tl::expected<std::optional<UserDataCongestionConfig>, std::string>
parse_user_data_congestion_config(const nlohmann::json& config);

// 0 when no band matches.
std::int64_t congestion_level(double throughput_kbps, const UserDataCongestionConfig& cfg);

struct UserDataCongestionQuery {
    std::optional<std::vector<sbi_gen::Snssai>> snssais;
    std::optional<sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl> area;
    std::optional<std::vector<sbi_gen::ThresholdLevel>> thresholds; // congThresholds (congLevel)
    std::optional<std::string> order_criterion;                     // UserDataConOrderCrit
    std::optional<std::string> order_direction; // MatchingDirection (ASCENDING default)
    std::chrono::system_clock::time_point from;
    std::chrono::system_clock::time_point to;
    std::optional<std::int64_t> max_objects;
};

// Why this subscription's congThresholds cannot be served (a threshold without congLevel), or
// nullopt.
std::optional<std::string>
user_data_congestion_request_error(const sbi_gen::EventSubscription_Nnwdaf_EventsSubscription& es);

std::vector<sbi_gen::UserDataCongestionInfo>
user_data_congestion(const std::vector<nlohmann::json>& oam_records,
                     const std::vector<OamCell>& cells,
                     const UserDataCongestionConfig& cfg,
                     const UserDataCongestionQuery& query);

} // namespace nwdaf
