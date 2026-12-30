#include "charging_condition.hpp"

#include <algorithm>

namespace chf {

using nlohmann::json;

bool fits(const json& required, const json& actual) {
    if (required.is_array()) {
        return std::any_of(required.begin(), required.end(), [&actual](const json& one) {
            return !one.is_array() && fits(one, actual);
        });
    }
    if (required.is_object() && !required.empty() &&
        std::all_of(required.items().begin(), required.items().end(), [](const auto& bound) {
            return (bound.key() == "min" || bound.key() == "max") && bound.value().is_number();
        })) {
        const auto number = actual.is_number() ? actual.get<double>() : 0.0;
        return actual.is_number() &&
               (!required.contains("min") || number >= required.at("min").get<double>()) &&
               (!required.contains("max") || number <= required.at("max").get<double>());
    }
    return required == actual;
}

json value_at(const FactHistory& history, std::int64_t ms) {
    json value;
    for (const auto& [since, now] : history) {
        if (since > ms) {
            break;
        }
        value = now;
    }
    return value;
}

std::optional<ChargingCondition> parse_condition(ChargingCondition::When when, const json& in) {
    if (!in.is_object() || !in.contains("fact") || !in.at("fact").is_string() ||
        in.contains("is") == in.contains("isNot")) {
        return std::nullopt;
    }
    ChargingCondition out;
    out.when = when;
    out.fact = in.at("fact").get<std::string>();
    out.negated = in.contains("isNot");
    out.required = in.at(out.negated ? "isNot" : "is");
    if (const auto percent = in.find("otherwisePercent"); percent != in.end()) {
        if (!percent->is_number() || *percent < 0.0 || *percent > 100.0) {
            return std::nullopt;
        }
        out.otherwise = percent->get<double>() / 100.0;
    }
    if (in.size() != (in.contains("otherwisePercent") ? 3U : 2U)) {
        return std::nullopt;
    }
    return out;
}

json to_json(const ChargingCondition& condition) {
    return {{"when", condition.when == ChargingCondition::When::kIf ? "if" : "while"},
            {"fact", condition.fact},
            {"required", condition.required},
            {"negated", condition.negated},
            {"otherwise", condition.otherwise},
            {"subjects", condition.subjects}};
}

std::optional<ChargingCondition> condition_from_json(const json& stored) {
    try {
        ChargingCondition out;
        out.when = stored.at("when") == "if" ? ChargingCondition::When::kIf
                                             : ChargingCondition::When::kWhile;
        stored.at("fact").get_to(out.fact);
        out.required = stored.at("required");
        stored.at("negated").get_to(out.negated);
        stored.at("otherwise").get_to(out.otherwise);
        stored.at("subjects").get_to(out.subjects);
        return out;
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

double charged_part(const ChargingCondition& condition,
                    const FactHistory& history,
                    std::int64_t from,
                    std::int64_t to) {
    const auto part_of = [&condition](const json& value) {
        return fits(condition.required, value) != condition.negated ? 1.0 : condition.otherwise;
    };
    if (condition.when == ChargingCondition::When::kIf || to <= from) {
        return part_of(value_at(history, to));
    }
    double sum = 0.0;
    auto at = from;
    auto value = value_at(history, from);
    for (const auto& [since, next] : history) {
        if (since <= from) {
            continue;
        }
        if (since >= to) {
            break;
        }
        sum += part_of(value) * static_cast<double>(since - at);
        at = since;
        value = next;
    }
    sum += part_of(value) * static_cast<double>(to - at);
    return sum / static_cast<double>(to - from);
}

} // namespace chf
