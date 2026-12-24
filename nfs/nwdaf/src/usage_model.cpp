#include "usage_model.hpp"

#include <algorithm>
#include <cmath>

namespace nwdaf {

namespace {
constexpr double kLevelsPerDecade = 8;

double octets_at(const UsageSeries& series, std::int64_t start) {
    const auto it = series.octets.find(start);
    return it == series.octets.end() ? 0 : it->second;
}

nlohmann::json observation(double octets, bool test) {
    nlohmann::json o{{"load", usage_level(octets)},
                     {"status", octets > 0 ? "REGISTERED" : "DEREGISTERED"}};
    if (test) {
        o["test"] = true;
    }
    return o;
}
} // namespace

std::int64_t usage_level(double octets) {
    return std::clamp<std::int64_t>(
        std::llround(kLevelsPerDecade * std::log10(1 + std::max(octets, 0.0))), 0, 100);
}

double usage_octets(double level) {
    return std::pow(10, level / kLevelsPerDecade) - 1;
}

std::vector<LoadSample>
usage_history(const UsageSeries& series, std::int64_t start, std::int64_t window_seconds) {
    const auto lags = static_cast<std::int64_t>(kNfLoadLags);
    if (start - lags * window_seconds < series.first_start) {
        return {};
    }
    std::vector<LoadSample> history;
    for (std::int64_t i = lags; i > 0; --i) {
        const double octets = octets_at(series, start - i * window_seconds);
        history.push_back({usage_level(octets), octets > 0});
    }
    return history;
}

nlohmann::json usage_training_series(const std::vector<UsageSeries>& usage,
                                     std::int64_t window_seconds,
                                     std::int64_t test_from,
                                     std::int64_t end) {
    const auto lags = static_cast<std::int64_t>(kNfLoadLags);
    auto series = nlohmann::json::object();
    const auto keep = [&series](nlohmann::json& run) {
        if (run.size() > kNfLoadLags) {
            series["s" + std::to_string(series.size())] = std::move(run);
        }
        run = nlohmann::json::array();
    };
    for (const auto& one : usage) {
        auto run = nlohmann::json::array();
        std::int64_t next = -1;
        const auto idle = [&](std::int64_t count) {
            for (; count > 0 && next < end; --count, next += window_seconds) {
                run.push_back(observation(0, next >= test_from));
            }
        };
        for (const auto& [start, octets] : one.octets) {
            if (start >= end) {
                break;
            }
            if (next < 0) {
                next = start;
            }
            const auto gap = (start - next) / window_seconds;
            if (gap > lags) {
                idle(1);
                keep(run);
                next = start - lags * window_seconds;
                idle(lags);
            } else {
                idle(gap);
            }
            run.push_back(observation(octets, start >= test_from));
            next = start + window_seconds;
        }
        idle(1);
        keep(run);
    }
    return series;
}

std::int64_t newest_part(const std::vector<UsageSeries>& usage, std::size_t share) {
    std::vector<std::int64_t> starts;
    for (const auto& series : usage) {
        for (const auto& window : series.octets) {
            starts.push_back(window.first);
        }
    }
    if (starts.empty()) {
        return 0;
    }
    const auto at =
        starts.begin() + static_cast<std::ptrdiff_t>(starts.size() - 1 - starts.size() / share);
    std::ranges::nth_element(starts, at);
    return *at + 1;
}

std::vector<sbi_gen::AbnormalBehaviour> judge_usage(const std::vector<UsageSeries>& usage,
                                                    std::int64_t current,
                                                    std::int64_t window_seconds,
                                                    const PredictUsage& predict,
                                                    const UsageRule& rule) {
    std::vector<std::pair<double, const UsageSeries*>> found;
    for (const auto& series : usage) {
        double worst = 0;
        for (const auto start : {current - window_seconds, current}) {
            const double observed = octets_at(series, start);
            if (observed < rule.ratio * rule.floor_octets) {
                continue;
            }
            const auto features = nf_load_features(usage_history(series, start, window_seconds));
            const auto expected = features ? predict(*features) : std::nullopt;
            if (expected) {
                worst = std::max(
                    worst, observed / std::max({usage_octets(*expected), rule.floor_octets, 1.0}));
            }
        }
        if (worst >= rule.ratio) {
            found.emplace_back(worst, &series);
        }
    }
    std::ranges::sort(found, std::ranges::greater{}, [](const auto& f) { return f.first; });
    if (found.size() > rule.max_reported) {
        found.resize(rule.max_reported);
    }
    std::vector<sbi_gen::AbnormalBehaviour> out;
    for (const auto& [ratio, series] : found) {
        sbi_gen::AbnormalBehaviour one;
        one.excep.excepId.value = sbi_gen::ExceptionId::UNEXPECTED_LARGE_RATE_FLOW;
        one.excep.excepLevel = static_cast<std::int64_t>(
            std::min(std::floor(ratio), static_cast<double>(rule.max_level)));
        one.supis = std::vector<sbi_gen::Supi>{series->subscriber};
        if (!series->dnn.empty()) {
            one.dnn = series->dnn;
        }
        one.confidence = rule.confidence;
        out.push_back(std::move(one));
    }
    return out;
}

} // namespace nwdaf
