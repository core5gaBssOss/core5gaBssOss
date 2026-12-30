#include "usage_pipeline.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>

#include "TS26510_CommonData_grp.hpp"

namespace nwdaf {

namespace {
const std::string kEvent = sbi_gen::NwdafEvent::ABNORMAL_BEHAVIOUR;
constexpr const char* kRefreshLease = "nwdaf:usage:refresh";
constexpr std::chrono::minutes kRefreshTime{5}; // for one part
constexpr int kMostParts = 256;
constexpr const char* kMonitored = "nwdaf:usage:monitored:";

std::int64_t window_of(std::int64_t at, std::int64_t window_seconds) {
    return at - at % window_seconds;
}

std::chrono::system_clock::time_point time_point(std::int64_t epoch) {
    return std::chrono::system_clock::time_point(std::chrono::seconds(epoch));
}
} // namespace

UsageOptions parse_usage_options(const nlohmann::json& config) {
    UsageOptions o;
    const auto it = config.find("usage_model");
    if (it == config.end()) {
        return o;
    }
    const auto positive = [&it](const char* key) {
        const auto value = it->at(key).get<std::int64_t>();
        if (value < 1) {
            throw std::runtime_error(std::string("usage_model.") + key + " must be at least 1");
        }
        return value;
    };
    const auto percent = [&positive](const char* key) {
        const auto value = positive(key);
        if (value > 100) {
            throw std::runtime_error(std::string("usage_model.") + key + " is a percentage");
        }
        return value;
    };
    o.enabled = it->at("enabled").get<bool>();
    o.window_seconds = positive("window_seconds");
    o.refresh_seconds = positive("refresh_seconds");
    o.lookback_seconds = positive("lookback_seconds");
    o.history_seconds = positive("history_days") * 86400;
    const auto mode = it->at("usage_reporting_mode").get<std::string>();
    if (mode != "cumulative" && mode != "since_last_report") {
        throw std::runtime_error("usage_model.usage_reporting_mode must be \"cumulative\" or "
                                 "\"since_last_report\", as in the SMF");
    }
    o.cumulative = mode == "cumulative";
    o.min_samples = positive("min_samples");
    o.retrain_seconds = positive("retrain_seconds");
    o.training_max_rows = positive("training_max_rows");
    o.accuracy_tolerance = it->at("accuracy_tolerance").get<double>();
    o.accuracy_threshold = percent("accuracy_threshold");
    o.min_inferences = positive("min_inferences");
    o.monitored_series = positive("monitored_series");
    o.rule.ratio = it->at("abnormal_ratio").get<double>();
    o.rule.floor_octets = it->at("floor_octets").get<double>();
    o.rule.max_reported = static_cast<std::size_t>(positive("max_reported"));
    if (o.rule.ratio <= 1 || o.rule.floor_octets < 0 || o.accuracy_tolerance <= 0) {
        throw std::runtime_error("usage_model: abnormal_ratio must be above 1, floor_octets not "
                                 "negative and accuracy_tolerance above 0");
    }
    o.rule.max_level = config.at("abnormal_max_exception_level").get<std::int64_t>();
    return o;
}

UsagePipeline::UsagePipeline(UsageOptions options,
                             const FeatureStoreOptions& store,
                             std::shared_ptr<sw::redis::Redis> redis,
                             AccuracyMonitor& accuracy)
    : options_(std::move(options)), redis_(std::move(redis)), accuracy_(accuracy), reader_(store),
      refresher_(store) {}

void UsagePipeline::run(std::atomic<bool>& running,
                        const std::function<bool(std::int64_t)>& pause) {
    while (options_.enabled && running) {
        try {
            // One replica at a time.
            if (redis_->set(kRefreshLease, "1", kRefreshTime, sw::redis::UpdateType::NOT_EXIST)) {
                refresh(running);
                redis_->pexpire(kRefreshLease,
                                std::chrono::milliseconds(options_.refresh_seconds * 900));
            }
        } catch (const std::exception& e) {
            spdlog::warn("nwdaf: usage features not refreshed: {}", e.what());
        }
        if (!pause(options_.refresh_seconds)) {
            break;
        }
    }
}

void UsagePipeline::interrupt() {
    reader_.interrupt();
    refresher_.interrupt();
}

std::string UsagePipeline::refreshed_key() const {
    return "nwdaf:usage:refreshed:" + std::to_string(options_.window_seconds);
}

void UsagePipeline::refresh(const std::atomic<bool>& running) {
    const auto now = refresher_.now();
    const auto last = now ? refresher_.last_usage_window(options_.window_seconds) : now;
    if (!last) {
        spdlog::warn("nwdaf: usage features not refreshed: {}", last.error());
        return;
    }
    // From where the last complete refresh ended, else (or with an empty table) the whole history.
    const auto done_to = redis_->get(refreshed_key());
    const auto done = done_to && *last > 0 ? std::stoll(*done_to) : 0;
    const auto from =
        window_of(std::max(std::min<std::int64_t>(done, *now) - options_.lookback_seconds,
                           *now - options_.history_seconds),
                  options_.window_seconds);
    const auto started = std::chrono::steady_clock::now();
    for (int number = 0; number < parts_;) {
        const FeatureStore::Part part{number, parts_};
        auto ok =
            refresher_.refresh_usage(from, options_.window_seconds, options_.cumulative, part);
        if (ok) {
            ok = refresher_.refresh_days(from, options_.cumulative, part, running);
        }
        if (!running) {
            return; // the next start begins where the last complete refresh ended
        }
        redis_->expire(kRefreshLease, kRefreshTime);
        if (ok) {
            ++number;
        } else if (parts_ < kMostParts && refresher_.short_of_memory()) {
            parts_ *= 2;
            number = 0; // divided another way
            spdlog::info("nwdaf: the charging records are read in {} parts from now on", parts_);
        } else {
            spdlog::warn("nwdaf: {}", ok.error());
            return;
        }
    }
    redis_->set(refreshed_key(), std::to_string(*now));
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    spdlog::log(
        took > std::chrono::seconds(options_.refresh_seconds) ? spdlog::level::warn
                                                              : spdlog::level::debug,
        "nwdaf: usage features computed from the charging records of the last {} s, in {} ms",
        *now - from,
        took.count());
}

std::int64_t UsagePipeline::training_size() {
    const std::lock_guard lock(read_mutex_);
    const auto now = reader_.now();
    const auto count = now ? reader_.count_usage(*now - options_.history_seconds,
                                                 options_.window_seconds,
                                                 trainable_span(options_.window_seconds))
                           : now;
    if (!count) {
        spdlog::warn("nwdaf: training data for {}: {}", kEvent, count.error());
    }
    return count.value_or(0);
}

nlohmann::json UsagePipeline::training_data() {
    const std::lock_guard lock(read_mutex_);
    const auto now = reader_.now();
    if (!now) {
        return nlohmann::json::object();
    }
    const auto end = window_of(*now, options_.window_seconds);
    const auto from = end - options_.history_seconds;
    // As many series as fit when each had a record in every window.
    const auto limit = std::max<std::int64_t>(
        1, options_.training_max_rows * options_.window_seconds / options_.history_seconds);
    const auto usage = reader_.read_usage({.window_seconds = options_.window_seconds,
                                           .history_from = from,
                                           .from = from,
                                           .active_from = from,
                                           .min_octets = 1,
                                           .limit = limit,
                                           .min_span = trainable_span(options_.window_seconds)});
    if (!usage) {
        spdlog::warn("nwdaf: training data for {}: {}", kEvent, usage.error());
        return nlohmann::json::object();
    }
    return usage_training_series(*usage, options_.window_seconds, newest_part(*usage, 5), end);
}

std::optional<std::vector<sbi_gen::AbnormalBehaviour>>
UsagePipeline::abnormal(MlConsumer& ml, const std::vector<std::string>& dnns) {
    if (!options_.enabled) {
        return std::nullopt;
    }
    const auto model = ml.active_model(kEvent);
    if (!model) {
        return std::nullopt;
    }
    auto rule = options_.rule;
    rule.confidence = model->value("accuracyPct", std::int64_t(0));
    const auto measured = accuracy_.summary(kEvent, model->value("modelUniqueId", std::int64_t(0)));
    if (measured.inferences >= options_.min_inferences) {
        rule.confidence = std::min(rule.confidence, measured.accuracy_pct());
    }
    if (rule.confidence < options_.accuracy_threshold) {
        return std::nullopt;
    }
    std::vector<UsageSeries> usage;
    std::int64_t current = 0;
    {
        const std::lock_guard lock(read_mutex_);
        const auto now = reader_.now();
        if (!now) {
            return std::nullopt;
        }
        current = window_of(*now, options_.window_seconds);
        const auto before = current - options_.window_seconds;
        auto read = reader_.read_usage(
            {.window_seconds = options_.window_seconds,
             .history_from = *now - options_.history_seconds,
             .from = before - static_cast<std::int64_t>(kNfLoadLags) * options_.window_seconds,
             .active_from = before,
             .min_octets = rule.ratio * rule.floor_octets,
             .limit = options_.training_max_rows});
        if (!read) {
            return std::nullopt;
        }
        usage = std::move(*read);
    }
    if (!dnns.empty()) {
        std::erase_if(usage, [&dnns](const UsageSeries& s) {
            return std::ranges::find(dnns, s.dnn) == dnns.end();
        });
    }
    bool failed = false;
    auto found = judge_usage(
        usage,
        current,
        options_.window_seconds,
        [&](const NfLoadFeatures& f) {
            const auto level = ml.infer(kEvent, f);
            failed = failed || !level;
            return level;
        },
        rule);
    if (failed) {
        return std::nullopt; // the model cannot be had or does not run
    }
    return found;
}

void UsagePipeline::monitor(MlConsumer& ml) {
    const auto model = options_.enabled ? ml.active_model(kEvent) : std::nullopt;
    if (!model) {
        return;
    }
    std::vector<UsageSeries> usage;
    std::int64_t now = 0;
    // A few windows back: those that late records can still change are not judged yet.
    const auto window = options_.window_seconds;
    const auto settle = 2 * options_.refresh_seconds;
    {
        const std::lock_guard lock(read_mutex_);
        const auto db_now = reader_.now();
        if (!db_now) {
            return;
        }
        now = *db_now;
        const auto span = 2 * settle + (static_cast<std::int64_t>(kNfLoadLags) + 4) * window;
        auto read = reader_.read_usage({.window_seconds = window,
                                        .history_from = now - options_.history_seconds,
                                        .from = window_of(now - span, window),
                                        .active_from = window_of(now - span, window),
                                        .min_octets = 1,
                                        .limit = options_.monitored_series});
        if (!read) {
            return;
        }
        usage = std::move(*read);
    }
    // The last window that is complete, records on their way included.
    const auto judged = window_of(now - settle, window) - window;
    if (!redis_->set(kMonitored + std::to_string(judged),
                     "1",
                     std::chrono::seconds(10 * window + 10 * settle),
                     sw::redis::UpdateType::NOT_EXIST)) {
        return;
    }
    std::vector<LoadObservation> truth;
    for (const auto& series : usage) {
        const auto history = usage_history(series, judged, window);
        const bool any = std::ranges::any_of(history, [](const auto& s) { return s.registered; });
        const auto features = nf_load_features(history);
        const auto level = any && features ? ml.infer(kEvent, *features) : std::nullopt;
        if (!level) {
            continue;
        }
        const auto key = series.subscriber + "|" + series.dnn;
        const auto it = series.octets.find(judged);
        accuracy_.record_prediction(kEvent,
                                    key,
                                    model->value("modelUniqueId", std::int64_t(0)),
                                    *level,
                                    time_point(judged));
        truth.push_back({key,
                         time_point(judged + window),
                         usage_level(it == series.octets.end() ? 0 : it->second)});
    }
    accuracy_.evaluate(kEvent, truth, options_.accuracy_tolerance);
}

} // namespace nwdaf
