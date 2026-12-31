#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

// ADR-1043: a product as an operator sees it (gui/web/src/schemas/product.schema.json) and as the
// catalogue keeps it: a TMF620 ProductOffering and its ProductOfferingPrices, whose
// prodSpecCharValueUse has the rules that the CHF reads.
namespace oam_gui_bff {

const nlohmann::json& product_schema();

// What is wrong with it; empty: nothing.
std::vector<std::string> check_product(const nlohmann::json& product);

// The bodies of POST /productOfferingPrice, in the order in which the CHF tries them.
std::vector<nlohmann::json> product_prices(const nlohmann::json& product);
// The body of POST /productOffering, with the IDs of its prices.
nlohmann::json product_offering(const nlohmann::json& product,
                                const std::vector<std::string>& price_ids);

// Back. What a product cannot say is named in "notShown", so that nobody takes it for complete.
nlohmann::json product_of(const nlohmann::json& offering, const nlohmann::json& prices);

} // namespace oam_gui_bff
