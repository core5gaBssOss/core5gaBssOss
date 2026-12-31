#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "cdr.hpp"
#include "rating_decision_store.hpp"
#include "settlement.hpp"
#include "usage_settlement.hpp"

// ADR-0867: everything the amount of a session was calculated from, kept with its rating decisions,
// so that an old charge can be calculated again after the catalogue has changed. No I/O.
namespace chf {

inline constexpr const char* kSettlementRule = "session-settlement";

// ADR-1006: units held in the balance of an included amount.
struct IncludedHold {
    std::string bucket;
    double units = 0.0;
};

// The inputs of proportional_debit at the end of a session. `used_*` is what the consumer reported;
// the pooling rates (ADR-0330) are 0 when the price has none.
struct SettlementInputs {
    std::optional<std::int64_t> rating_group; // none: the whole session
    double reserved = 0.0;
    double granted_volume = 0.0;
    double granted_service_units = 0.0;
    double granted_time = 0.0;
    double used_volume = 0.0;
    double used_service_units = 0.0;
    double used_time = 0.0;
    double pool_octets_per_second = 0.0;
    double pool_octets_per_service_unit = 0.0;
    double charged_part = 1.0; // ADR-1003: of the price, 0 to 1
    double free_below = 0.0;   // ADR-1003: seconds; a shorter use is free
    double share = 0.0;        // ADR-1001: the part of the cost that share_to gets, 0 to 1
    std::string share_to;
    // ADR-1006: units that the product includes. They are used first and cost nothing; `granted_*`
    // and `reserved` are only of what came after them. One hold for each balance, first used first.
    double included = 0.0;
    std::string included_unit; // octets, seconds or units
    std::vector<IncludedHold> holds;
};

// ADR-0890: what a session was granted (ChargingDataStore::get_grants); used_* are 0. `groups` is
// `total` per rating group, but for a session from before ADR-0890, where some may be missing.
struct SessionGrants {
    SettlementInputs total;
    std::vector<SettlementInputs> groups;
};

// Every rating group has its own price, so each is settled on its own grant and usage. A group that
// was used without a grant costs nothing, except that a pooling group (ADR-0330) pays for it. One
// part, the whole session, when the groups do not add up to it.
std::vector<SettlementInputs> settlement_parts(const SessionGrants& grants, const UsedUnits& used);

// What the session costs.
double settlement_amount(const SettlementInputs& in);
double settlement_amount(const std::vector<SettlementInputs>& parts);

// ADR-1006: how many of the included units were used, and the same for each balance they are of.
double included_used(const SettlementInputs& in);
std::vector<IncludedHold> included_debits(const std::vector<SettlementInputs>& parts);

// Of an event, which is over when it is charged: all that it holds.
std::vector<SettlementInputs> all_included_used(const SessionGrants& grants);

// ADR-1001: what each other party gets of the cost of these parts.
std::vector<Share> shares_of(const std::vector<SettlementInputs>& parts);

// ADR-0949: what a rating group used and cost in a session that ended. The volumes add up to
// `used.volume` and the costs to settlement_amount(parts).
struct ClosingShare {
    std::int64_t rating_group = 0;
    std::int64_t volume = 0;
    double cost = 0.0;
};
// Of each rating group that used or cost something. Empty: none did, or the session cannot be
// divided (settlement_parts), so one record has all of it.
std::vector<ClosingShare> closing_shares(const std::vector<SettlementInputs>& parts,
                                         const UsedUnits& used);
// `last` has everything but the shares: the session's final CDRs, one for each share. Without
// shares `last` alone.
std::vector<CdrRecord> closing_cdrs(const CdrRecord& last, const std::vector<ClosingShare>& shares);

RatingDecisionRecord settlement_decision(const std::string& charging_data_ref,
                                         const std::string& supi,
                                         const std::vector<SettlementInputs>& parts,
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
