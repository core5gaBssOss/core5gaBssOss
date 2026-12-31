#include "charging_condition.hpp"

#include <algorithm>

namespace chf {

using nlohmann::json;

namespace {

// ADR-1042: the tests of a value. An object with any other member is a value itself.
bool is_test(const std::string& name, const json& operand) {
    return ((name == "min" || name == "max") && operand.is_number()) ||
           (name == "prefix" && operand.is_string()) ||
           (name == "exists" && operand.is_boolean()) || name == "not";
}

bool passes(const std::string& name, const json& operand, const json& actual) {
    if (name == "min") {
        return actual.is_number() && actual.get<double>() >= operand.get<double>();
    }
    if (name == "max") {
        return actual.is_number() && actual.get<double>() <= operand.get<double>();
    }
    if (name == "prefix") {
        return actual.is_string() &&
               actual.get_ref<const std::string&>().starts_with(operand.get<std::string>());
    }
    if (name == "exists") {
        return actual.is_null() != operand.get<bool>();
    }
    return !fits(operand, actual); // "not"
}

} // namespace

bool fits(const json& required, const json& actual) {
    if (required.is_array()) {
        return std::any_of(required.begin(), required.end(), [&actual](const json& one) {
            return !one.is_array() && fits(one, actual);
        });
    }
    if (required.is_object() && !required.empty() &&
        std::ranges::all_of(required.items(),
                            [](const auto& one) { return is_test(one.key(), one.value()); })) {
        return std::ranges::all_of(required.items(), [&actual](const auto& one) {
            return passes(one.key(), one.value(), actual);
        });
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
