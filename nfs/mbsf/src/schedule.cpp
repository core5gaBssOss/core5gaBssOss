#include "schedule.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>

namespace mbsf {

using nlohmann::json;

namespace {
std::optional<Time> time_of(const json& in, const char* name) {
    const auto at = sbi_core::parse_rfc3339_to_time_t(in.at(name).get<std::string>());
    return at.has_value() ? std::optional(Time(std::chrono::seconds(*at))) : std::nullopt;
}
} // namespace

tl::expected<Schedule, std::string> Schedule::of(const json& session) {
    Schedule out;
    if (session.contains("actPeriods") && session.contains("actPeriodsRepRule")) {
        return tl::unexpected("only one of actPeriods and actPeriodsRepRule may be there");
    }
    for (const auto& one : session.value("actPeriods", json::array())) {
        const auto start = time_of(one, "startTime");
        const auto end = time_of(one, "stopTime");
        if (!start.has_value() || !end.has_value() || *end <= *start) {
            return tl::unexpected("a period must end after it starts");
        }
        out.periods_.emplace_back(*start, *end);
    }
    std::ranges::sort(out.periods_);
    if (session.contains("actPeriodsRepRule")) {
        const auto& rule = session.at("actPeriodsRepRule");
        const auto start = time_of(rule, "startTime");
        const std::chrono::seconds duration(rule.at("duration").get<std::int64_t>());
        const std::chrono::seconds interval(rule.at("repetitionInterval").get<std::int64_t>());
        if (!start.has_value() || duration.count() < 1 || interval < duration) {
            return tl::unexpected("a repetition needs a duration, and an interval not below it");
        }
        out.rule_ = Rule{.start = *start, .duration = duration, .interval = interval};
    }
    return out;
}

bool Schedule::is_on(Time now) const {
    if (rule_.has_value()) {
        return now >= rule_->start && (now - rule_->start) % rule_->interval < rule_->duration;
    }
    return periods_.empty() || std::ranges::any_of(periods_, [now](const auto& one) {
               return one.first <= now && now < one.second;
           });
}

bool Schedule::is_over(Time now) const {
    return !periods_.empty() &&
           std::ranges::all_of(periods_, [now](const auto& one) { return one.second <= now; });
}

Schedule::Span Schedule::span() const {
    if (rule_.has_value()) {
        return {.start = rule_->start, .end = std::nullopt};
    }
    if (periods_.empty()) {
        return {};
    }
    auto end = periods_.front().second;
    for (const auto& one : periods_) {
        end = std::max(end, one.second);
    }
    return {.start = periods_.front().first, .end = end};
}

} // namespace mbsf
