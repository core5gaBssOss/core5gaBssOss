#pragma once

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <optional>
#include <string>

#include "nf_config/pg_pool.hpp"

// ADR-1084: what an order does to a customer: who they are, their state and their products. One
// transaction for each order, once however often it is sent. Our own API, for provisioning.
namespace subscriber_management {

class CustomerOrders {
public:
    CustomerOrders(const std::string& conninfo, std::size_t pool_size)
        : pool_(conninfo, pool_size) {}

    // completed | rejected | conflict; `returns`: the order brought back somebody who had left.
    struct Outcome {
        std::string status;
        std::string error;
        bool returns = false;
    };
    //   { "order", "subscriber", "account", "action":
    //     activate: + "supi", "msisdn", "segment", "chargingMode", "individual", "offering"
    //     modify: + "offering"; suspend | resume | terminate
    //     buy | renew: + "offering", "product": {"start", "end", "price": {"value", "unit"},
    //       "sharing"}; renew also "after": the product that this one follows }
    Outcome apply(const nlohmann::json& request);

    // {status, segment, chargingMode, msisdn, offering}; nullopt: nobody has or had this SUPI.
    std::optional<nlohmann::json> customer(const std::string& subscriber);
    // Is this order stored? Of a customer, or, without one, a product that it brought.
    bool applied(const std::string& subscriber, const std::string& order);
    nlohmann::json products_of_orders(const nlohmann::json& orders); // those that have one

    // ADR-1072: products with something to do. renew: they have ended and are bought again; tell:
    // renewed, and the network has not heard of it; end: they have ended. [{product, subscriber,
    // supi, overdue: for a day}]
    nlohmann::json due(const std::string& step, int most);
    // An active product and its customer, for its renewal; nullopt: it is not active any more.
    std::optional<nlohmann::json> product(const std::string& id);
    // ended: it and the members' parts; told: the network heard of it; kept: it is not renewed.
    void mark(const std::string& id, const std::string& what);
    // The active products of a customer that have an end and a purchase: [{offering, purchase,
    // end}]
    nlohmann::json purchases(const std::string& subscriber);

private:
    nf_config::PgPool pool_;
};

//   /internal-customer/v1: POST /order, POST /order/products, GET /customer/{subscriber}, also
//   .../purchases and .../order/{order}, GET /due/{renew|tell|end}, GET /product/{id},
//   POST /product/{id}/{ended|told|not-renewed}
void add_customer_order_routes(sbi_core::http2::Server& server, CustomerOrders& orders);

} // namespace subscriber_management
