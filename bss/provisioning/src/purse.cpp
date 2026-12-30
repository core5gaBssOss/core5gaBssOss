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

// The JSON list of a query as names.
std::string list_sql(const char* parameter) {
    return std::string("ARRAY(SELECT jsonb_array_elements_text(") + parameter + "::jsonb))";
}

// `amount` in equal parts of whole millionths to the balances of the query's $1, a JSON list; the
// first ones get what cannot be divided. $2 is the amount, negative to take it.
std::string divided_sql() {
    return "UPDATE balance_mgmt.bucket b SET remaining_value_amount = remaining_value_amount + "
           "part.amount, updated_at = now() FROM (SELECT who, (div(total, n) + CASE WHEN nr <= "
           "mod(total, n) THEN 1 ELSE 0 END) * sign($2::numeric) / 1000000 AS amount FROM (SELECT "
           "who, nr, count(*) OVER () AS n, round(abs($2::numeric) * 1000000) AS total FROM "
           "jsonb_array_elements_text($1::jsonb) WITH ORDINALITY AS a(who, nr)) c) part WHERE "
           "b.id = part.who AND coalesce(b.remaining_value_amount, 0) + part.amount >= 0";
}

// The balances of a list, locked in the order of their names so that two of these cannot wait for
// each other. Only active ones that hold money and are no purse; the currency of all, if it is one.
struct Locked {
    std::size_t count = 0;
    bool one_currency = true;
    std::optional<std::string> unit;
};
Locked lock_balances(pqxx::work& t, const std::vector<std::string>& ids) {
    Locked out;
    for (const auto& row :
         t.exec("SELECT remaining_value_unit FROM balance_mgmt.bucket b WHERE id = ANY(" +
                    list_sql("$1") +
                    ") AND coalesce(status, 'active') = 'active' AND coalesce(usage_type, "
                    "'monetary') = 'monetary' AND NOT EXISTS (SELECT 1 FROM balance_mgmt.purse "
                    "WHERE bucket_id = b.id) ORDER BY id FOR UPDATE",
                pqxx::params{json(ids).dump()})) {
        const auto unit = row[0].as<std::optional<std::string>>();
        out.one_currency = out.one_currency && (out.count == 0 || unit == out.unit);
        out.unit = unit;
        ++out.count;
    }
    return out;
}

void add_members(pqxx::work& t, const std::string& purse, const std::vector<std::string>& who) {
    t.exec("INSERT INTO balance_mgmt.bucket_related_party (bucket_id, party_id, role, ordinal) "
           "SELECT $1, party, 'user', n + (SELECT coalesce(max(ordinal), -1) FROM "
           "balance_mgmt.bucket_related_party WHERE bucket_id = $1) FROM "
           "jsonb_array_elements_text($2::jsonb) WITH ORDINALITY AS m(party, n) WHERE NOT EXISTS "
           "(SELECT 1 FROM balance_mgmt.bucket_related_party WHERE bucket_id = $1 AND party_id = "
           "party)",
           pqxx::params{purse, json(who).dump()});
}

} // namespace

ProvisionResult ProvisioningStore::open_purse(const json& request) {
    static const std::set<std::string> kKnown{"purse",
                                              "owner",
                                              "owners",
                                              "amount",
                                              "members",
                                              "until",
                                              "restTo",
                                              "repaidBy",
                                              "payTo",
                                              "confirmBy"};
    for (const auto& [key, value] : request.items()) {
        if (!kKnown.contains(key)) {
            return answer("rejected", "there is no member " + key);
        }
    }
    const auto text = [&request](const char* key) { return request.value(key, json()); };
    if (!is_name(text("purse")) || request.contains("owner") == request.contains("owners")) {
        return answer("rejected", "purse and either owner or owners are required");
    }
    const auto owners =
        names(request.contains("owner") ? json::array({text("owner")}) : text("owners"));
    if (!owners.has_value()) {
        return answer("rejected", "names have 1..128 of A-Z a-z 0-9 . _ -");
    }
    const auto amount = text("amount");
    if (!amount.is_number() || amount.get<double>() < 0.000001 || amount.get<double>() > 1e12) {
        return answer("rejected", "amount must be a number from 0.000001 to 1e12");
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
    for (const auto* one : {"restTo", "repaidBy"}) {
        if (request.contains(one) && !is_name(text(one))) {
            return answer("rejected", std::string(one) + " must be a name");
        }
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
    const auto optional_name = [&](const char* key) {
        return request.contains(key) ? std::optional(request.at(key).get<std::string>())
                                     : std::nullopt;
    };
    const auto pay_to = optional_name("payTo");
    const auto repaid_by = optional_name("repaidBy");
    const auto rest_to = optional_name("restTo").value_or("owners");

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
    // Every balance in it: they exist, have one currency, and none is another purse.
    std::set<std::string> all(owners->begin(), owners->end());
    for (const auto& one : {pay_to, repaid_by, std::optional(rest_to)}) {
        if (one.has_value() && *one != "owners" && *one != "members") {
            all.insert(*one);
        }
    }
    const auto locked = lock_balances(t, {all.begin(), all.end()});
    if (locked.count != all.size() || !locked.one_currency) {
        return answer("notFound", "a balance is missing, holds no money or has another currency");
    }
    if (t.exec("INSERT INTO balance_mgmt.bucket (id, name, usage_type, remaining_value_unit, "
               "remaining_value_amount, reserved_value_amount, status, is_shared, valid_for_start, "
               "valid_for_end) VALUES ($1, 'purse', 'monetary', $2, round($3::numeric, 6), 0, "
               "'active', true, now(), $4::timestamptz) ON CONFLICT (id) DO NOTHING",
               pqxx::params{purse, locked.unit, amount.dump(), until})
            .affected_rows() == 0) {
        return answer("conflict", "there is a balance " + purse + " already");
    }
    if (static_cast<std::size_t>(
            t.exec(divided_sql(), pqxx::params{json(*owners).dump(), "-" + amount.dump()})
                .affected_rows()) != owners->size()) {
        return answer("conflict", "the balance of an owner is too low");
    }
    t.exec("INSERT INTO balance_mgmt.purse (bucket_id, owners, amount, ends_at, rest_to, "
           "repaid_by, pay_to, confirm_by) VALUES ($1, " +
               list_sql("$2") + ", round($3::numeric, 6), $4::timestamptz, $5, $6, $7, " +
               list_sql("$8") + ")",
           pqxx::params{purse,
                        json(*owners).dump(),
                        amount.dump(),
                        until,
                        rest_to,
                        repaid_by,
                        pay_to,
                        json(*confirm_by).dump()});
    add_members(t, purse, *members);
    t.commit();
    return answer("completed");
}

ProvisionResult ProvisioningStore::change_purse_members(const std::string& purse,
                                                        const json& request) {
    const auto add =
        request.contains("add") ? names(request.at("add")) : std::vector<std::string>{};
    const auto remove =
        request.contains("remove") ? names(request.at("remove")) : std::vector<std::string>{};
    if (!add.has_value() || !remove.has_value() || add->empty() == remove->empty() ||
        request.size() != 1) {
        return answer("rejected", "either add or remove, a list of names");
    }
    auto lease = charging_->acquire();
    pqxx::work t(lease.conn());
    if (t.exec("SELECT 1 FROM balance_mgmt.purse WHERE bucket_id = $1 AND NOT closing AND "
               "coalesce(ends_at > now(), true) FOR UPDATE",
               pqxx::params{purse})
            .empty()) {
        return answer("notFound", "no open purse " + purse);
    }
    add_members(t, purse, *add);
    t.exec(
        "DELETE FROM balance_mgmt.bucket_related_party WHERE bucket_id = $1 AND party_id = ANY(" +
            list_sql("$2") + ")",
        pqxx::params{purse, json(*remove).dump()});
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
        const auto row = t.exec(
            "SELECT to_json(CASE WHEN pay_to IS NOT NULL AND confirm_by <@ confirmed THEN "
            "ARRAY[pay_to] WHEN rest_to = 'owners' THEN owners WHEN rest_to = 'members' THEN "
            "ARRAY(SELECT party_id FROM balance_mgmt.bucket_related_party r JOIN "
            "balance_mgmt.bucket m ON m.id = r.party_id AND m.usage_type = 'monetary' WHERE "
            "r.bucket_id = p.bucket_id ORDER BY party_id) ELSE ARRAY[rest_to] END)::text, "
            "to_json(owners)::text, repaid_by, amount::text FROM balance_mgmt.purse p WHERE "
            "bucket_id = $1 AND closed_at IS NULL FOR UPDATE",
            pqxx::params{purse});
        if (bucket.empty() || row.empty()) {
            continue; // a session of it goes on, or another replica did it
        }
        const auto rest = bucket[0][0].as<std::string>();
        const auto owners = row[0][1].as<std::string>();
        auto to = row[0][0].as<std::string>();
        if (to == "[]") { // none of the members has a balance
            to = owners;
        }
        const auto repaid_by = row[0][2].as<std::optional<std::string>>();
        t.exec("SELECT 1 FROM balance_mgmt.bucket WHERE id = ANY(" + list_sql("$1") +
                   ") OR id = "
                   "ANY(" +
                   list_sql("$2") + ") OR id = $3 ORDER BY id FOR UPDATE",
               pqxx::params{to, owners, repaid_by});
        t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = 0, status = 'expired', "
               "updated_at = now() WHERE id = $1",
               pqxx::params{purse});
        t.exec(divided_sql(), pqxx::params{to, rest});
        // A loan: as much of what was used as the borrower has.
        std::string repaid = "0";
        if (repaid_by.has_value()) {
            repaid = t.exec("SELECT greatest(0, least($1::numeric - $2::numeric, "
                            "remaining_value_amount))::text FROM balance_mgmt.bucket WHERE id = $3",
                            pqxx::params{row[0][3].as<std::string>(), rest, *repaid_by})
                         .one_field()
                         .as<std::string>();
            t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = remaining_value_amount "
                   "- $2::numeric, updated_at = now() WHERE id = $1",
                   pqxx::params{*repaid_by, repaid});
            t.exec(divided_sql(), pqxx::params{owners, repaid});
        }
        t.exec("UPDATE balance_mgmt.purse SET closing = true, closed_at = now(), rest = "
               "$2::numeric, repaid = $3::numeric, got = " +
                   list_sql("$4") + " WHERE bucket_id = $1",
               pqxx::params{purse, rest, repaid, to});
        t.commit();
        ++done;
    }
    return done;
}

std::optional<json> ProvisioningStore::purse(const std::string& purse) {
    auto lease = charging_->acquire();
    pqxx::nontransaction n(lease.conn());
    const auto rows = n.exec(
        "SELECT json_strip_nulls(json_build_object('purse', p.bucket_id, 'owners', p.owners, "
        "'amount', p.amount::float8, 'state', CASE WHEN p.closed_at IS NOT NULL THEN 'closed' WHEN "
        "p.closing OR p.ends_at <= now() THEN 'closing' ELSE 'open' END, 'until', "
        "to_char(p.ends_at "
        "AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), 'remaining', "
        "b.remaining_value_amount::float8, 'reserved', coalesce(b.reserved_value_amount, "
        "0)::float8, 'unit', b.remaining_value_unit, 'members', (SELECT "
        "coalesce(json_agg(party_id ORDER BY party_id), '[]') FROM "
        "balance_mgmt.bucket_related_party WHERE bucket_id = b.id), 'restTo', p.rest_to, "
        "'repaidBy', p.repaid_by, 'payTo', p.pay_to, 'confirmBy', p.confirm_by, 'confirmed', "
        "p.confirmed, 'rest', p.rest::float8, 'repaid', p.repaid::float8, 'got', p.got))::text "
        "FROM balance_mgmt.purse p JOIN balance_mgmt.bucket b ON b.id = p.bucket_id WHERE "
        "p.bucket_id = $1",
        pqxx::params{purse});
    if (rows.empty()) {
        return std::nullopt;
    }
    return std::make_optional(json::parse(rows[0][0].as<std::string>()));
}

} // namespace provisioning
