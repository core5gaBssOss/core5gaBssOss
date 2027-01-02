#pragma once

// When an MBS user data ingest session is on the air, TS 29.580 V19 table 6.2.6.2.2-1 and TS 26.502
// V19 4.6.1.

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

namespace mbsf {

using Time = std::chrono::sys_seconds;

class Schedule {
public:
    // From `actPeriods` or `actPeriodsRepRule` of `session`; without both it is always on the air.
    // The error says what is wrong.
    static tl::expected<Schedule, std::string> of(const nlohmann::json& session);

    bool is_on(Time now) const;
    bool is_over(Time now) const; // it will never be on again
    // From the first to the last second; nothing for no end, or when there is no schedule.
    struct Span {
        std::optional<Time> start;
        std::optional<Time> end;
    };
    Span span() const;

private:
    std::vector<std::pair<Time, Time>> periods_; // empty: see below
    struct Rule {
        Time start;
        std::chrono::seconds duration;
        std::chrono::seconds interval;
    };
    std::optional<Rule> rule_; // without both: always
};

} // namespace mbsf
