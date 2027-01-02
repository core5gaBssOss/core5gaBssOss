#pragma once

#include "sbi_core/http2_client.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <tl/expected.hpp>
#include <unordered_map>

#include "bss_sid/included_amount.hpp"
#include "bss_sid/product.hpp"

// ADR-1082: what provisioning needs to know about a product, asked of its owner, the product
// catalogue, over TMF620 (GET /productOffering/{id} and /productOfferingPrice/{id}).
namespace provisioning {

class ProductCatalog {
public:
    using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        const sbi_core::http2::ClientRequest&)>;

    // No usable answer. It says nothing about the product: to be asked again.
    struct Unavailable : std::runtime_error {
        using std::runtime_error::runtime_error;
    };

    // What an offering costs once and how long it lasts.
    struct Timed {
        std::string price, unit; // of the one-time prices, decimals; "0" without one
        int amount = 0;          // of the offering's term
        std::string duration;    // minutes | hours | days | weeks
    };
    struct Product {
        std::string name;
        std::string service_candidate;                           // its network profile, ADR-0988
        std::optional<Timed> timed;                              // none: it is not sold for a time
        std::map<std::string, bss_sid::IncludedAmount> included; // ADR-1006, by name
        std::string included_error; // why `included` cannot be used; empty: it can
    };

    // An answer is used again for `keep`, so that thousands of renewals do not ask as many times.
    ProductCatalog(Send send, std::string base_url, std::chrono::seconds keep);

    // nullptr: there is no such offering. Throws Unavailable.
    std::shared_ptr<const Product> product(const std::string& offering);
    // The same, but without an answer the last one, however old. Not for a price.
    std::shared_ptr<const Product> product_or_last_known(const std::string& offering);

private:
    using Clock = std::chrono::steady_clock;
    struct Known {
        std::shared_ptr<const Product> product;
        Clock::time_point asked;
    };
    // nullopt: 404
    std::optional<nlohmann::json> get(const std::string& collection, const std::string& id);
    std::shared_ptr<const Product> ask(const std::string& offering);

    Send send_;
    std::string root_;
    std::chrono::seconds keep_;
    std::mutex mutex_;
    std::unordered_map<std::string, Known> known_;
    Clock::time_point silent_until_{}; // it did not answer a moment ago
};

// What a product is, from its TMF620 resources.
ProductCatalog::Product read_product(const bss_sid::ProductOffering& offering,
                                     const std::vector<bss_sid::ProductOfferingPrice>& prices);

} // namespace provisioning
