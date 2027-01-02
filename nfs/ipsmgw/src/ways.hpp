#pragma once

// Which way an SMS goes to a phone that may be in the IMS and at an SMSF (TS 23.540 5.1.4 step 7,
// 5.1.6 step 11: one way after the other, as the operator wants it).

#include <functional>
#include <optional>
#include <string>

#include "sip_delivery.hpp"
#include "sms_routing/sms_routing.hpp"

namespace ipsmgw {

enum class Order { ImsFirst, SmsfFirst, ImsOnly };
std::optional<Order> parse_order(const std::string& text);

struct Ways {
    // Empty: the phone cannot be reached that way.
    std::function<tl::expected<sms_core::RpMessage, SipFailure>()> ims;
    std::function<sms_routing::Outcome()> smsf;
};

// The phone's report, or why there is none. When the phone may have the SMS already, because it was
// sent and only the report is missing, no other way is tried: the phone would show it twice.
sms_routing::Outcome
deliver(Order order, const Ways& ways, const sms_core::CpMessage& from_the_sms_gmsc);

} // namespace ipsmgw
