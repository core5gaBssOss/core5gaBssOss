// ADR-1006: what a bought product includes, shared with members, and what is left of it.

#include "sbi_core/uri.hpp"

#include <map>
#include <regex>
#include <set>

#include "bss_sid/included_amount.hpp"
#include "provisioning_store.hpp"

namespace provisioning {

using nlohmann::json;

std::string check_sharing(const json& request) {
    static const std::regex kImsiSupi("^imsi-[0-9]{5,15}$");
    if (const auto it = request.find("renew"); it != request.end() && !it->is_boolean()) {
        return "renew must be true or false";
    }
    const auto members = request.find("members");
    if (members != request.end()) {
        std::set<std::string> all;
        if (!members->is_array() || members->empty() || members->size() > 1000) {
            return "members must be 1 to 1000 SUPIs";
        }
        for (const auto& one : *members) {
            if (!one.is_string() || !std::regex_match(one.get<std::string>(), kImsiSupi) ||
                one == request.value("supi", json()) ||
                !all.insert(one.get<std::string>()).second) {
                return "members must be other SUPIs, each once";
            }
        }
    }
    if (const auto limits = request.find("memberLimits"); limits != request.end()) {
        if (members == request.end() || !limits->is_object() || limits->empty()) {
            return "memberLimits needs members and is an object";
        }
        for (const auto& [name, limit] : limits->items()) {
            auto as_amount = limit;
            if (as_amount.is_object()) {
                as_amount["name"] = name;
            }
            if (!as_amount.is_object() || as_amount.contains("then") ||
                !bss_sid::parse_included_amount(as_amount).has_value()) {
                return "each of memberLimits is {\"amount\", \"unit\"} under the name of an "
                       "included amount";
            }
        }
    }
    return {};
}

json ProvisioningStore::included(const std::string& supi) {
    json out = json::array();
    const auto products = owners_.customers.ask(
        "GET",
        "/customer/sub-" +
            sbi_core::uri::encode_path_segment(supi.size() > 5 ? supi.substr(5) : supi) +
            "/purchases");
    json purchases = json::array();
    for (const auto& product : products.body) {
        purchases.push_back(product.at("purchase"));
    }
    if (purchases.empty()) {
        return out;
    }
    const auto amounts =
        owners_.balances.ask("POST", "/included", {{"purchases", purchases}, {"party", supi}});
    for (const auto& product : products.body) { // the next to end first
        std::string name;                       // the amounts are worth showing without it
        try {
            if (const auto known =
                    catalog_.product_or_last_known(product.at("offering").get<std::string>())) {
                name = known->name;
            }
        } catch (const Unavailable&) {
        }
        for (const auto& amount : amounts.body) {
            if (amount.at("purchase") != product.at("purchase")) {
                continue;
            }
            json one = amount;
            one.erase("purchase");
            one["productOfferingId"] = product.at("offering");
            one["product"] = name;
            one["until"] = product.at("end");
            out.push_back(std::move(one));
        }
    }
    return out;
}

} // namespace provisioning
