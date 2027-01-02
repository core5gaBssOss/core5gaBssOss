#pragma once

#include <nlohmann/json.hpp>

#include <pqxx/pqxx>
#include <string>

#include "product_catalog.hpp"

// ADR-1006: see bss_sid/included_amount.hpp for what a price says.
namespace provisioning {

// `members`, `memberLimits` and `renew` of an order `buy`: why they cannot be used, empty if they
// can.
std::string check_sharing(const nlohmann::json& request);

// Makes the balances of what `purchase` (a product_subscription) includes, and gives its members
// their part. Throws when that is not possible.
void add_included(pqxx::work& t,
                  const std::string& purchase,
                  const std::string& offering,
                  const ProductCatalog::Product& product,
                  const nlohmann::json& sharing);

} // namespace provisioning
