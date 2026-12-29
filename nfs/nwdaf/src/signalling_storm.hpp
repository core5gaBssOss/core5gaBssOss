#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-0946: SIGNALLING_STORM (TS 23.288 V19.8.0 6.22), which AMF got too many requests from UEs,
// and from which. Statistics only.
//
// Input: the AMF's SIGNALLING_MEASUREMENT_UE_RELATED_REPORT (ADR-0945), once per
// `report_period_seconds`. A storm is what is above a threshold, of the request or else of the
// operator, in any stretch of the threshold's period (TS 29.520 table 5.1.6.2.108-1). Storms that
// NFs cause are not seen: no NF here reports what it gets from others.
namespace nwdaf {

struct SignallingStormConfig {
    std::int64_t report_period_seconds = 60; // 0: nothing is collected or served
    std::int64_t threshold_period_seconds = 60;
    std::int64_t requests = 10000; // of all UEs at one AMF
    std::int64_t ue_requests = 10; // of one UE
    std::int64_t ues = 100;        // that sent more than ue_requests
};
std::optional<SignallingStormConfig> parse_signalling_storm_config(const nlohmann::json& config,
                                                                   std::string& error);

// What is kept of an AmfEventNotification: {"amf","at","ues":{supi: requests}} for each report.
std::vector<nlohmann::json> signalling_counts(const nlohmann::json& notification);

// `counts`: of signalling_counts. `asked`: the JSON of the EventFilter or the EventSubscription.
// One entry per AMF with a storm in the period, about its worst stretch.
std::vector<sbi_gen::SignalStormInfo> signalling_storm(const std::vector<nlohmann::json>& counts,
                                                       const nlohmann::json& asked,
                                                       std::chrono::system_clock::time_point from,
                                                       std::chrono::system_clock::time_point to,
                                                       const SignallingStormConfig& config);

// The attribute that cannot be served, and why. "tgtUe" is the target's.
std::optional<std::pair<std::string, std::string>>
signalling_storm_request_error(const nlohmann::json& asked,
                               const std::optional<sbi_gen::TargetUeInformation>& target,
                               const SignallingStormConfig& config);

} // namespace nwdaf
