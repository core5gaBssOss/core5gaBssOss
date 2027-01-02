#pragma once

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>

#include "nf_config/pg_pool.hpp"
#include "shared_balances.hpp"

// ADR-1084: what an order of a customer does to balances. Each once per order, however often it is
// sent. Our own API, for provisioning.
namespace balance_management {

class OrderBalances {
public:
    OrderBalances(const std::string& conninfo, std::size_t pool_size)
        : pool_(conninfo, pool_size) {}

    // The first balance of a customer, or the amount added for one who comes back:
    //   { "order", "balance": the SUPI, "account", "msisdn"?, "returns": bool,
    //     "initial": {"amount", "unit", "usageType"} }
    SharedOutcome opening(const nlohmann::json& request);

    struct Purchase {
        SharedOutcome outcome;
        std::string start, end; // of the product
    };
    // Takes the price and makes the balances of what the product includes (ADR-1006):
    //   { "order", "balance": the SUPI, "account", "offering", "prepaid": bool,
    //     "price": {"value": a decimal, "unit"}, "amount" + "duration" (minutes|hours|days|weeks):
    //     how long, "start"?: a time (now), "included": [as in bss_sid::IncludedAmount],
    //     "members"?, "memberLimits"?, "check"?: true: only whether it is possible }
    // Sent again it gives the first answer. conflict: the balance does not cover the price.
    Purchase purchase(const nlohmann::json& request);
    // The customer did not get the product: money and balances as before. conflict: it was kept.
    SharedOutcome undo(const std::string& order);
    // The customers have these products.
    void keep(const nlohmann::json& orders);
    // [{order, balance}] of purchases about which nobody has said either for so long.
    nlohmann::json open_purchases(int seconds, int most);
    // What is left of the amounts of `purchases`, for `party`:
    //   [{purchase, name, unit, left, held, leftForThisMember?}]
    nlohmann::json included(const nlohmann::json& request);

private:
    nf_config::PgPool pool_;
};

//   POST /internal-balance/v1/opening, /purchase, /purchase/keep, /included,
//   POST /purchase/{order}/undo, GET /purchase?olderThan=<seconds>
void add_order_balance_routes(sbi_core::http2::Server& server, OrderBalances& balances);

} // namespace balance_management
