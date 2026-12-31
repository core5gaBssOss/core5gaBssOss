// ADR-1029: the default offerings of the CHF are changed while it runs.
#include <nlohmann/json.hpp>

#include <string>
#include <vector>

#include "../../nfs/chf/src/customer_products.hpp"

#include <gtest/gtest.h>

namespace {

chf::CustomerProductsConfig with(const std::vector<std::string>& offerings) {
    std::string error;
    return *chf::parse_customer_products(
        {{"customer_products",
          {{"enabled", true}, {"default_offering_ids", offerings}, {"cache_seconds", 60}}}},
        error);
}

} // namespace

TEST(ChfDefaultProducts, AreTakenWhileItRuns) {
    sbi_core::http2::Client client{{}};
    chf::CustomerProducts products(with({"old"}), {"https://127.0.0.1:1"});
    // Not a SUPI: answered with the defaults, nobody is asked.
    EXPECT_EQ(products.find(client, "../x")->offering_ids, std::vector<std::string>{"old"});
    products.take(with({"new", "newer"}));
    EXPECT_EQ(products.find(client, "../x")->offering_ids,
              (std::vector<std::string>{"new", "newer"}));
}
