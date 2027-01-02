#include "product_catalog.hpp"

#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>

namespace provisioning {

using nlohmann::json;

namespace {

constexpr std::size_t kMostKnown = 10'000;
constexpr std::chrono::seconds kTimeout{3};

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

// The catalogue's JSON carries numbers, so a price is read as the shortest decimal that gives the
// same number. A sum is rounded to 10 places, far below the smallest unit of money.
std::string decimal(const std::vector<double>& values) {
    std::string out;
    if (values.size() == 1) {
        out = json(values.front()).dump();
    } else {
        double sum = 0;
        for (const auto value : values) {
            sum += value;
        }
        char text[64];
        std::snprintf(text, sizeof text, "%.10f", sum);
        out = text;
    }
    if (out.find('.') != std::string::npos && out.find('e') == std::string::npos) {
        out.erase(out.find_last_not_of('0') + 1);
        if (out.back() == '.') {
            out.pop_back();
        }
    }
    return out;
}

} // namespace

ProductCatalog::Product read_product(const bss_sid::ProductOffering& offering,
                                     const std::vector<bss_sid::ProductOfferingPrice>& prices) {
    static const std::map<std::string, std::string> kUnits{{"minute", "minutes"},
                                                           {"minutes", "minutes"},
                                                           {"hour", "hours"},
                                                           {"hours", "hours"},
                                                           {"day", "days"},
                                                           {"days", "days"},
                                                           {"week", "weeks"},
                                                           {"weeks", "weeks"}};
    ProductCatalog::Product out;
    out.name = offering.name.value_or("");
    if (offering.serviceCandidate.has_value()) {
        out.service_candidate = offering.serviceCandidate->id;
    }

    std::vector<double> once;
    std::set<std::string> currencies;
    for (const auto& price : prices) {
        if (lower(price.priceType.value_or("")) == "onetime" && price.price.has_value()) {
            if (price.price->value.has_value()) {
                once.push_back(*price.price->value);
            }
            if (price.price->unit.has_value()) {
                currencies.insert(*price.price->unit);
            }
        }
        for (const auto& use : price.prodSpecCharValueUse) {
            if (use.name != "included") {
                continue;
            }
            for (const auto& value : use.productSpecCharacteristicValue) {
                const auto one = bss_sid::parse_included_amount(value.value.value_or(json()));
                if (!one.has_value()) {
                    out.included_error = "an included amount of the product is not understood";
                    continue;
                }
                const auto [known, added] = out.included.emplace(one->name, *one);
                if (!added &&
                    (known->second.amount != one->amount || known->second.kind != one->kind)) {
                    out.included_error =
                        "the prices of the product do not agree about " + one->name;
                }
            }
        }
    }

    // One term, one currency.
    if (offering.lifecycleStatus == "Active" && offering.isSellable.value_or(false) &&
        offering.productOfferingTerm.size() == 1 && currencies.size() <= 1 &&
        offering.productOfferingTerm.front().duration.has_value()) {
        const auto& duration = *offering.productOfferingTerm.front().duration;
        const auto unit = kUnits.find(lower(duration.units.value_or("")));
        if (unit != kUnits.end() && duration.amount.value_or(0) > 0) {
            out.timed = ProductCatalog::Timed{.price = decimal(once),
                                              .unit = currencies.empty() ? "" : *currencies.begin(),
                                              .amount = *duration.amount,
                                              .duration = unit->second};
        }
    }
    return out;
}

ProductCatalog::ProductCatalog(Send send, std::string base_url, std::chrono::seconds keep)
    : send_(std::move(send)), root_(std::move(base_url) + "/tmf-api/productCatalogManagement/v4/"),
      keep_(keep) {}

std::optional<json> ProductCatalog::get(const std::string& collection, const std::string& id) {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = root_ + collection + "/" + sbi_core::uri::encode_path_segment(id);
    req.headers.emplace("accept", "application/json");
    req.timeout = kTimeout;
    const auto resp = send_(req);
    if (!resp.has_value()) {
        throw Unavailable("the product catalogue does not answer: " + resp.error());
    }
    if (resp->status == 404) {
        return std::nullopt;
    }
    auto body = json::parse(resp->body, nullptr, false);
    if (resp->status != 200 || !body.is_object()) {
        throw Unavailable("the product catalogue gave no usable answer, status " +
                          std::to_string(resp->status));
    }
    return body;
}

std::shared_ptr<const ProductCatalog::Product> ProductCatalog::ask(const std::string& offering) {
    const auto found = get("productOffering", offering);
    if (!found.has_value()) {
        return nullptr;
    }
    try {
        const auto parsed = found->get<bss_sid::ProductOffering>();
        std::vector<bss_sid::ProductOfferingPrice> prices;
        for (const auto& ref : parsed.productOfferingPrice) {
            const auto price = get("productOfferingPrice", ref.id);
            if (!price.has_value()) { // removed in between, or a product without its price
                throw Unavailable("the product catalogue has no price " + ref.id + " of " +
                                  offering);
            }
            prices.push_back(price->get<bss_sid::ProductOfferingPrice>());
        }
        return std::make_shared<const Product>(read_product(parsed, prices));
    } catch (const json::exception&) {
        throw Unavailable("the product catalogue's answer about " + offering +
                          " is not understood");
    }
}

std::shared_ptr<const ProductCatalog::Product>
ProductCatalog::product(const std::string& offering) {
    if (offering.empty()) {
        return nullptr; // the path would name the whole collection
    }
    {
        const std::lock_guard lock(mutex_);
        const auto now = Clock::now();
        if (const auto it = known_.find(offering);
            it != known_.end() && now < it->second.asked + keep_) {
            return it->second.product;
        }
        if (now < silent_until_) {
            throw Unavailable("the product catalogue does not answer");
        }
    }
    const auto asked = Clock::now(); // what it says may be as old as the question
    try {
        auto answer = ask(offering);
        const std::lock_guard lock(mutex_);
        if (answer == nullptr) {
            known_.erase(offering);
        } else {
            if (known_.size() >= kMostKnown) {
                known_.clear();
            }
            known_[offering] = {.product = answer, .asked = asked};
        }
        return answer;
    } catch (const Unavailable& e) {
        spdlog::warn("provisioning: {}", e.what());
        // Everyone who asks at the same time need not wait for it one after the other.
        const std::lock_guard lock(mutex_);
        silent_until_ = Clock::now() + std::min(keep_, std::chrono::seconds(1));
        throw;
    }
}

std::shared_ptr<const ProductCatalog::Product>
ProductCatalog::product_or_last_known(const std::string& offering) {
    try {
        return product(offering);
    } catch (const Unavailable&) {
        const std::lock_guard lock(mutex_);
        if (const auto it = known_.find(offering); it != known_.end()) {
            return it->second.product;
        }
        throw;
    }
}

} // namespace provisioning
