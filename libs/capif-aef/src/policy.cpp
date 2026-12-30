#include "capif_aef/policy.hpp"

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace capif {

namespace {

bool within(const sbi_gen::TimeRangeList& range, PolicyGate::Clock::time_point now) {
    const auto start = range.startTime ? sbi_core::parse_rfc3339(*range.startTime) : std::nullopt;
    const auto stop = range.stopTime ? sbi_core::parse_rfc3339(*range.stopTime) : std::nullopt;
    // A time that cannot be read allows nothing.
    return (!range.startTime || (start && *start <= now)) &&
           (!range.stopTime || (stop && now < *stop));
}

} // namespace

std::optional<Refusal> PolicyGate::admit(const sbi_gen::ApiInvokerPolicy& policy,
                                         const std::string& invoker_id,
                                         const std::string& api_name,
                                         Clock::time_point now) {
    const auto& ranges = policy.allowedInvocationTimeRangeList;
    if (ranges && !ranges->empty() &&
        std::ranges::none_of(*ranges, [now](const auto& r) { return within(r, now); })) {
        return Refusal::NotNow;
    }
    const std::lock_guard lock(mutex_);
    auto& use = uses_[{invoker_id, api_name}];
    if (policy.allowedTotalInvocations && use.total >= *policy.allowedTotalInvocations) {
        return Refusal::TooMany;
    }
    if (policy.allowedInvocationsPerSecond) {
        const auto rate = static_cast<double>(*policy.allowedInvocationsPerSecond);
        if (!use.started) {
            use.started = true;
            use.left = rate;
        } else {
            const auto passed = std::chrono::duration<double>(now - use.at).count();
            use.left = std::min(rate, use.left + (rate * std::max(passed, 0.0)));
        }
        use.at = now;
        if (use.left < 1.0) {
            return Refusal::TooFast;
        }
        use.left -= 1.0;
    }
    ++use.total;
    return std::nullopt;
}

nlohmann::json PolicyGate::totals() const {
    const std::lock_guard lock(mutex_);
    auto out = nlohmann::json::array();
    for (const auto& [key, use] : uses_) {
        out.push_back({key.first, key.second, use.total});
    }
    return out;
}

void PolicyGate::restore(const nlohmann::json& totals) {
    const std::lock_guard lock(mutex_);
    for (const auto& t : totals) {
        uses_[{t.at(0).get<std::string>(), t.at(1).get<std::string>()}].total =
            t.at(2).get<std::int64_t>();
    }
}

void PolicyGate::forget(const std::string& invoker_id) {
    const std::lock_guard lock(mutex_);
    std::erase_if(uses_, [&invoker_id](const auto& u) { return u.first.first == invoker_id; });
}

} // namespace capif
