#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// ADR-0850: which products a customer bought and how they pay, from bss/subscriber-management.
namespace chf {

struct CustomerProfile {
    bool postpaid = false;
    bool blocked = false; // suspended or terminated: nothing is granted (ADR-0876)
    // Offerings this customer may be rated from, first match first: their own, then the
    // operator's default_offering_ids.
    std::vector<std::string> offering_ids;
    // ADR-0986: when those that were bought for a time end.
    std::map<std::string, std::time_t> ends;
    // ADR-1006: the purchases of an offering whose included amounts this customer uses, the one
    // that ends first before the others.
    std::map<std::string, std::vector<std::string>> purchases;
};

struct ProductCharge {
    std::string id, supi, offering_id, name, date; // date: RFC 3339
    double price = 0.0;
    std::string unit;
};

// Without the products whose time is over.
CustomerProfile without_ended(CustomerProfile profile, std::time_t now);

struct CustomerProductsConfig {
    bool enabled = false;
    std::vector<std::string> default_offering_ids;
    std::chrono::seconds cache_seconds{60};
};

// config/chf.json `customer_products`; absent means disabled. An unusable value is an error.
std::optional<CustomerProductsConfig> parse_customer_products(const nlohmann::json& config,
                                                              std::string& error);

// The profile in a Subscriber answer of subscriber-management. Throws nlohmann::json::exception on
// a body of another shape.
CustomerProfile customer_profile_from(const nlohmann::json& subscriber,
                                      const std::vector<std::string>& default_offering_ids);

// Only characters a SUPI (TS 23.003) can have: it goes into a URL path.
bool is_safe_supi(const std::string& supi);

class CustomerProducts {
public:
    CustomerProducts(CustomerProductsConfig config, std::vector<std::string> bases);

    // Other default offerings and another time to remember (ADR-1029), from the next request on.
    void take(CustomerProductsConfig config);

    // std::nullopt when subscriber-management gives no usable answer and none is remembered: the
    // price is then unknown. A customer it does not know has the default offerings only.
    // `ask_again` (a session starts) does not take a remembered answer while there is another: the
    // product may just have been changed (ADR-0876).
    std::optional<CustomerProfile>
    find(sbi_core::http2::Client& client, const std::string& supi, bool ask_again = false);

    // ADR-0986: what was paid once for products bought in this time, for the bill; std::nullopt
    // when subscriber-management gives no usable answer. Without `supi` of all customers.
    std::optional<std::vector<ProductCharge>> charges(sbi_core::http2::Client& client,
                                                      const std::string& supi,
                                                      const std::string& from,
                                                      const std::string& to);

private:
    struct Entry {
        CustomerProfile profile;
        std::chrono::steady_clock::time_point fetched;
    };

    void remember(const std::shared_ptr<const CustomerProductsConfig>& under,
                  const std::string& supi,
                  const CustomerProfile& profile);

    static constexpr std::size_t kMaxRemembered = 500'000;
    std::atomic<std::shared_ptr<const CustomerProductsConfig>> config_;
    const std::vector<std::string> bases_;
    const std::string& next_base();
    std::mutex mutex_;
    std::unordered_map<std::string, Entry> remembered_;
};

} // namespace chf
