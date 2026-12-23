#include "rating_evidence.hpp"

#include <cmath>

#include "charging_engine.hpp"
#include "unit_pooling.hpp"

namespace chf {

using nlohmann::json;

double settlement_amount(const SettlementInputs& in) {
    double volume = in.used_volume;
    double service_units = in.used_service_units;
    double time = in.used_time;
    if (in.pool_octets_per_second > 0.0 || in.pool_octets_per_service_unit > 0.0) {
        UnitPooling pooling;
        if (in.pool_octets_per_second > 0.0) {
            pooling.octets_per_second = in.pool_octets_per_second;
        }
        if (in.pool_octets_per_service_unit > 0.0) {
            pooling.octets_per_service_unit = in.pool_octets_per_service_unit;
        }
        // Drawn from the volume allowance, so not proportioned on their own as well.
        volume = pooled_used_volume(pooling, volume, service_units, time);
        service_units = 0.0;
        time = 0.0;
    }
    return proportional_debit(in.reserved,
                              in.granted_volume,
                              volume,
                              in.granted_service_units,
                              service_units,
                              in.granted_time,
                              time);
}

RatingDecisionRecord settlement_decision(const std::string& charging_data_ref,
                                         const std::string& supi,
                                         const SettlementInputs& in,
                                         double amount,
                                         const std::optional<std::string>& currency) {
    RatingDecisionRecord out{};
    out.chargingDataRef = charging_data_ref;
    out.subscriberIdentifier = supi;
    out.tariffId = kSettlementRule;
    out.ruleFiredId = kSettlementRule;
    out.ratedAmount = amount;
    out.currency = currency;
    out.inputSnapshot = {{"chargingDataRef", charging_data_ref},
                         {"reservedTotal", in.reserved},
                         {"grantedVolume", in.granted_volume},
                         {"grantedServiceUnits", in.granted_service_units},
                         {"grantedTime", in.granted_time},
                         {"usedVolume", in.used_volume},
                         {"usedServiceUnits", in.used_service_units},
                         {"usedTime", in.used_time},
                         {"poolOctetsPerSecond", in.pool_octets_per_second},
                         {"poolOctetsPerServiceUnit", in.pool_octets_per_service_unit}};
    return out;
}

std::optional<json> rate_again(const std::vector<json>& decisions) {
    if (decisions.empty()) {
        return std::nullopt;
    }
    const auto same = [](double a, double b) { return std::abs(a - b) < 0.5e-6; };
    double reserved = 0.0;
    double reserved_again = 0.0;
    std::optional<SettlementInputs> end;
    json out = json::object();
    try {
        for (const auto& decision : decisions) {
            const auto& in = decision.at("input_snapshot");
            if (decision.value("ruleFiredId", "") == kSettlementRule) {
                end = SettlementInputs{
                    .reserved = in.at("reservedTotal").get<double>(),
                    .granted_volume = in.at("grantedVolume").get<double>(),
                    .granted_service_units = in.at("grantedServiceUnits").get<double>(),
                    .granted_time = in.at("grantedTime").get<double>(),
                    .used_volume = in.at("usedVolume").get<double>(),
                    .used_service_units = in.at("usedServiceUnits").get<double>(),
                    .used_time = in.at("usedTime").get<double>(),
                    .pool_octets_per_second = in.at("poolOctetsPerSecond").get<double>(),
                    .pool_octets_per_service_unit =
                        in.at("poolOctetsPerServiceUnit").get<double>()};
                out["amount"] = decision.at("ratedAmount");
            } else if (in.value("reserved", false)) {
                reserved += decision.at("ratedAmount").get<double>();
                reserved_again += in.at("unitPrice").get<double>() *
                                  in.at("grantedUnits").get<double>() /
                                  in.at("unitSize").get<double>();
                out["currency"] = decision.at("currency");
            }
        }
    } catch (const json::exception&) {
        return std::nullopt;
    }
    out["reservedAmount"] = reserved;
    out["reservedAmountAgain"] = reserved_again;
    bool agrees = same(reserved, reserved_again);
    if (end.has_value()) {
        const auto again = settlement_amount(*end);
        out["amountAgain"] = again;
        agrees =
            agrees && same(end->reserved, reserved) && same(out["amount"].get<double>(), again);
    }
    out["agrees"] = agrees;
    return out;
}

} // namespace chf
