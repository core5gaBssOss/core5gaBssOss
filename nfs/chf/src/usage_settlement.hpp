#pragma once

// ADR-0804 (ADR-0793 option B, stage 2): what the CHF settles a converged-charging session on.
//
// TS 29.244 V19.6.0 clause 5.2.2.3.1 has the UP function reset its measurement counts at every
// usage report, and TS 32.255 V19.7.0 clause 5.2.1.2.1 closes the counts and starts new ones at
// every chargeable event, so each Update's usedUnitContainer carries one interval and the Release
// carries the remainder since the last report. A CHF that settles on the Release's figure alone
// (ADR-0297) charges only that remainder. This file holds the operator switch and the running sum.
//
// The SMF/UPF switch (`usage_reporting_mode`, ADR-0803) and this one flip together: "cumulative"
// pairs with "release_figure", "since_last_report" with "sum_of_intervals". A mismatched pair
// either undercharges (intervals settled on the last one) or overcharges (cumulative counts
// summed); nothing here can detect which the peer sends, so the pairing is the operator's.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "TS26510_CommonData_grp.hpp"
#include "nf_config/redis_router.hpp"

namespace chf {

enum class UsageSettlementMode {
    // ADR-0297: the Release's own usedUnitContainer figures. Correct when the SMF reports
    // cumulative counts, so the Release figure is already the session total. The default.
    kReleaseFigure,
    // ADR-0804: every Update's interval plus the Release's, kept per ChargingDataRef.
    kSumOfIntervals,
};

// "release_figure" | "sum_of_intervals"; std::nullopt for anything else (the caller fails start).
std::optional<UsageSettlementMode> parse_usage_settlement_mode(std::string_view value);

// ADR-1097: the payer of a request that names only a tenant (TS 32.279 table 6.1.1.2-1), and the
// total of a container that has only a direction. Everything after it uses these two.
void complete(sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request);

// The mode for one session. `configured` says how the SMF reports; an IMS node always reports the
// time since its last report, so an IMS call is the sum of its reports (ADR-0904).
UsageSettlementMode
settlement_mode_of(UsageSettlementMode configured,
                   const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request);

// Units as TS 32.291 reports them (Uint64 octets/units, Uint32 seconds), summed over every
// usedUnitContainer of every rating group in one request.
struct Units {
    std::int64_t volume = 0;
    std::int64_t service_units = 0;
    std::int64_t time = 0;
};
struct UsedUnits : Units {
    std::map<std::int64_t, Units> groups; // the same per rating group, each has its own price
};

UsedUnits sum_used_units(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request);

// The running sum per ChargingDataRef, in Redis next to the session's other settlement state
// (ChargingDataStore, ADR-0055/0297), so it survives a CHF restart exactly as reserved_total and
// the granted totals do. One hash per ref, single-key operations only (ADR-0444), so it routes
// the same in single and cluster mode.
class UsageIntervalLedger {
public:
    explicit UsageIntervalLedger(nf_config::RedisRouter redis) : redis_(std::move(redis)) {}

    // Adds one request's interval, keyed by its invocationSequenceNumber. Returns false, and adds
    // nothing, when that number was already added for this ref: a retransmission (TS 32.290
    // retransmissionIndicator, sent with the same invocationSequenceNumber) is counted once. The
    // claim and the increments are one Lua script, so a crash cannot leave a claimed number
    // without its units, and two copies racing each other cannot both count.
    bool add_interval(const std::string& ref,
                      std::int64_t invocation_sequence_number,
                      const UsedUnits& units);

    UsedUnits total(const std::string& ref) const;

    // Called once the session is settled: the sum has been debited and is not needed again.
    void erase(const std::string& ref);

private:
    std::string key(const std::string& ref) const;

    nf_config::RedisRouter redis_;
};

// What Release settles on. In kReleaseFigure mode the Release's own figures, the ledger is not
// touched (the ADR-0297 behaviour, unchanged). In kSumOfIntervals mode the Release's interval is
// added under its own invocationSequenceNumber and the session's whole sum is returned.
UsedUnits settlement_units(UsageSettlementMode mode,
                           UsageIntervalLedger& ledger,
                           const std::string& ref,
                           const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& release);

} // namespace chf
