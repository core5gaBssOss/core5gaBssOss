#pragma once

#include <nlohmann/json.hpp>

#include <string>

// ADR-1006: see bss_sid/included_amount.hpp for what a price says.
namespace provisioning {

// `members`, `memberLimits` and `renew` of an order `buy`: why they cannot be used, empty if they
// can.
std::string check_sharing(const nlohmann::json& request);

} // namespace provisioning
