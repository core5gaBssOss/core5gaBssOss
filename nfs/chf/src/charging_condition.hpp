#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// ADR-1003: prices that depend on a fact, such as whether a car moves or how busy a slice is. What
// the CHF was told is in facts.hpp; here is only what a price makes of it. No I/O.
namespace chf {

// What a price asks of a value: the value itself, an array of which one has to fit, or an object
// with `min` and/or `max` for a number. A fact that nobody told is null.
bool fits(const nlohmann::json& required, const nlohmann::json& actual);

// The values a fact had, each from a time (Unix ms) on, oldest first.
using FactHistory = std::vector<std::pair<std::int64_t, nlohmann::json>>;
nlohmann::json value_at(const FactHistory& history, std::int64_t ms);

// The characteristics `chargedWhile` (only the time in which the fact fits is charged) and
// `chargedIf` (charged when it fits at the end) of a price:
//   { "fact": name, "is" or "isNot": what `fits` takes, "otherwisePercent"?: 0..100, 0 if absent }
struct ChargingCondition {
    enum class When { kWhile, kIf };
    When when = When::kWhile;
    std::string fact;
    nlohmann::json required;
    bool negated = false;
    double otherwise = 0.0; // the part of the price without the fact, 0 to 1
    std::string message;    // ADR-1011, of `refuseIf` only: what the customer is told
    // Whose fact it is, the first who has it: the user, the group, the slice, the network.
    std::vector<std::string> subjects;
};
// nullopt: not such an object, or an unknown member in it.
std::optional<ChargingCondition> parse_condition(ChargingCondition::When when,
                                                 const nlohmann::json& characteristic);
nlohmann::json to_json(const ChargingCondition& condition);
std::optional<ChargingCondition> condition_from_json(const nlohmann::json& stored);

// The part of its price, 0 to 1, that a use from `from` to `to` (Unix ms) costs.
double charged_part(const ChargingCondition& condition,
                    const FactHistory& history,
                    std::int64_t from,
                    std::int64_t to);

} // namespace chf
