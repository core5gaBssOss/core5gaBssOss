#include "policy_counter.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace chf {

namespace {
constexpr double kMicro = 1e6;
} // namespace

std::int64_t to_micro(double amount) {
    return static_cast<std::int64_t>(std::llround(amount * kMicro));
}

const std::string& PolicyCounter::status_at(std::int64_t spent_micro) const {
    const std::string* status = &base_status;
    for (const auto& limit : limits) {
        if (spent_micro < limit.spend_micro) {
            break;
        }
        status = &limit.status;
    }
    return *status;
}

std::string counter_period(const PolicyCounter& counter, std::time_t now) {
    if (!counter.monthly) {
        return {};
    }
    std::tm utc{};
    gmtime_r(&now, &utc);
    std::array<char, 16> text{};
    const auto n = std::strftime(text.data(), text.size(), "%Y-%m", &utc);
    return {text.data(), n};
}

std::optional<std::vector<PolicyCounter>> parse_policy_counters(const nlohmann::json& config,
                                                                std::string& error) {
    std::vector<PolicyCounter> counters;
    const auto it = config.find("policy_counters");
    if (it == config.end()) {
        return counters;
    }
    if (!it->is_array()) {
        error = "policy_counters must be an array";
        return std::nullopt;
    }
    for (const auto& entry : *it) {
        try {
            PolicyCounter counter;
            counter.id = entry.at("policyCounterId").get<std::string>();
            counter.base_status = entry.at("baseStatus").get<std::string>();
            const auto period = entry.at("period").get<std::string>();
            if (period != "month" && period != "none") {
                error = "policy counter " + counter.id + ": period must be \"month\" or \"none\"";
                return std::nullopt;
            }
            counter.monthly = period == "month";
            counter.counts_idle_sessions = entry.value("countsIdleSessions", true);
            for (const auto& limit : entry.at("limits")) {
                const auto spend = limit.at("spend").get<double>();
                if (!std::isfinite(spend) || spend <= 0.0 || spend > 1e12) {
                    error = "policy counter " + counter.id + ": a limit's spend must be above 0";
                    return std::nullopt;
                }
                counter.limits.push_back({to_micro(spend), limit.at("status").get<std::string>()});
            }
            const bool ascending =
                std::adjacent_find(counter.limits.begin(),
                                   counter.limits.end(),
                                   [](const SpendingLimit& a, const SpendingLimit& b) {
                                       return a.spend_micro >= b.spend_micro;
                                   }) == counter.limits.end();
            if (counter.limits.empty() || !ascending) {
                error = "policy counter " + counter.id + ": limits must be given in rising order";
                return std::nullopt;
            }
            if (std::any_of(counters.begin(), counters.end(), [&](const PolicyCounter& other) {
                    return other.id == counter.id;
                })) {
                error = "policy counter " + counter.id + " is configured twice";
                return std::nullopt;
            }
            counters.push_back(std::move(counter));
        } catch (const nlohmann::json::exception& e) {
            error = std::string("unusable policy_counters entry: ") + e.what();
            return std::nullopt;
        }
    }
    return counters;
}

std::optional<std::time_t> counter_period_end(const PolicyCounter& counter, std::time_t now) {
    if (!counter.monthly) {
        return std::nullopt;
    }
    using namespace std::chrono;
    const auto today = floor<days>(system_clock::from_time_t(now));
    const year_month_day date{today};
    return system_clock::to_time_t(sys_days{(date.year() / date.month() + months{1}) / 1});
}

} // namespace chf
