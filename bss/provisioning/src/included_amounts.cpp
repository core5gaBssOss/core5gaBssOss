// ADR-1006: what a bought product includes. Each amount becomes a balance of its own, in octets,
// seconds or units, for as long as the product lasts; the CHF takes from it before it charges.

#include <spdlog/spdlog.h>

#include <map>
#include <pqxx/pqxx>
#include <regex>
#include <set>

#include "bss_sid/included_amount.hpp"
#include "provisioning_store.hpp"

namespace provisioning {

using nlohmann::json;

namespace {

// The amounts of an offering by their name. Throws when two prices do not agree about one.
std::map<std::string, bss_sid::IncludedAmount> amounts_of(pqxx::work& t,
                                                          const std::string& offering) {
    std::map<std::string, bss_sid::IncludedAmount> out;
    for (const auto& row :
         t.exec("SELECT v.value::text FROM product_catalog.offering_price_ref f JOIN "
                "product_catalog.prod_spec_char_value_use u ON u.price_id = f.price_id JOIN "
                "product_catalog.char_value_specification v ON v.char_value_use_id = u.id WHERE "
                "f.offering_id = $1 AND u.name = 'included'",
                pqxx::params{offering})) {
        const auto one = bss_sid::parse_included_amount(
            json::parse(row[0].as<std::string>("null"), nullptr, false));
        if (!one.has_value()) {
            throw std::runtime_error("an included amount of the product is not understood");
        }
        const auto [known, added] = out.emplace(one->name, *one);
        if (!added && (known->second.amount != one->amount || known->second.kind != one->kind)) {
            throw std::runtime_error("the prices of the product do not agree about " + one->name);
        }
    }
    return out;
}

} // namespace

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

void add_included(pqxx::work& t,
                  const std::string& purchase,
                  const std::string& offering,
                  const json& sharing) {
    const auto amounts = amounts_of(t, offering);
    const auto members = sharing.value("members", json::array());
    const auto limits = sharing.value("memberLimits", json::object());
    if (amounts.empty()) {
        if (!members.empty()) {
            throw std::runtime_error("the product includes nothing that members could share");
        }
        return;
    }
    for (const auto& [name, limit] : limits.items()) {
        auto as_amount = limit;
        as_amount["name"] = name;
        const auto parsed = bss_sid::parse_included_amount(as_amount);
        const auto known = amounts.find(name);
        if (!parsed.has_value() || known == amounts.end() || known->second.kind != parsed->kind) {
            throw std::runtime_error("the product includes no " + name + " in this unit");
        }
    }
    for (const auto& [name, amount] : amounts) {
        const auto bucket = bss_sid::included_bucket_id(purchase, name);
        const std::string unit = bss_sid::unit_of(amount.kind);
        t.exec("INSERT INTO balance_mgmt.bucket (id, name, description, usage_type, "
               "remaining_value_unit, remaining_value_amount, reserved_value_unit, "
               "reserved_value_amount, status, valid_for_start, valid_for_end) SELECT $1, $2, "
               "'included in ' || p.id || ' of ' || $5::text, 'included', $3, $4::numeric, $3, 0, "
               "'active', p.start_date, p.end_date FROM subscriber_mgmt.product_subscription p "
               "WHERE p.id = $6",
               pqxx::params{bucket, name, unit, amount.amount, offering, purchase});
        if (const auto limit = limits.find(name); limit != limits.end()) {
            auto as_amount = *limit;
            as_amount["name"] = name;
            t.exec("INSERT INTO balance_mgmt.spending_limit (bucket_id, party_id, amount, period) "
                   "SELECT $1, jsonb_array_elements_text($2::jsonb), $3::numeric, 'none'",
                   pqxx::params{
                       bucket, members.dump(), bss_sid::parse_included_amount(as_amount)->amount});
        }
    }
    if (members.empty()) {
        return;
    }
    // The members have the product too, for nothing: their use takes from the buyer's amounts.
    const auto added =
        t.exec("INSERT INTO subscriber_mgmt.product_subscription (id, subscriber_id, account_id, "
               "product_offering_id, status, start_date, end_date, characteristics) SELECT p.id || "
               "'-' || s.id, s.id, s.account_id, p.product_offering_id, 'active', p.start_date, "
               "p.end_date, jsonb_build_object('includedOf', p.id) FROM "
               "subscriber_mgmt.product_subscription p, subscriber_mgmt.subscriber s WHERE p.id = "
               "$1 AND s.status = 'active' AND s.id IN (SELECT 'sub-' || substr(m, 6) FROM "
               "jsonb_array_elements_text($2::jsonb) m)",
               pqxx::params{purchase, members.dump()})
            .affected_rows();
    if (static_cast<std::size_t>(added) != members.size()) {
        throw std::runtime_error("one of the members is no active customer");
    }
}

json ProvisioningStore::included(const std::string& supi) {
    auto lease = charging_->acquire();
    pqxx::nontransaction n(lease.conn());
    json out = json::array();
    for (const auto& row :
         n.exec("SELECT p.product_offering_id, coalesce(o.name, ''), b.name, "
                "b.remaining_value_unit, b.remaining_value_amount::float8, "
                "b.reserved_value_amount::float8, to_char(p.end_date AT TIME ZONE 'UTC', "
                "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), (l.amount - l.used)::float8 FROM "
                "subscriber_mgmt.product_subscription p JOIN balance_mgmt.bucket b ON b.id LIKE "
                "'inc-' || (p.characteristics->>'includedOf') || '-%' AND b.id = 'inc-' || "
                "(p.characteristics->>'includedOf') || '-' || b.name LEFT JOIN "
                "product_catalog.product_offering o ON o.id = p.product_offering_id LEFT JOIN "
                "balance_mgmt.spending_limit l ON l.bucket_id = b.id AND l.party_id = $1 WHERE "
                "p.subscriber_id = 'sub-' || substr($1, 6) AND p.status = 'active' AND p.end_date "
                "> now() ORDER BY p.end_date, b.name",
                pqxx::params{supi})) {
        json one{{"productOfferingId", row[0].as<std::string>()},
                 {"product", row[1].as<std::string>()},
                 {"name", row[2].as<std::string>()},
                 {"unit", row[3].as<std::string>()},
                 {"left", row[4].as<double>()},
                 {"held", row[5].as<double>()},
                 {"until", row[6].as<std::string>()}};
        if (!row[7].is_null()) {
            one["leftForThisMember"] = std::max(0.0, row[7].as<double>());
        }
        out.push_back(std::move(one));
    }
    return out;
}

} // namespace provisioning
