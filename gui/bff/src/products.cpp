#include "products.hpp"

#include <algorithm>
#include <array>
#include <set>

#include "config_mgmt.hpp"
#include "product_schema.hpp"

namespace oam_gui_bff {

using nlohmann::json;

namespace {

// Rules that a product and a characteristic write in the same way.
constexpr std::array kSame{"included",
                           "cheapest",
                           "freeBelowSeconds",
                           "personSharePercent",
                           "share",
                           "unitsPerGrant",
                           "unitPooling",
                           "validityTime",
                           "quotaHoldingTime",
                           "volumeQuotaThreshold",
                           "timeQuotaThreshold",
                           "unitQuotaThreshold"};
constexpr std::array kConditions{"chargedWhile", "chargedIf", "refuseIf"};

// {"test": "atLeast", "value": 5} -> {"min": 5}: the tests of nfs/chf/src/charging_condition.cpp.
json required_of(const json& condition) {
    const auto test = condition.at("test").get<std::string>();
    const auto value = condition.value("value", json());
    if (test == "isNot") {
        return {{"not", value}};
    }
    if (test == "atLeast") {
        return {{"min", value}};
    }
    if (test == "atMost") {
        return {{"max", value}};
    }
    if (test == "between") {
        return {{"min", value.at(0)}, {"max", value.at(1)}};
    }
    if (test == "startsWith") {
        return {{"prefix", value}};
    }
    if (test == "isThere" || test == "isMissing") {
        return {{"exists", test == "isThere"}};
    }
    return value;
}

json condition_of(const json& required) {
    const auto only = [&required](const char* name) {
        return required.is_object() && required.size() == 1 && required.contains(name);
    };
    if (only("not")) {
        return {{"test", "isNot"}, {"value", required.at("not")}};
    }
    if (only("min")) {
        return {{"test", "atLeast"}, {"value", required.at("min")}};
    }
    if (only("max")) {
        return {{"test", "atMost"}, {"value", required.at("max")}};
    }
    if (only("prefix")) {
        return {{"test", "startsWith"}, {"value", required.at("prefix")}};
    }
    if (only("exists") && required.at("exists").is_boolean()) {
        return {{"test", required.at("exists") == true ? "isThere" : "isMissing"}};
    }
    if (required.is_object() && required.size() == 2 && required.contains("min") &&
        required.contains("max")) {
        return {{"test", "between"}, {"value", {required.at("min"), required.at("max")}}};
    }
    return {{"test", "is"}, {"value", required}};
}

void check_condition(const json& condition, const std::string& at, std::vector<std::string>& out) {
    const auto test = condition.at("test").get<std::string>();
    const auto value = condition.value("value", json());
    const bool needs_none = test == "isThere" || test == "isMissing";
    if (needs_none != value.is_null()) {
        out.push_back(at + (needs_none ? ".value: this test has none" : ".value: required"));
    } else if ((test == "atLeast" || test == "atMost") && !value.is_number()) {
        out.push_back(at + ".value: must be a number");
    } else if (test == "startsWith" && !value.is_string()) {
        out.push_back(at + ".value: must be a text");
    } else if (test == "between" &&
               (!value.is_array() || value.size() != 2 || !value[0].is_number() ||
                !value[1].is_number() || value[0] > value[1])) {
        out.push_back(at + ".value: must be two numbers, the lower one first");
    }
}

std::string kind_of(const std::string& unit) {
    return unit == "GB" || unit == "MB" ? "data" : unit == "UNIT" ? "units" : "time";
}

json characteristic(const std::string& name, json value) {
    return {{"id", name},
            {"name", name},
            {"productSpecCharacteristicValue", json::array({{{"value", std::move(value)}}})}};
}

} // namespace

const json& product_schema() {
    static const json schema = json::parse(kProductSchema);
    return schema;
}

std::vector<std::string> check_product(const json& product) {
    auto out = NfConfigManager::validate(product_schema(), product);
    if (!out.empty()) {
        return out; // what follows relies on the form
    }
    std::set<std::string> stops, pays;
    for (std::size_t i = 0; i < product.at("prices").size(); ++i) {
        const auto& price = product.at("prices")[i];
        const auto at = "prices[" + std::to_string(i) + "]";
        std::set<std::string> parameters;
        const auto conditions = price.value("when", json::array());
        for (std::size_t n = 0; n < conditions.size(); ++n) {
            const auto where = at + ".when[" + std::to_string(n) + "]";
            check_condition(conditions[n], where, out);
            if (!parameters.insert(conditions[n].at("parameter").get<std::string>()).second) {
                out.push_back(where + ".parameter: is used twice");
            }
        }
        for (const auto* rule : kConditions) {
            if (price.contains(rule)) {
                check_condition(price.at(rule), at + "." + rule, out);
            }
        }
        if (price.contains("chargedWhile") && price.contains("chargedIf")) {
            out.push_back(at + ": either chargedWhile or chargedIf");
        }
        if (price.contains("share") && price.contains("personSharePercent")) {
            out.push_back(at + ": either share or personSharePercent");
        }
        const auto kind = kind_of(price.at("unit").get<std::string>());
        if (price.contains("unitsPerGrant") && kind != "time") {
            out.push_back(at + ".unitsPerGrant: only for a price by time");
        }
        if (price.contains("included")) {
            const auto& included = price.at("included");
            if (kind_of(included.at("unit").get<std::string>()) != kind) {
                out.push_back(at + ".included.unit: must be of the same kind as the price");
            }
            if (price.contains("unitPooling")) {
                out.push_back(at + ": either included or unitPooling");
            }
            if (!product.contains("term")) {
                out.push_back(at + ".included: the product needs a term, when the amount ends");
            }
        }
    }
    return out;
}

std::vector<json> product_prices(const json& product) {
    std::vector<json> out;
    const auto name = product.at("name").get<std::string>() + ": ";
    const auto currency = product.value("currency", "EUR");
    for (const auto& price : product.at("prices")) {
        const auto& services = price.at("services");
        json rules = json::array(
            {characteristic("ratingGroup", services.size() == 1 ? services[0] : services)});
        if (price.contains("when") && !price.at("when").empty()) {
            json scope = json::object();
            for (const auto& one : price.at("when")) {
                scope[one.at("parameter").get<std::string>()] = required_of(one);
            }
            rules.push_back(characteristic("chargingScope", std::move(scope)));
        }
        for (const auto* rule : kConditions) {
            if (!price.contains(rule)) {
                continue;
            }
            const auto& one = price.at(rule);
            json value{{"fact", one.at("fact")}, {one.at("test"), one.value("value", json())}};
            for (const auto* more : {"otherwisePercent", "message"}) {
                if (one.contains(more)) {
                    value[more] = one.at(more);
                }
            }
            rules.push_back(characteristic(rule, std::move(value)));
        }
        for (const auto* rule : kSame) {
            if (price.contains(rule)) {
                rules.push_back(characteristic(rule, price.at(rule)));
            }
        }
        out.push_back(
            {{"name", name + price.at("name").get<std::string>()},
             {"priceType", "usage"},
             {"lifecycleStatus", "Active"},
             {"unitOfMeasure", {{"amount", price.at("amount")}, {"units", price.at("unit")}}},
             {"price", {{"unit", currency}, {"value", price.at("price")}}},
             {"prodSpecCharValueUse", std::move(rules)}});
    }
    if (product.contains("term")) {
        out.push_back({{"name", name + "once"},
                       {"priceType", "oneTime"},
                       {"lifecycleStatus", "Active"},
                       {"price", {{"unit", currency}, {"value", product.at("term").at("price")}}}});
    }
    return out;
}

json product_offering(const json& product, const std::vector<std::string>& price_ids) {
    json prices = json::array();
    for (const auto& id : price_ids) {
        prices.push_back({{"id", id}});
    }
    json out{{"name", product.at("name")},
             {"lifecycleStatus", "Active"},
             {"isSellable", product.value("sellable", true)},
             {"productOfferingPrice", std::move(prices)}};
    if (product.contains("description")) {
        out["description"] = product.at("description");
    }
    if (product.contains("segment")) {
        out["marketSegment"] = json::array({{{"id", product.at("segment")}}});
    }
    if (product.contains("speedProfile")) {
        out["serviceCandidate"] = {{"id", product.at("speedProfile")}};
    }
    if (product.contains("term")) {
        const auto& term = product.at("term");
        out["productOfferingTerm"] = json::array(
            {{{"name", "duration"},
              {"duration", {{"amount", term.at("amount")}, {"units", term.at("unit")}}}}});
    }
    return out;
}

json product_of(const json& offering, const json& prices) {
    json product{
        {"name", offering.value("name", "")},
        {"sellable",
         offering.value("isSellable", false) && offering.value("lifecycleStatus", "") == "Active"},
        {"prices", json::array()}};
    std::set<std::string> not_shown;
    if (offering.contains("description")) {
        product["description"] = offering.at("description");
    }
    const auto first = [&offering](const char* list) {
        const auto it = offering.find(list);
        return it != offering.end() && it->is_array() && !it->empty() ? it->front()
                                                                      : json::object();
    };
    if (const auto segment = first("marketSegment"); segment.contains("id")) {
        product["segment"] = segment.at("id");
    }
    if (offering.contains("serviceCandidate")) {
        product["speedProfile"] = offering.at("serviceCandidate").value("id", "");
    }
    if (const auto term = first("productOfferingTerm"); term.contains("duration")) {
        product["term"] = {{"amount", term.at("duration").value("amount", 0)},
                           {"unit", term.at("duration").value("units", "")},
                           {"price", 0}};
    }
    for (const auto& ref : offering.value("productOfferingPrice", json::array())) {
        const auto found = std::ranges::find_if(prices, [&ref](const json& one) {
            return one.value("id", "") == ref.value("id", "-");
        });
        if (found == prices.end()) {
            not_shown.insert("a price that is not in the catalogue");
            continue;
        }
        const auto money = found->value("price", json::object());
        if (money.contains("unit")) {
            product["currency"] = money.at("unit");
        }
        if (found->value("priceType", "") == "oneTime") {
            if (product.contains("term")) {
                product["term"]["price"] = money.value("value", json(0));
            } else {
                not_shown.insert("a price that is paid once, without a term");
            }
            continue;
        }
        const auto measure = found->value("unitOfMeasure", json::object());
        auto name = found->value("name", "");
        if (const auto own = product.at("name").get<std::string>() + ": "; name.starts_with(own)) {
            name.erase(0, own.size());
        }
        json price{{"name", name},
                   {"services", json::array()},
                   {"amount", measure.value("amount", json(0))},
                   {"unit", measure.value("units", "")},
                   {"price", money.value("value", json(0))}};
        for (const auto& rule : found->value("prodSpecCharValueUse", json::array())) {
            const auto kind = rule.value("name", "");
            const auto values = rule.value("productSpecCharacteristicValue", json::array());
            const auto value = values.empty() ? json() : values[0].value("value", json());
            if (kind == "ratingGroup") {
                price["services"] = value.is_array() ? value : json::array({value});
            } else if (kind == "chargingScope" && value.is_object()) {
                price["when"] = json::array();
                for (const auto& [parameter, required] : value.items()) {
                    auto one = condition_of(required);
                    one["parameter"] = parameter;
                    price["when"].push_back(std::move(one));
                }
            } else if (std::ranges::find(kConditions, kind) != kConditions.end() &&
                       value.is_object()) {
                const auto test = value.contains("isNot") ? "isNot" : "is";
                json one{{"fact", value.value("fact", "")},
                         {"test", test},
                         {"value", value.value(test, json())}};
                for (const auto* more : {"otherwisePercent", "message"}) {
                    if (value.contains(more)) {
                        one[more] = value.at(more);
                    }
                }
                price[kind] = std::move(one);
            } else if (std::ranges::find(kSame, kind) != kSame.end()) {
                price[kind] = value;
            } else {
                not_shown.insert(kind);
            }
        }
        product["prices"].push_back(std::move(price));
    }
    if (!not_shown.empty()) {
        product["notShown"] = not_shown;
    }
    return product;
}

} // namespace oam_gui_bff
