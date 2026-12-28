#pragma once

// From charging records to the ABNORMAL_BEHAVIOUR analytics (TS 23.288 6.7.5, ADR-0885):
//
//   CHF records in Doris -> subscriber_usage and subscriber_features (refresh, one replica at a
//   time) -> training data for the MTLF (training_data) -> the model it provisions -> what is
//   abnormal now (abnormal) and how good the model really is (monitor).
//
// Without a usable model -- none trained yet, or its accuracy below the threshold in training or in
// use -- abnormal() has no answer and the caller uses the statistics of analytics.hpp.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <vector>

#include "accuracy_monitor.hpp"
#include "feature_store.hpp"
#include "ml_consumer.hpp"
#include "usage_model.hpp"

namespace nwdaf {

struct UsageOptions {
    bool enabled = false;
    std::int64_t window_seconds = 0;
    std::int64_t refresh_seconds = 0;  // between two refreshes of the features
    std::int64_t lookback_seconds = 0; // computed again each time: records that came late
    std::int64_t history_seconds = 0;
    bool cumulative = true; // the SMF's usage_reporting_mode
    std::int64_t min_samples = 0;
    std::int64_t retrain_seconds = 0; // whatever the reason, not sooner after the last time
    std::int64_t training_max_rows = 0;
    double accuracy_tolerance = 0;       // levels, usage_model.hpp
    std::int64_t accuracy_threshold = 0; // percent; below it the model is not used
    std::int64_t min_inferences = 0;     // before the measured accuracy counts
    std::int64_t monitored_series = 0;
    UsageRule rule;
};
// Throws std::runtime_error on values that cannot work.
UsageOptions parse_usage_options(const nlohmann::json& config);

class UsagePipeline {
public:
    UsagePipeline(UsageOptions options,
                  const FeatureStoreOptions& store,
                  std::shared_ptr<sw::redis::Redis> redis,
                  AccuracyMonitor& accuracy);

    const UsageOptions& options() const { return options_; }

    // Keeps the features current until `running` clears.
    void run(std::atomic<bool>& running, const std::function<bool(std::int64_t)>& pause);

    // The process stops: ends the queries under way (ADR-0948). Thread-safe.
    void interrupt();

    // The windows of use there are to train on.
    std::int64_t training_size();
    // The sidecar's `series`; the newest fifth is for judging the model.
    nlohmann::json training_data();

    // nullopt: no usable model, or no data. `dnns` empty: all.
    std::optional<std::vector<sbi_gen::AbnormalBehaviour>>
    abnormal(MlConsumer& ml, const std::vector<std::string>& dnns);

    // Once per window: a prediction for some of the series that were active, and what the ones of
    // before came to.
    void monitor(MlConsumer& ml);

private:
    void refresh(const std::atomic<bool>& running);
    std::string refreshed_key() const;

    const UsageOptions options_;
    std::shared_ptr<sw::redis::Redis> redis_;
    AccuracyMonitor& accuracy_;
    std::mutex read_mutex_;
    FeatureStore reader_;    // under read_mutex_
    FeatureStore refresher_; // only run()
    int parts_ = 1;          // of the subscribers, one after another
};

} // namespace nwdaf
