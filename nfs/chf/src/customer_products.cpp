#include "customer_products.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <cctype>

namespace chf {

using nlohmann::json;

std::optional<CustomerProductsConfig> parse_customer_products(const json& config,
                                                              std::string& error) {
    CustomerProductsConfig out;
    const auto it = config.find("customer_products");
    if (it == config.end()) {
        return out;
    }
    try {
        for (const auto& [key, value] : it->items()) {
            if (key != "enabled" && key != "default_offering_ids" && key != "cache_seconds") {
                error = "customer_products has no setting " + key;
                return std::nullopt;
            }
        }
        out.enabled = it->at("enabled").get<bool>();
        out.default_offering_ids = it->at("default_offering_ids").get<std::vector<std::string>>();
        const auto seconds = it->at("cache_seconds").get<std::int64_t>();
        if (seconds < 0 || seconds > 86'400) {
            error = "customer_products.cache_seconds must be 0 to 86400";
            return std::nullopt;
        }
        out.cache_seconds = std::chrono::seconds(seconds);
    } catch (const json::exception& e) {
        error = std::string("unusable customer_products: ") + e.what();
        return std::nullopt;
    }
    return out;
}

CustomerProfile customer_profile_from(const json& subscriber,
                                      const std::vector<std::string>& default_offering_ids) {
    CustomerProfile profile;
    profile.postpaid = subscriber.value("chargingMode", std::string()) == "POSTPAID";
    const auto status = subscriber.value("status", std::string());
    profile.blocked = status == "suspended" || status == "terminated";
    for (const auto& product : subscriber.at("productSubscriptions")) {
        profile.offering_ids.push_back(product.at("productOfferingId").get<std::string>());
    }
    profile.offering_ids.insert(
        profile.offering_ids.end(), default_offering_ids.begin(), default_offering_ids.end());
    return profile;
}

bool is_safe_supi(const std::string& supi) {
    return !supi.empty() && std::all_of(supi.begin(), supi.end(), [](unsigned char c) {
        return std::isalnum(c) != 0 || c == '-' || c == '.' || c == '_' || c == '@';
    });
}

CustomerProducts::CustomerProducts(CustomerProductsConfig config, std::vector<std::string> bases)
    : config_(std::move(config)), bases_(std::move(bases)) {}

void CustomerProducts::remember(const std::string& supi, const CustomerProfile& profile) {
    const std::lock_guard lock(mutex_);
    if (remembered_.size() >= kMaxRemembered && !remembered_.contains(supi)) {
        remembered_.clear(); // bounded; the next requests fetch again
    }
    remembered_[supi] = Entry{profile, std::chrono::steady_clock::now()};
}

std::optional<CustomerProfile>
CustomerProducts::find(sbi_core::http2::Client& client, const std::string& supi, bool ask_again) {
    const CustomerProfile unknown{.offering_ids = config_.default_offering_ids};
    if (!is_safe_supi(supi)) {
        return unknown;
    }
    std::optional<CustomerProfile> last;
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = remembered_.find(supi); it != remembered_.end()) {
            if (!ask_again &&
                std::chrono::steady_clock::now() - it->second.fetched < config_.cache_seconds) {
                return it->second.profile;
            }
            last = it->second.profile;
        }
    }

    static std::atomic<std::size_t> next{0};
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = bases_[next.fetch_add(1, std::memory_order_relaxed) % bases_.size()] +
              "/bss-api/subscriberManagement/v1/subscriber/by-supi/" + supi;
    const auto resp = client.send(req);
    if (resp.has_value() && resp->status == 404) {
        const std::lock_guard lock(mutex_);
        remembered_.erase(supi);
        return unknown;
    }
    if (resp.has_value() && resp->status == 200) {
        try {
            const auto profile =
                customer_profile_from(json::parse(resp->body), config_.default_offering_ids);
            remember(supi, profile);
            return profile;
        } catch (const json::exception& e) {
            spdlog::warn("chf: malformed Subscriber for {}: {}", supi, e.what());
        }
    }
    spdlog::warn("chf: subscriber-management gave no usable answer for {}: {}",
                 supi,
                 last.has_value() ? "using the products last known"
                                  : "products unknown, granting nothing");
    return last;
}

} // namespace chf
