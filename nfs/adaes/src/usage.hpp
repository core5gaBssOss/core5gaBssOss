#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "reporting.hpp"

// What is counted for three kinds of analytics, each a statistic of what the core network or the
// CAPIF core function tells (ADR-1079):
//  - how a slice is used over the day, TS 23.436 V19.5.0 8.7, SS_ADAE_SliceUsagePatternAnalytics;
//  - the data rates of an application, 8.2, SS_ADAE_VALPerformanceAnalytics;
//  - the use of a service API, 8.6, SS_ADAE_ServiceApiAnalytics;
// TS 29.549 V19.9.0 7.10. What an "output" text holds is not in the standard: here it is JSON.
namespace adaes {

// ---- Slices ------------------------------------------------------------------------------------

// The load of a slice, in percent of its quotas, by the hours since 1970 (UTC).
struct HourOfLoad {
    std::int64_t samples = 0;
    double sum = 0;
    std::int64_t highest = 0;
};
using SliceHistory = std::map<std::int64_t, HourOfLoad>;
nlohmann::json to_json(const SliceHistory& history);
SliceHistory slice_history_of(const nlohmann::json& stored);
// Adds a sample and removes the hours before `kept`.
void note_load(SliceHistory& history,
               std::int64_t load,
               Clock::time_point now,
               std::chrono::hours kept);

std::string slice_key(const nlohmann::json& snssai); // "1" or "1-00000a"
std::optional<std::string> slice_error(const nlohmann::json& subscription);
std::optional<nlohmann::json> slice_usage(const nlohmann::json& subscription,
                                          const SliceHistory& history);

// ---- Applications ------------------------------------------------------------------------------

// A VAL service of the operator: its traffic is that of a data network, on a slice if one is given.
struct Service {
    std::string id;
    std::string server_id;
    std::string dnn;
    nlohmann::json snssai; // null: any slice
};
tl::expected<std::vector<Service>, std::string> parse_services(const nlohmann::json& setting);

struct Rates { // bit/s
    std::int64_t average = 0;
    std::int64_t highest = 0;
};
// Of the AnalyticsEventNotification of a NEF with DN_PERFORMANCE; nothing: it has no rates.
std::optional<Rates> rates_of(const nlohmann::json& notification);

// The phones of a subscription, as GPSIs.
std::vector<std::string> phones_of(const nlohmann::json& subscription);
std::optional<std::string> performance_error(const nlohmann::json& subscription,
                                             const std::vector<Service>& services);
// The AnalyticsOutput: the mean of the phones' average rates and the highest of any. Nothing: no
// phone has rates.
std::optional<nlohmann::json> performance(const nlohmann::json& subscription,
                                          const std::map<std::string, Rates>& by_phone);
// The AppPerfNotif. As of edge loads, one with an analyticsId gets "analyticsOutput", else a text.
nlohmann::json performance_notification(const nlohmann::json& subscription,
                                        const std::vector<Service>& services,
                                        const nlohmann::json& output);

// ---- Service APIs ------------------------------------------------------------------------------

std::optional<std::string> api_error(const nlohmann::json& subscription);
// Of the "multipleInvocationLogs" of a CAPIF core function. Who called is not told.
nlohmann::json
api_usage(const nlohmann::json& invocation_logs, Clock::time_point from, Clock::time_point to);
// What a subscription's eventCriteria asks for.
nlohmann::json api_analytics(const nlohmann::json& subscription, const nlohmann::json& usage);

// Any of the three without its period.
nlohmann::json without_period(nlohmann::json output);

} // namespace adaes
