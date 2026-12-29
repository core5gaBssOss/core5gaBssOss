// ADR-0297: the consumed-fraction arithmetic, in its own translation unit ON PURPOSE.
//
// It is declared in charging_engine.hpp with the rest of the charging API, because that is where a
// reader looks for it. It is DEFINED here because charging_engine.cpp pulls in the HTTP/2 client,
// the CDR writer, the rating-decision store and the ONNX quota sizer, and a test that wants to
// check a division should not have to link all of that. Pure arithmetic, no dependencies beyond
// <algorithm>, compiled into both the chf binary and the test binary.

#include <algorithm>
#include <cmath>

#include "charging_engine.hpp"

namespace chf {

namespace {

// ADR-0867: money has 6 decimals (ADR-0445). Rounded here, once, so that the balance, the charging
// record and the bill carry the same amount; never above what is held.
double whole_micros(double amount, double limit) {
    const double rounded = std::round(amount * 1e6) / 1e6;
    return rounded <= limit ? rounded : std::floor(limit * 1e6) / 1e6;
}

} // namespace

double proportional_debit(double total_reserved,
                          double granted_volume,
                          double used_volume,
                          double granted_service_units,
                          double used_service_units,
                          double granted_time,
                          double used_time) {
    if (total_reserved <= 0.0) {
        return 0.0;
    }
    // No grant recorded at all -> nothing to proportion against. Charge the full reservation
    // rather than nothing: an unmeasurable session is not a free session.
    const bool has_volume_grant = granted_volume > 0.0;
    const bool has_unit_grant = granted_service_units > 0.0;
    const bool has_time_grant = granted_time > 0.0;
    if (!has_volume_grant && !has_unit_grant && !has_time_grant) {
        return whole_micros(total_reserved, total_reserved);
    }

    double granted_weight = 0.0;
    double consumed_weight = 0.0;
    if (has_volume_grant) {
        granted_weight += granted_volume;
        consumed_weight += std::min(used_volume, granted_volume);
    }
    if (has_unit_grant) {
        granted_weight += granted_service_units;
        consumed_weight += std::min(used_service_units, granted_service_units);
    }
    // ADR-0304: seconds, proportioned against their own grant like the other two dimensions and
    // never summed with them -- octets, service units and seconds are not commensurable.
    if (has_time_grant) {
        granted_weight += granted_time;
        consumed_weight += std::min(used_time, granted_time);
    }
    if (granted_weight <= 0.0) {
        return whole_micros(total_reserved, total_reserved);
    }
    const double fraction = consumed_weight / granted_weight;
    return whole_micros(std::max(total_reserved * fraction, 0.0), total_reserved);
}

AiScaledGrant ai_scaled_grant(std::uint64_t base_volume,
                              double base_cost,
                              double predicted_usage,
                              double min_multiplier,
                              double max_multiplier) {
    AiScaledGrant out{base_volume, base_cost, 1.0};
    if (base_volume == 0) {
        return out;
    }
    const double base = static_cast<double>(base_volume);
    const double m = std::clamp(predicted_usage / base, min_multiplier, max_multiplier);
    out.volume = static_cast<std::uint64_t>(base * m);
    // The multiplier actually applied after rounding the volume to whole octets, so the cost
    // follows the granted volume exactly.
    out.multiplier = static_cast<double>(out.volume) / base;
    out.cost = base_cost * out.multiplier;
    return out;
}

LimitedGrant limited_grant(std::uint64_t volume, double cost, std::uint64_t max_volume) {
    if (max_volume == 0 || volume <= max_volume) {
        return {volume, cost};
    }
    const double part = static_cast<double>(max_volume) / static_cast<double>(volume);
    // The small addition keeps an exact product such as 0.512 from being cut to 0.511999.
    const double micros = std::floor(cost * part * 1e6 + 1e-6);
    if (micros < 1.0) { // free, or cheaper than money can say: the price per octet stays
        return {max_volume, cost * part};
    }
    const double limited = micros / 1e6;
    const auto octets =
        static_cast<std::uint64_t>(std::llround(static_cast<double>(volume) * (limited / cost)));
    return {std::min(octets, max_volume), limited};
}

} // namespace chf
