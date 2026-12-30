#pragma once

// ABNORMAL_BEHAVIOUR judged with a model of each subscriber's own usage -- TS 23.288 6.7.5,
// ADR-0885. Pure functions; the data comes from chf_features.subscriber_usage (feature_store.hpp),
// the prediction from the model the MTLF provisioned (ml_consumer.hpp).
//
// Usage is handled as a level from 0 to 100, on a logarithmic scale: 8 per factor 10, so twice as
// much is 2.4 more and 100 is 3 TB. It has the range and the one-step forecast of an NF's load, so
// the model, its runtime and its accuracy monitoring are those of NF_LOAD (ADR-0369, ADR-0370).

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "model_runtime.hpp"

namespace nwdaf {

// What one subscriber used on one DNN, by the start of the window (seconds since the epoch).
struct UsageSeries {
    std::string subscriber;
    std::string dnn;
    std::int64_t first_start = 0; // the first window ever seen: nothing is known before it
    std::map<std::int64_t, double> octets;
};

std::int64_t usage_level(double octets);
double usage_octets(double level);

// The windows before `start`, oldest first, idle ones included. Empty when the series is younger.
std::vector<LoadSample>
usage_history(const UsageSeries& series, std::int64_t start, std::int64_t window_seconds);

// The sidecar's `series`: runs of windows without long idle times, which would only teach (and
// score) that nothing follows nothing. Without subscriber identities. Observations from `test_from`
// on are marked: the model is judged on them and not trained on them.
nlohmann::json usage_training_series(const std::vector<UsageSeries>& usage,
                                     std::int64_t window_seconds,
                                     std::int64_t test_from,
                                     std::int64_t end);

// How far the first and the last window of a series must be apart, in seconds, for
// usage_training_series to get anything out of it.
constexpr std::int64_t trainable_span(std::int64_t window_seconds) {
    return (static_cast<std::int64_t>(kNfLoadLags) - 1) * window_seconds;
}

// Where the newest `share`th of the windows of use starts.
std::int64_t newest_part(const std::vector<UsageSeries>& usage, std::size_t share);

struct UsageRule {
    double ratio = 5;        // abnormal: this many times the expected usage
    double floor_octets = 0; // expected usage below this counts as this
    std::int64_t max_level = 10;
    std::int64_t confidence = 0; // the model's accuracy in percent
    std::size_t max_reported = 1000;
};
using PredictUsage = std::function<std::optional<double>(const NfLoadFeatures&)>;

// UNEXPECTED_LARGE_RATE_FLOW for every series whose last complete window or whose window that is
// still running (starting at `current`) has `ratio` times the expected usage; one entry each, the
// Exception Level is the ratio. The largest first, at most `max_reported`.
std::vector<sbi_gen::AbnormalBehaviour> judge_usage(const std::vector<UsageSeries>& usage,
                                                    std::int64_t current,
                                                    std::int64_t window_seconds,
                                                    const PredictUsage& predict,
                                                    const UsageRule& rule);

} // namespace nwdaf
