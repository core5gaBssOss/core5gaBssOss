// ADR-0987: the limits of a company's departments and employees on its shared balance. The balance
// management enforces them, in the transaction that holds the money.

#include <pqxx/pqxx>
#include <regex>
#include <set>

#include "provisioning_store.hpp"

namespace provisioning {

using nlohmann::json;

namespace {

ProvisionResult answer(const char* status, std::string why = {}) {
    ProvisionResult r;
    r.status = status;
    if (!why.empty()) {
        r.error = std::move(why);
    }
    return r;
}

bool is_supi(const std::string& party) {
    static const std::regex kImsiSupi("^imsi-[0-9]{5,15}$");
    return std::regex_match(party, kImsiSupi);
}

} // namespace

ProvisionResult ProvisioningStore::set_company_limit(const json& request) {
    static const std::regex kName("^[A-Za-z0-9._-]{1,128}$");
    static const std::set<std::string> kKnown{"company", "party", "department", "amount", "period"};
    std::string company, party, department, period = "month";
    std::optional<std::string> amount;
    for (const auto& [key, value] : request.items()) {
        if (!kKnown.contains(key)) {
            return answer("rejected", "there is no member " + key);
        }
        if (key == "amount") {
            if (!value.is_number() || value.get<double>() < 0.0 || value.get<double>() > 1e12) {
                return answer("rejected", "amount must be a number from 0 to 1e12");
            }
            amount = value.dump();
            continue;
        }
        if (!value.is_string()) {
            return answer("rejected", key + " must be a string");
        }
        (key == "company"      ? company
         : key == "party"      ? party
         : key == "department" ? department
                               : period) = value.get<std::string>();
    }
    if (!std::regex_match(company, kName) || !std::regex_match(party, kName)) {
        return answer("rejected", "company and party are required, 1..128 of A-Z a-z 0-9 . _ -");
    }
    if (!is_supi(party) && !department.empty()) {
        return answer("rejected", "only an employee (imsi-<5..15 digits>) is in a department");
    }
    if (is_supi(department) || (!department.empty() && !std::regex_match(department, kName))) {
        return answer("rejected", "department must be the name of a department");
    }
    if (period != "month" && period != "day" && period != "none") {
        return answer("rejected", "period must be month, day or none");
    }

    auto lease = charging_->acquire();
    pqxx::work t(lease.conn());
    // The reservations of this balance wait, so that none sees half of the change.
    if (t.exec("SELECT 1 FROM balance_mgmt.bucket WHERE id = $1 AND is_shared FOR UPDATE",
               pqxx::params{company})
            .empty()) {
        return answer("notFound", "no shared balance " + company);
    }
    const auto parent = department.empty() ? std::nullopt : std::optional(department);
    if (parent.has_value() && t.exec("SELECT 1 FROM balance_mgmt.spending_limit WHERE bucket_id = "
                                     "$1 AND party_id = $2",
                                     pqxx::params{company, *parent})
                                  .empty()) {
        return answer("rejected", "the company has no department " + department);
    }
    // What is used stays; a new period starts it again.
    t.exec("INSERT INTO balance_mgmt.spending_limit (bucket_id, party_id, parent_id, amount, "
           "period) VALUES ($1, $2, $3, $4::numeric, $5) ON CONFLICT (bucket_id, party_id) DO "
           "UPDATE SET parent_id = EXCLUDED.parent_id, amount = EXCLUDED.amount, period = "
           "EXCLUDED.period, used = CASE WHEN spending_limit.period = EXCLUDED.period THEN "
           "spending_limit.used ELSE 0 END, period_start = CASE WHEN spending_limit.period = "
           "EXCLUDED.period THEN spending_limit.period_start ELSE now() END",
           pqxx::params{company, party, parent, amount, period});
    if (is_supi(party)) {
        t.exec("INSERT INTO balance_mgmt.bucket_related_party (bucket_id, party_id, role, ordinal) "
               "SELECT $1, $2, 'user', (SELECT coalesce(max(ordinal), -1) + 1 FROM "
               "balance_mgmt.bucket_related_party WHERE bucket_id = $1) WHERE NOT EXISTS (SELECT 1 "
               "FROM balance_mgmt.bucket_related_party WHERE bucket_id = $1 AND party_id = $2)",
               pqxx::params{company, party});
    }
    t.commit();
    return answer("completed");
}

std::optional<json> ProvisioningStore::company_limits(const std::string& company) {
    auto lease = charging_->acquire();
    pqxx::nontransaction n(lease.conn());
    const auto balance =
        n.exec("SELECT remaining_value_amount::float8, coalesce(reserved_value_amount, 0)::float8, "
               "remaining_value_unit FROM balance_mgmt.bucket WHERE id = $1 AND is_shared",
               pqxx::params{company});
    if (balance.empty()) {
        return std::nullopt;
    }
    json out{{"company", company},
             {"remaining", balance[0][0].as<double>(0.0)},
             {"reserved", balance[0][1].as<double>()},
             {"unit", balance[0][2].as<std::string>("")},
             {"limits", json::array()}};
    for (const auto& row : n.exec(
             "SELECT party_id, parent_id, amount::float8, period, (CASE WHEN period <> 'none' AND "
             "period_start < date_trunc(CASE period WHEN 'none' THEN 'day' ELSE period END, now() "
             "AT TIME ZONE 'UTC') AT TIME ZONE 'UTC' THEN 0 ELSE used END)::float8 FROM "
             "balance_mgmt.spending_limit WHERE bucket_id = $1 ORDER BY parent_id NULLS FIRST, "
             "party_id",
             pqxx::params{company})) {
        json one{{"party", row[0].as<std::string>()},
                 {"period", row[3].as<std::string>()},
                 {"used", row[4].as<double>()}};
        if (!row[1].is_null()) {
            one["department"] = row[1].as<std::string>();
        }
        if (!row[2].is_null()) {
            one["amount"] = row[2].as<double>();
        }
        out["limits"].push_back(std::move(one));
    }
    return std::make_optional(std::move(out));
}

} // namespace provisioning
