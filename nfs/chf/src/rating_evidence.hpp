#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

#include "rating_decision_store.hpp"

// ADR-0867: everything the amount of a session was calculated from, kept with its rating decisions,
// so that an old charge can be calculated again after the catalogue has changed. No I/O.
namespace chf {

inline constexpr const char* kSettlementRule = "session-settlement";

// The inputs of proportional_debit at the end of a session. `used_*` is what the consumer reported;
// the pooling rates (ADR-0330) are 0 when the price has none.
struct SettlementInputs {
    double reserved = 0.0;
    double granted_volume = 0.0;
    double granted_service_units = 0.0;
    double granted_time = 0.0;
    double used_volume = 0.0;
    double used_service_units = 0.0;
    double used_time = 0.0;
    double pool_octets_per_second = 0.0;
    double pool_octets_per_service_unit = 0.0;
};

// What the session costs.
double settlement_amount(const SettlementInputs& in);

RatingDecisionRecord settlement_decision(const std::string& charging_data_ref,
                                         const std::string& supi,
                                         const SettlementInputs& in,
                                         double amount,
                                         const std::optional<std::string>& currency);

// `decisions` as RatingDecisionStore::find_by_charging_data_ref returns them. Members of the
// result:
//   reservedAmount / reservedAmountAgain   what the reservations held; the same from price and
//   grant amount / amountAgain                   what the session cost; the same from the stored
//   inputs currency, agrees                       true when both pairs are equal
// `amount*` are absent while the session has not ended. nullopt without decisions, or when one was
// written before ADR-0867 and has no price.
std::optional<nlohmann::json> rate_again(const std::vector<nlohmann::json>& decisions);

} // namespace chf
