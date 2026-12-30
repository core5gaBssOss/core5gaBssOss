// ADR-1002: purses, shared balances with a purpose. The balance management refuses new use of one
// that has ended; the rest is given back here, when no session holds money of it any more.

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

bool is_name(const json& value) {
    static const std::regex kName("^[A-Za-z0-9._-]{1,128}$");
    return value.is_string() && std::regex_match(value.get<std::string>(), kName);
}

// Names, each once; nullopt: something else.
std::optional<std::vector<std::string>> names(const json& value) {
    std::set<std::string> all;
    if (!value.is_array() || value.empty() || value.size() > 1000) {
        return std::nullopt;
    }
    for (const auto& one : value) {
        if (!is_name(one) || !all.insert(one.get<std::string>()).second) {
            return std::nullopt;
        }
    }
    return std::vector<std::string>(all.begin(), all.end());
}

} // namespace

ProvisionResult ProvisioningStore::open_purse(const json& request) {
    static const std::set<std::string> kKnown{
        "purse", "owner", "amount", "members", "until", "payTo", "confirmBy"};
    for (const auto& [key, value] : request.items()) {
        if (!kKnown.contains(key)) {
            return answer("rejected", "there is no member " + key);
        }
    }
    const auto text = [&request](const char* key) { return request.value(key, json()); };
    if (!is_name(text("purse")) || !is_name(text("owner"))) {
        return answer("rejected", "purse and owner are required, 1..128 of A-Z a-z 0-9 . _ -");
    }
    const auto amount = text("amount");
    if (!amount.is_number() || amount.get<double>() < 0.0001 || amount.get<double>() > 1e12) {
        return answer("rejected", "amount must be a number from 0.0001 to 1e12");
    }
    const auto members = names(text("members"));
    if (!members.has_value()) {
        return answer("rejected", "members must be 1 to 1000 different names");
    }
    const bool two_keys = request.contains("payTo") || request.contains("confirmBy");
    const auto confirm_by = two_keys ? names(text("confirmBy")) : std::vector<std::string>{};
    if (!confirm_by.has_value() || (two_keys && !is_name(text("payTo")))) {
        return answer("rejected", "payTo and confirmBy (a list of names) go together");
    }
    static const std::regex kTime(
        "^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}(\\.[0-9]{1,9})?"
        "(Z|[+-][0-9]{2}:[0-9]{2})$");
    std::optional<std::string> until;
    if (request.contains("until")) {
        if (!text("until").is_string() ||
            !std::regex_match(text("until").get<std::string>(), kTime)) {
            return answer("rejected", "until must be a date and time with its zone");
        }
        until = text("until").get<std::string>();
    }
    const auto purse = request.at("purse").get<std::string>();
    const auto owner = request.at("owner").get<std::string>();
    const auto pay_to = two_keys ? std::optional(request.at("payTo").get<std::string>())
                                 : std::optional<std::string>{};

    auto lease = charging_->acquire();
    pqxx::work t(lease.conn());
    try {
        if (until.has_value() &&
            !t.exec("SELECT 1 WHERE $1::timestamptz <= now()", pqxx::params{*until}).empty()) {
            return answer("rejected", "until is over");
        }
    } catch (const pqxx::data_exception&) {
        return answer("rejected", "until is no date and time");
    }
    // Only a customer's own balance, or a company's, pays for a purse; never another purse.
    const auto from = t.exec("SELECT remaining_value_unit, usage_type FROM balance_mgmt.bucket b "
                             "WHERE id = $1 AND coalesce(status, 'active') = 'active' AND NOT "
                             "EXISTS (SELECT 1 FROM balance_mgmt.purse WHERE bucket_id = b.id) FOR "
                             "UPDATE",
                             pqxx::params{owner});
    if (from.empty()) {
        return answer("notFound", "no balance " + owner);
    }
    const auto unit = from[0][0].as<std::optional<std::string>>();
    const auto usage = from[0][1].as<std::optional<std::string>>();
    if (usage.value_or("monetary") != "monetary") {
        return answer("rejected", "a purse holds money, and the balance of the owner does not");
    }
    if (pay_to.has_value() &&
        t.exec("SELECT 1 FROM balance_mgmt.bucket b WHERE id = $1 AND coalesce(status, 'active') = "
               "'active' AND remaining_value_unit IS NOT DISTINCT FROM $2 AND NOT EXISTS (SELECT 1 "
               "FROM balance_mgmt.purse WHERE bucket_id = b.id)",
               pqxx::params{*pay_to, unit})
            .empty()) {
        return answer("rejected", "no balance " + *pay_to + " in the currency of the owner");
    }
    if (t.exec("INSERT INTO balance_mgmt.bucket (id, name, usage_type, remaining_value_unit, "
               "remaining_value_amount, reserved_value_amount, status, is_shared, valid_for_start, "
               "valid_for_end) VALUES ($1, 'purse of ' || $2, 'monetary', $3, $4::numeric, 0, "
               "'active', true, now(), $5::timestamptz) ON CONFLICT (id) DO NOTHING",
               pqxx::params{purse, owner, unit, amount.dump(), until})
            .affected_rows() == 0) {
        return answer("conflict", "there is a balance " + purse + " already");
    }
    if (t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = remaining_value_amount - "
               "round($2::numeric, 4), updated_at = now() WHERE id = $1 AND remaining_value_amount "
               ">= round($2::numeric, 4)",
               pqxx::params{owner, amount.dump()})
            .affected_rows() == 0) {
        return answer("conflict", "the balance of the owner is too low");
    }
    t.exec("INSERT INTO balance_mgmt.purse (bucket_id, owner_id, amount, ends_at, pay_to, "
           "confirm_by) VALUES ($1, $2, $3::numeric, $4::timestamptz, $5, ARRAY(SELECT "
           "jsonb_array_elements_text($6::jsonb)))",
           pqxx::params{purse, owner, amount.dump(), until, pay_to, json(*confirm_by).dump()});
    t.exec("INSERT INTO balance_mgmt.bucket_related_party (bucket_id, party_id, role, ordinal) "
           "SELECT $1, party, 'user', n - 1 FROM jsonb_array_elements_text($2::jsonb) WITH "
           "ORDINALITY AS m(party, n)",
           pqxx::params{purse, json(*members).dump()});
    t.commit();
    return answer("completed");
}

ProvisionResult ProvisioningStore::close_purse(const std::string& purse) {
    {
        auto lease = charging_->acquire();
        pqxx::work t(lease.conn());
        if (t.exec("UPDATE balance_mgmt.purse SET closing = true WHERE bucket_id = $1",
                   pqxx::params{purse})
                .affected_rows() == 0) {
            return answer("notFound", "no purse " + purse);
        }
        t.commit();
    }
    end_purses();
    return answer("completed");
}

ProvisionResult ProvisioningStore::confirm_purse(const std::string& purse, const json& request) {
    if (request.size() != 1 || !is_name(request.value("party", json()))) {
        return answer("rejected", "party is required, and nothing else");
    }
    const auto party = request.at("party").get<std::string>();
    {
        auto lease = charging_->acquire();
        pqxx::work t(lease.conn());
        const auto row = t.exec("SELECT $2 = ANY(confirm_by), $2 = ANY(confirmed), closing OR "
                                "coalesce(ends_at <= now(), false) FROM balance_mgmt.purse WHERE "
                                "bucket_id = $1 FOR UPDATE",
                                pqxx::params{purse, party});
        if (row.empty()) {
            return answer("notFound", "no purse " + purse);
        }
        if (!row[0][0].as<bool>()) {
            return answer("rejected", party + " has nothing to confirm here");
        }
        if (row[0][1].as<bool>()) {
            return answer("completed"); // once is enough
        }
        if (row[0][2].as<bool>()) {
            return answer("conflict", "the purse has ended");
        }
        t.exec("UPDATE balance_mgmt.purse SET confirmed = array_append(confirmed, $2), closing = "
               "confirm_by <@ array_append(confirmed, $2) WHERE bucket_id = $1",
               pqxx::params{purse, party});
        t.commit();
    }
    end_purses();
    return answer("completed");
}

std::size_t ProvisioningStore::end_purses() {
    auto lease = charging_->acquire();
    std::vector<std::string> ended;
    {
        pqxx::nontransaction n(lease.conn());
        for (const auto& row :
             n.exec("SELECT p.bucket_id FROM balance_mgmt.purse p JOIN balance_mgmt.bucket b ON "
                    "b.id = p.bucket_id WHERE p.closed_at IS NULL AND (p.closing OR p.ends_at <= "
                    "now()) AND coalesce(b.reserved_value_amount, 0) = 0 LIMIT 1000")) {
            ended.push_back(row[0].as<std::string>());
        }
    }
    std::size_t done = 0;
    for (const auto& purse : ended) {
        pqxx::work t(lease.conn());
        // The bucket first, as every use of it does. Its row is read again under the lock: a
        // session may have got money in between.
        const auto bucket =
            t.exec("SELECT remaining_value_amount::text FROM balance_mgmt.bucket WHERE id = $1 AND "
                   "coalesce(reserved_value_amount, 0) = 0 FOR UPDATE",
                   pqxx::params{purse});
        const auto row = t.exec("SELECT CASE WHEN pay_to IS NOT NULL AND confirm_by <@ confirmed "
                                "THEN pay_to ELSE owner_id END FROM balance_mgmt.purse WHERE "
                                "bucket_id = $1 AND closed_at IS NULL FOR UPDATE",
                                pqxx::params{purse});
        if (bucket.empty() || row.empty()) {
            continue; // a session of it goes on, or another replica did it
        }
        const auto rest = bucket[0][0].as<std::string>();
        const auto to = row[0][0].as<std::string>();
        t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = 0, status = 'expired', "
               "updated_at = now() WHERE id = $1",
               pqxx::params{purse});
        t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = remaining_value_amount + "
               "$2::numeric, updated_at = now() WHERE id = $1",
               pqxx::params{to, rest});
        t.exec("UPDATE balance_mgmt.purse SET closing = true, closed_at = now(), rest = "
               "$2::numeric, rest_to = $3 WHERE bucket_id = $1",
               pqxx::params{purse, rest, to});
        t.commit();
        ++done;
    }
    return done;
}

std::optional<json> ProvisioningStore::purse(const std::string& purse) {
    auto lease = charging_->acquire();
    pqxx::nontransaction n(lease.conn());
    const auto rows = n.exec(
        "SELECT p.owner_id, p.amount::float8, to_char(p.ends_at AT TIME ZONE 'UTC', "
        "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), p.closed_at IS NOT NULL, p.closing OR "
        "coalesce(p.ends_at <= now(), false), p.rest::float8, p.rest_to, p.pay_to, "
        "to_json(p.confirm_by)::text, to_json(p.confirmed)::text, "
        "b.remaining_value_amount::float8, "
        "coalesce(b.reserved_value_amount, 0)::float8, b.remaining_value_unit, (SELECT "
        "coalesce(json_agg(party_id ORDER BY party_id), '[]')::text FROM "
        "balance_mgmt.bucket_related_party WHERE bucket_id = b.id) FROM balance_mgmt.purse p JOIN "
        "balance_mgmt.bucket b ON b.id = p.bucket_id WHERE p.bucket_id = $1",
        pqxx::params{purse});
    if (rows.empty()) {
        return std::nullopt;
    }
    const auto r = rows[0];
    const bool closed = r[3].as<bool>();
    json out{{"purse", purse},
             {"owner", r[0].as<std::string>()},
             {"amount", r[1].as<double>()},
             {"state",
              closed            ? "closed"
              : r[4].as<bool>() ? "closing"
                                : "open"},
             {"remaining", r[10].as<double>()},
             {"reserved", r[11].as<double>()},
             {"unit", r[12].as<std::string>("")},
             {"members", json::parse(r[13].as<std::string>())}};
    if (!r[2].is_null()) {
        out["until"] = r[2].as<std::string>();
    }
    if (closed) {
        out["rest"] = r[5].as<double>();
        out["restTo"] = r[6].as<std::string>();
    }
    if (!r[7].is_null()) {
        out["payTo"] = r[7].as<std::string>();
        out["confirmBy"] = json::parse(r[8].as<std::string>());
        out["confirmed"] = json::parse(r[9].as<std::string>());
    }
    return std::make_optional(std::move(out));
}

} // namespace provisioning
