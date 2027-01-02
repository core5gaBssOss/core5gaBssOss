#include "order_balances.hpp"

#include "sbi_core/json_body.hpp"

#include <map>
#include <pqxx/pqxx>
#include <stdexcept>

#include "bss_sid/included_amount.hpp"

namespace balance_management {

using nlohmann::json;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

SharedOutcome refused(const char* status, std::string why) {
    return {.status = status, .error = std::move(why)};
}

// Nobody is waiting for the answer any more after this; the purchase must not come later than that,
// when it may already have been undone.
void limit_time(pqxx::work& t) {
    t.exec("SET LOCAL lock_timeout = '5s'");
    t.exec("SET LOCAL statement_timeout = '5s'");
}

const char* const kTimes =
    "to_char(starts_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"'), "
    "to_char(ends_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"')";

} // namespace

SharedOutcome OrderBalances::opening(const json& request) {
    const auto order = request.at("order").get<std::string>();
    const auto balance = request.at("balance").get<std::string>();
    const auto msisdn = request.value("msisdn", std::string());
    const auto initial = request.value("initial", json::object());
    const auto amount = initial.value("amount", 0.0);
    const auto unit = initial.value("unit", std::string("USD"));
    auto lease = pool_.acquire();
    pqxx::work t(lease.conn());
    limit_time(t);
    if (t.exec("INSERT INTO balance_mgmt.order_operation (order_id, kind, state, bucket_id, paid, "
               "unit) VALUES ($1, 'opening', 'kept', $2, $3, $4) ON CONFLICT DO NOTHING",
               pqxx::params{order, balance, -amount, unit})
            .affected_rows() == 0) {
        return {.status = "completed", .error = {}}; // done before
    }
    t.exec("INSERT INTO balance_mgmt.bucket (id, party_account_id, usage_type, "
           "remaining_value_unit, remaining_value_amount, status) VALUES ($1, $2, $3, $4, 0, "
           "'active') ON CONFLICT (id) DO NOTHING",
           pqxx::params{balance,
                        request.at("account").get<std::string>(),
                        initial.value("usageType", std::string("monetary")),
                        unit});
    // What somebody had left is still theirs when they come back; the new amount is added to it. A
    // balance that was there before its customer keeps what it has.
    if (request.value("returns", false) ||
        t.exec("SELECT 1 FROM balance_mgmt.bucket WHERE id = $1 AND created_at = now()",
               pqxx::params{balance})
                .size() == 1) {
        t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = remaining_value_amount + "
               "$2 WHERE id = $1",
               pqxx::params{balance, amount});
    }
    t.exec("INSERT INTO balance_mgmt.bucket_logical_resource (bucket_id, resource_id) VALUES ($1, "
           "$1) ON CONFLICT DO NOTHING",
           pqxx::params{balance});
    if (!msisdn.empty()) { // ADR-1001: a number belongs to one balance
        t.exec("DELETE FROM balance_mgmt.bucket_logical_resource WHERE resource_id = $2 OR "
               "(bucket_id = $1 AND resource_id LIKE 'msisdn-%')",
               pqxx::params{balance, "msisdn-" + msisdn});
        t.exec("INSERT INTO balance_mgmt.bucket_logical_resource (bucket_id, resource_id) VALUES "
               "($1, $2)",
               pqxx::params{balance, "msisdn-" + msisdn});
    }
    t.commit();
    return {.status = "completed", .error = {}};
}

OrderBalances::Purchase OrderBalances::purchase(const json& request) {
    const auto order = request.at("order").get<std::string>();
    const auto balance = request.at("balance").get<std::string>();
    const auto offering = request.at("offering").get<std::string>();
    const auto value = request.at("price").at("value").get<std::string>();
    const auto unit = request.at("price").at("unit").get<std::string>();
    const auto members = request.value("members", json::array());
    const auto limits = request.value("memberLimits", json::object());

    std::map<std::string, bss_sid::IncludedAmount> amounts;
    for (const auto& one : request.value("included", json::array())) {
        const auto amount = bss_sid::parse_included_amount(one);
        if (!amount.has_value()) {
            return {.outcome = refused("rejected", "an included amount is not understood"),
                    .start = {},
                    .end = {}};
        }
        amounts.emplace(amount->name, *amount);
    }
    const auto no = [](const char* status, std::string why) {
        return Purchase{.outcome = refused(status, std::move(why)), .start = {}, .end = {}};
    };
    if (amounts.empty() && !members.empty()) {
        return no("rejected", "the product includes nothing that members could share");
    }
    std::map<std::string, double> limit_of;
    for (const auto& [name, limit] : limits.items()) {
        auto as_amount = limit;
        as_amount["name"] = name;
        const auto parsed = bss_sid::parse_included_amount(as_amount);
        const auto known = amounts.find(name);
        if (!parsed.has_value() || known == amounts.end() || known->second.kind != parsed->kind) {
            return no("rejected", "the product includes no " + name + " in this unit");
        }
        limit_of[name] = parsed->amount;
    }

    auto lease = pool_.acquire();
    pqxx::work t(lease.conn());
    limit_time(t);
    const bool first =
        t.exec("INSERT INTO balance_mgmt.order_operation (order_id, kind, state, bucket_id, "
               "offering) VALUES ($1, 'purchase', 'undone', $2, $3) ON CONFLICT DO NOTHING",
               pqxx::params{order, balance, offering})
            .affected_rows() == 1;
    const auto before = t.exec(std::string("SELECT state, kind = 'purchase' AND bucket_id = $2 AND "
                                           "offering = $3, attempt, ") +
                                   kTimes +
                                   " FROM balance_mgmt.order_operation WHERE order_id = $1 FOR "
                                   "UPDATE",
                               pqxx::params{order, balance, offering})
                            .one_row();
    if (!before[1].as<bool>(false)) {
        return no("conflict", "the order bought something else");
    }
    if (before[0].as<std::string>() != "undone") {
        return {.outcome = {.status = "completed", .error = {}},
                .start = before[3].as<std::string>(),
                .end = before[4].as<std::string>()};
    }
    const int attempt = before[2].as<int>() + (first ? 0 : 1);
    // A product without a price, or on the bill of a postpaid customer, takes nothing here.
    const bool pays = request.at("prepaid").get<bool>();
    if (pays) {
        if (t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = remaining_value_amount "
                   "- $2::numeric, updated_at = now() WHERE id = $1 AND ($2::numeric = 0 OR "
                   "(remaining_value_amount >= $2::numeric AND remaining_value_unit = $3))",
                   pqxx::params{balance, value, unit})
                .affected_rows() != 1) {
            return no("conflict", "the balance does not cover the price of the product");
        }
        t.exec("INSERT INTO balance_mgmt.adjust_balance (id, description, bucket_id, "
               "party_account_id, reason, amount_value, amount_units, status, usage_type) VALUES "
               "($1, $2, $3, $4, 'product bought', -($5::numeric), $6, 'completed', 'monetary')",
               pqxx::params{attempt == 1 ? order : order + "~" + std::to_string(attempt),
                            offering,
                            balance,
                            request.at("account").get<std::string>(),
                            value,
                            unit});
    }
    json made = json::array();
    for (const auto& [name, amount] : amounts) {
        made.push_back(bss_sid::included_bucket_id("ps-" + order, name));
    }
    const auto start = request.contains("start")
                           ? std::optional(request.at("start").get<std::string>())
                           : std::nullopt;
    const auto times =
        t.exec(std::string("UPDATE balance_mgmt.order_operation SET state = 'open', attempt = $2, "
                           "paid = $3::numeric, unit = $4, starts_at = coalesce($5::timestamptz, "
                           "now()), ends_at = coalesce($5::timestamptz, now()) + make_interval("
                           "mins => $6::int * CASE $7 WHEN 'minutes' THEN 1 WHEN 'hours' THEN 60 "
                           "WHEN 'days' THEN 1440 WHEN 'weeks' THEN 10080 END), included = "
                           "ARRAY(SELECT jsonb_array_elements_text($8::jsonb)), updated_at = now() "
                           "WHERE order_id = $1 RETURNING ") +
                   kTimes,
               pqxx::params{order,
                            attempt,
                            pays ? value : "0",
                            unit,
                            start,
                            request.at("amount").get<int>(),
                            request.at("duration").get<std::string>(),
                            made.dump()})
            .one_row();
    for (const auto& [name, amount] : amounts) {
        const auto bucket = bss_sid::included_bucket_id("ps-" + order, name);
        t.exec("INSERT INTO balance_mgmt.bucket (id, name, description, usage_type, "
               "remaining_value_unit, remaining_value_amount, reserved_value_unit, "
               "reserved_value_amount, status, valid_for_start, valid_for_end) SELECT $1, $2, $3, "
               "'included', $4, $5::numeric, $4, 0, 'active', starts_at, ends_at FROM "
               "balance_mgmt.order_operation WHERE order_id = $6",
               pqxx::params{bucket,
                            name,
                            "included in ps-" + order + " of " + offering,
                            bss_sid::unit_of(amount.kind),
                            amount.amount,
                            order});
        if (const auto limit = limit_of.find(name); limit != limit_of.end()) {
            t.exec("INSERT INTO balance_mgmt.spending_limit (bucket_id, party_id, amount, period) "
                   "SELECT $1, jsonb_array_elements_text($2::jsonb), $3::numeric, 'none'",
                   pqxx::params{bucket, members.dump(), limit->second});
        }
    }
    Purchase out{.outcome = {.status = "completed", .error = {}},
                 .start = times[0].as<std::string>(),
                 .end = times[1].as<std::string>()};
    if (!request.value("check", false)) {
        t.commit();
    }
    return out;
}

SharedOutcome OrderBalances::undo(const std::string& order) {
    auto lease = pool_.acquire();
    pqxx::work t(lease.conn());
    limit_time(t);
    const auto row = t.exec("SELECT state, bucket_id, paid::text, unit, attempt, offering FROM "
                            "balance_mgmt.order_operation WHERE order_id = $1 AND kind = "
                            "'purchase' FOR UPDATE",
                            pqxx::params{order});
    if (row.empty() || row[0][0].as<std::string>() == "undone") {
        return {.status = "completed", .error = {}};
    }
    if (row[0][0].as<std::string>() == "kept") {
        return refused("conflict", "the customer has the product");
    }
    const auto balance = row[0][1].as<std::string>();
    const auto paid = row[0][2].as<std::string>();
    t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = remaining_value_amount + "
           "$2::numeric, updated_at = now() WHERE id = $1 AND $2::numeric <> 0",
           pqxx::params{balance, paid});
    t.exec("INSERT INTO balance_mgmt.adjust_balance (id, description, bucket_id, party_account_id, "
           "reason, amount_value, amount_units, status, usage_type) SELECT $1, $2, id, "
           "party_account_id, 'product not delivered', $4::numeric, $5, 'completed', 'monetary' "
           "FROM balance_mgmt.bucket WHERE id = $3 AND $4::numeric <> 0",
           pqxx::params{order + "~" + std::to_string(row[0][4].as<int>()) + "-undone",
                        row[0][5].as<std::string>(),
                        balance,
                        paid,
                        row[0][3].as<std::string>("")});
    // Nobody can have used them: they are reached through the product only.
    t.exec("DELETE FROM balance_mgmt.bucket WHERE id = ANY(SELECT unnest(included) FROM "
           "balance_mgmt.order_operation WHERE order_id = $1)",
           pqxx::params{order});
    t.exec("UPDATE balance_mgmt.order_operation SET state = 'undone', paid = 0, included = '{}', "
           "updated_at = now() WHERE order_id = $1",
           pqxx::params{order});
    t.commit();
    return {.status = "completed", .error = {}};
}

void OrderBalances::keep(const json& orders) {
    auto lease = pool_.acquire();
    pqxx::work t(lease.conn());
    t.exec("UPDATE balance_mgmt.order_operation SET state = 'kept', updated_at = now() WHERE state "
           "= 'open' AND order_id IN (SELECT jsonb_array_elements_text($1::jsonb))",
           pqxx::params{orders.dump()});
    t.commit();
}

json OrderBalances::open_purchases(int seconds, int most) {
    auto lease = pool_.acquire();
    pqxx::nontransaction n(lease.conn());
    json out = json::array();
    for (const auto& row :
         n.exec("SELECT order_id, bucket_id FROM balance_mgmt.order_operation WHERE state = 'open' "
                "AND updated_at <= now() - make_interval(secs => $1) ORDER BY updated_at LIMIT $2",
                pqxx::params{seconds, most})) {
        out.push_back({{"order", row[0].as<std::string>()}, {"balance", row[1].as<std::string>()}});
    }
    return out;
}

json OrderBalances::included(const json& request) {
    auto lease = pool_.acquire();
    pqxx::nontransaction n(lease.conn());
    json out = json::array();
    // idx_bucket_purchase has the ID without the name, and is used for these very words. The name
    // of a purchase may be the beginning of another one's: the ID is compared whole.
    static const std::string kPurchase = "left(b.id, length(b.id) - length(b.name) - 1)";
    for (const auto& row :
         n.exec("SELECT substr(" + kPurchase +
                    ", 5), b.name, b.remaining_value_unit, b.remaining_value_amount::float8, "
                    "b.reserved_value_amount::float8, (l.amount - l.used)::float8 FROM "
                    "balance_mgmt.bucket b LEFT JOIN balance_mgmt.spending_limit l ON l.bucket_id "
                    "= b.id AND l.party_id = $2 WHERE b.id LIKE 'inc-%' AND " +
                    kPurchase +
                    " = ANY(ARRAY(SELECT 'inc-' || p FROM jsonb_array_elements_text($1::jsonb) p)) "
                    "AND b.id = " +
                    kPurchase + " || '-' || b.name ORDER BY 1, b.name",
                pqxx::params{request.at("purchases").dump(),
                             request.at("party").get<std::string>()})) {
        json one{{"purchase", row[0].as<std::string>()},
                 {"name", row[1].as<std::string>()},
                 {"unit", row[2].as<std::string>()},
                 {"left", row[3].as<double>()},
                 {"held", row[4].as<double>()}};
        if (!row[5].is_null()) {
            one["leftForThisMember"] = std::max(0.0, row[5].as<double>());
        }
        out.push_back(std::move(one));
    }
    return out;
}

void add_order_balance_routes(sbi_core::http2::Server& server, OrderBalances& balances) {
    const std::string root = "/internal-balance/v1";
    const auto problem = [](int status, const char* title, const std::string& why) {
        return sbi_core::http2::problem_response(status, title, why, std::nullopt);
    };
    const auto answer = [problem](const SharedOutcome& outcome, const json& body) {
        return outcome.status == "completed" ? Response::json(200, body.dump())
               : outcome.status == "conflict"
                   ? problem(409, "Conflict", outcome.error.value_or(""))
                   : problem(400, "Bad Request", outcome.error.value_or(""));
    };
    // A body that is not as order_balances.hpp says it is a mistake of our own program.
    const auto with_body = [problem](auto work) {
        return [problem, work](const Request& req) -> Response {
            try {
                return work(json::parse(req.body));
            } catch (const json::exception&) {
                return problem(400, "Bad Request", "the request is not understood");
            }
        };
    };
    server.add_route("POST", root + "/opening", with_body([&balances, answer](const json& body) {
                         return answer(balances.opening(body), json::object());
                     }));
    server.add_route("POST", root + "/purchase", with_body([&balances, answer](const json& body) {
                         const auto bought = balances.purchase(body);
                         return answer(bought.outcome,
                                       {{"start", bought.start}, {"end", bought.end}});
                     }));
    server.add_route("POST", root + "/purchase/keep", with_body([&balances](const json& body) {
                         balances.keep(body);
                         return Response::json(200, "{}");
                     }));
    server.add_route(
        "POST", root + "/purchase/{order}/undo", [&balances, answer](const Request& req) {
            return answer(balances.undo(req.path_params.at("order")), json::object());
        });
    server.add_route("GET", root + "/purchase", [&balances, problem](const Request& req) {
        const auto older = req.query_params.find("olderThan");
        if (older == req.query_params.end() || older->second.empty() || older->second.size() > 6 ||
            older->second.find_first_not_of("0123456789") != std::string::npos) {
            return problem(400, "Bad Request", "olderThan is required, in seconds");
        }
        return Response::json(200, balances.open_purchases(std::stoi(older->second), 1000).dump());
    });
    server.add_route("POST", root + "/included", with_body([&balances](const json& body) {
                         return Response::json(200, balances.included(body).dump());
                     }));
}

} // namespace balance_management
