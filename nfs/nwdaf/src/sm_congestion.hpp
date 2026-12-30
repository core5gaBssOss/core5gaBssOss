#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-0940: SM_CONGESTION (TS 23.288 V19.8.0 6.12), how much the congestion control of the SMFs has
// kept each named UE waiting, per DNN and S-NSSAI. Statistics only. Input: the SMF's SMCC_EXP
// events (ADR-0939), one for each request for a PDU session.
//
// A UE's experience is the sum of the back-off times it was given in the target period. "The
// high/medium/low-experience thresholds values are operator defined" (table 6.12.3-1, NOTE 1):
// config/nwdaf.json `sm_congestion`. A UE that asked and was never told to wait is low.
namespace nwdaf {

struct SmCongestionConfig {
    std::int64_t medium_seconds = 60; // back-off in the period from which a UE is medium
    std::int64_t high_seconds = 600;
};
std::optional<SmCongestionConfig> parse_sm_congestion_config(const nlohmann::json& config,
                                                             std::string& error);

// The SMCC_EXP EventNotifications with a SUPI in one NsmfEventExposureNotification, verbatim.
std::vector<nlohmann::json> smcc_events(const nlohmann::json& notification);

// `asked`: the JSON of the EventFilter or the EventSubscription, which name the filters alike.
std::vector<sbi_gen::SmcceInfo> sm_congestion(const std::vector<nlohmann::json>& events,
                                              const nlohmann::json& asked,
                                              const std::vector<std::string>& supis,
                                              std::chrono::system_clock::time_point from,
                                              std::chrono::system_clock::time_point to,
                                              const SmCongestionConfig& config);

// The attribute that cannot be served, and why. "tgtUe" is the target's.
std::optional<std::pair<std::string, std::string>>
sm_congestion_request_error(const nlohmann::json& asked,
                            const std::optional<sbi_gen::TargetUeInformation>& target);

// "the predictions are not applicable": a target period that ends in the future.
bool wants_prediction(const std::optional<sbi_gen::EventReportingRequirement>& requirement,
                      std::chrono::system_clock::time_point now);

} // namespace nwdaf
