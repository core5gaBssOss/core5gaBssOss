#include "customer_products.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uri.hpp"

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
        const auto id = product.at("productOfferingId").get<std::string>();
        profile.offering_ids.push_back(id);
        if (const auto end = product.find("endDate"); end != product.end()) {
            const auto at = sbi_core::parse_rfc3339_to_time_t(end->get<std::string>());
            if (!at.has_value()) { // not without an end: it would be free for ever
                profile.offering_ids.pop_back();
                spdlog::warn("chf: a product of the customer has an unusable endDate");
                continue;
            }
            if (const auto of = product.value("includedOf", std::string()); is_safe_supi(of)) {
                profile.purchases[id].push_back(of);
            }
            if (auto& known = profile.ends[id]; *at > known) {
                known = *at; // bought twice
            }
        }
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

CustomerProfile without_ended(CustomerProfile profile, std::time_t now) {
    std::erase_if(profile.offering_ids, [&](const std::string& id) {
        const auto end = profile.ends.find(id);
        return end != profile.ends.end() && end->second <= now;
    });
    return profile;
}

const std::string& CustomerProducts::next_base() {
    static std::atomic<std::size_t> next{0};
    return bases_[next.fetch_add(1, std::memory_order_relaxed) % bases_.size()];
}

CustomerProducts::CustomerProducts(CustomerProductsConfig config, std::vector<std::string> bases)
    : config_(std::make_shared<const CustomerProductsConfig>(std::move(config))),
      bases_(std::move(bases)) {}

void CustomerProducts::take(CustomerProductsConfig config) {
    const std::lock_guard lock(mutex_);
    config_.store(std::make_shared<const CustomerProductsConfig>(std::move(config)));
    remembered_.clear(); // they have the default offerings of before in them
}

void CustomerProducts::remember(const std::shared_ptr<const CustomerProductsConfig>& under,
                                const std::string& supi,
                                const CustomerProfile& profile) {
    const std::lock_guard lock(mutex_);
    if (under != config_.load()) {
        return; // asked for before the settings changed
    }
    if (remembered_.size() >= kMaxRemembered && !remembered_.contains(supi)) {
        remembered_.clear(); // bounded; the next requests fetch again
    }
    remembered_[supi] = Entry{profile, std::chrono::steady_clock::now()};
}

std::optional<CustomerProfile>
CustomerProducts::find(sbi_core::http2::Client& client, const std::string& supi, bool ask_again) {
    const auto config = config_.load();
    const CustomerProfile unknown{.offering_ids = config->default_offering_ids};
    if (!is_safe_supi(supi)) {
        return unknown;
    }
    std::optional<CustomerProfile> last;
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = remembered_.find(supi); it != remembered_.end()) {
            if (!ask_again &&
                std::chrono::steady_clock::now() - it->second.fetched < config->cache_seconds) {
                return without_ended(it->second.profile, std::time(nullptr));
            }
            last = it->second.profile;
        }
    }

    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = next_base() + "/bss-api/subscriberManagement/v1/subscriber/by-supi/" + supi;
    const auto resp = client.send(req);
    if (resp.has_value() && resp->status == 404) {
        const std::lock_guard lock(mutex_);
        remembered_.erase(supi);
        return unknown;
    }
    if (resp.has_value() && resp->status == 200) {
        try {
            const auto profile =
                customer_profile_from(json::parse(resp->body), config->default_offering_ids);
            remember(config, supi, profile);
            return without_ended(profile, std::time(nullptr));
        } catch (const json::exception& e) {
            spdlog::warn("chf: malformed Subscriber for {}: {}", supi, e.what());
        }
    }
    spdlog::warn("chf: subscriber-management gave no usable answer for {} ({}): {}",
                 supi,
                 resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error(),
                 last.has_value() ? "using the products last known"
                                  : "products unknown, granting nothing");
    return last.has_value() ? std::optional(without_ended(*last, std::time(nullptr))) : last;
}

std::optional<std::vector<ProductCharge>> CustomerProducts::charges(sbi_core::http2::Client& client,
                                                                    const std::string& supi,
                                                                    const std::string& from,
                                                                    const std::string& to) {
    if (!supi.empty() && !is_safe_supi(supi)) {
        return std::vector<ProductCharge>{};
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = next_base() + "/bss-api/subscriberManagement/v1/productCharge?from=" +
              sbi_core::uri::encode_query_value(from) +
              "&to=" + sbi_core::uri::encode_query_value(to) +
              (supi.empty() ? "" : "&supi=" + supi);
    const auto resp = client.send(req);
    if (!resp.has_value() || resp->status != 200) {
        spdlog::warn("chf: subscriber-management does not say which products were bought");
        return std::nullopt;
    }
    try {
        std::vector<ProductCharge> out;
        for (const auto& one : json::parse(resp->body)) {
            const auto& price = one.at("oneTimePrice");
            out.push_back({.id = one.at("id").get<std::string>(),
                           .supi = one.at("supi").get<std::string>(),
                           .offering_id = one.at("productOfferingId").get<std::string>(),
                           .name = one.at("name").get<std::string>(),
                           .date = one.at("date").get<std::string>(),
                           .price = price.at("value").get<double>(),
                           .unit = price.at("unit").get<std::string>()});
        }
        return out;
    } catch (const json::exception& e) {
        spdlog::warn("chf: malformed productCharge answer: {}", e.what());
        return std::nullopt;
    }
}

} // namespace chf
