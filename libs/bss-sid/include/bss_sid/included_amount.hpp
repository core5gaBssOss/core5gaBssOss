#pragma once

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>

// ADR-1006: the characteristic `included` of a ProductOfferingPrice, not a TMF620 field:
//   { "name": "data", "amount": 20, "unit": "GB", "then": "pay" (default) or "stop" }
// So much is in the product and costs nothing more. Beyond it the price itself holds, or nothing is
// served. Prices of one offering with the same name draw from one amount. The provisioning makes a
// balance of it when the product is bought, and the CHF takes from that.
namespace bss_sid {

struct IncludedAmount {
    enum class Kind { kOctets, kSeconds, kUnits };
    std::string name;
    double amount = 0.0; // whole octets, seconds or service units
    Kind kind = Kind::kUnits;
    bool stop = false;
};

inline const char* unit_of(IncludedAmount::Kind kind) {
    return kind == IncludedAmount::Kind::kOctets    ? "octets"
           : kind == IncludedAmount::Kind::kSeconds ? "seconds"
                                                    : "units";
}

// std::nullopt: not such an object, or an unknown member in it.
inline std::optional<IncludedAmount> parse_included_amount(const nlohmann::json& value) {
    if (!value.is_object()) {
        return std::nullopt;
    }
    for (const auto& [key, unused] : value.items()) {
        if (key != "name" && key != "amount" && key != "unit" && key != "then") {
            return std::nullopt;
        }
    }
    const auto text = [&](const char* key) {
        const auto it = value.find(key);
        return it != value.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    IncludedAmount out;
    out.name = text("name");
    auto unit = text("unit");
    std::transform(unit.begin(), unit.end(), unit.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    double factor = 1.0;
    if (unit == "GB" || unit == "MB") {
        out.kind = IncludedAmount::Kind::kOctets;
        factor = unit == "GB" ? 1e9 : 1e6;
    } else if (unit == "SEC" || unit == "MIN" || unit == "HOUR") {
        out.kind = IncludedAmount::Kind::kSeconds;
        factor = unit == "SEC" ? 1.0 : unit == "MIN" ? 60.0 : 3600.0;
    } else if (unit != "UNIT") {
        return std::nullopt;
    }
    const auto then = value.contains("then") ? text("then") : std::string("pay");
    const auto amount = value.find("amount");
    const bool named = !out.name.empty() && out.name.size() <= 64 &&
                       std::all_of(out.name.begin(), out.name.end(), [](unsigned char c) {
                           return std::isalnum(c) != 0 || c == '-';
                       });
    if (!named || (then != "pay" && then != "stop") || amount == value.end() ||
        !amount->is_number()) {
        return std::nullopt;
    }
    out.amount = std::floor(amount->get<double>() * factor + 1e-6);
    out.stop = then == "stop";
    // Up to where a double still counts single octets.
    return out.amount >= 1.0 && out.amount <= 9e15 ? std::optional(out) : std::nullopt;
}

// The balance that holds it.
inline std::string included_bucket_id(const std::string& purchase, const std::string& name) {
    return "inc-" + purchase + "-" + name;
}

} // namespace bss_sid
