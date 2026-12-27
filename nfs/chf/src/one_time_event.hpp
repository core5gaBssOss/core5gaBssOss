#pragma once

// ADR-0848: one-time events (TS 32.291 6.1.6.2.1.1: "this is a one-time event that there will be
// no update or release") and the units of a single SMS, which its request does not carry.

#include <cstdint>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "TS26510_CommonData_grp.hpp"

namespace chf {

enum class EventKind {
    None, // a charging session: Initial / Update / Termination
    Iec,  // Immediate Event Charging: charged now, refused when the account cannot cover it
    Pec,  // Post Event Charging: the service was already delivered, so never refused
};

// oneTimeEvent true without oneTimeEventType is taken as IEC, the type that checks the account.
// An unknown type is an error.
tl::expected<EventKind, std::string>
event_kind(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request);

enum class SmsPhase { Initial, Termination, Event };

// TS 32.274 table 6.2a.1.2.1.1: Multiple Unit Usage "is present when the number of units is beyond
// one (i.e. more than one SMS)", so one SMS arrives without a rating group or units. This adds
// them: `rating_group`, and one unit -- or none when sMSresult is present ("the result of the
// attempted SM transaction, if unsuccessful"). Returns false, changing nothing, when the request
// is not an SMS one or already carries units.
bool add_single_sms_usage(sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request,
                          std::int64_t rating_group,
                          SmsPhase phase);

// The service specific units one usage of a one-time event stands for: the used ones, else the
// requested ones, else nothing.
std::optional<std::uint64_t>
event_service_units(const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage);

// The service specific units a session asks for, e.g. one picture message (ADR-0926): that many are
// reserved, not a whole price unit. Nothing when it names no number.
std::optional<std::uint64_t>
asked_service_units(const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage);

} // namespace chf
