#include "customer_orders.hpp"

#include "sbi_core/json_body.hpp"

#include <map>
#include <pqxx/pqxx>
#include <set>

namespace subscriber_management {

using nlohmann::json;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

std::string text(const json& j, const char* key, const std::string& otherwise = "") {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : otherwise;
}

const std::string kUtc = " AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"')";

struct Transition {
    std::set<std::string> from;
    std::string to; // empty: the status stays
};

// An activation, and what it returns: did this customer leave before?
bool activate(pqxx::work& t, const json& request, const std::string& subscriber) {
    const auto account = request.at("account").get<std::string>();
    const auto supi = request.at("supi").get<std::string>();
    const auto msisdn = text(request, "msisdn");
    const auto offering = text(request, "offering");
    const auto person = request.value("individual", json::object());
    const auto k = subscriber.substr(4); // sub-<k>, as every other name of this customer
    // ADR-0876: somebody who left comes back. Their records are used again.
    const auto before =
        t.exec("SELECT status FROM subscriber_mgmt.subscriber WHERE id = $1 FOR UPDATE",
               pqxx::params{subscriber});
    const bool returns = !before.empty();
    const auto individual = "ind-" + k;
    t.exec("INSERT INTO party.individual (id, given_name, family_name, full_name, status) VALUES "
           "($1, $2, $3, $4, 'validated') ON CONFLICT (id) DO NOTHING",
           pqxx::params{individual,
                        text(person, "givenName"),
                        text(person, "familyName"),
                        text(person, "givenName") + " " + text(person, "familyName")});
    if (person.contains("email") || person.contains("phone")) {
        t.exec("INSERT INTO party.contact_medium (id, individual_id, medium_type, email_address, "
               "phone_number) VALUES ($1, $2, 'email', $3, $4) ON CONFLICT (id) DO NOTHING",
               pqxx::params{"cm-" + k, individual, text(person, "email"), text(person, "phone")});
    }
    // SUPI as the party's identity (docs/CHARGING_MAPPING.md resolution)
    t.exec("INSERT INTO party.individual_identification (id, individual_id, identification_type, "
           "identification_id) VALUES ($1, $2, 'SUPI', $3) ON CONFLICT (id) DO NOTHING",
           pqxx::params{"iid-" + k, individual, supi});
    t.exec("INSERT INTO subscriber_mgmt.account (id, account_kind, individual_id, status) VALUES "
           "($1, $2, $3, 'active') ON CONFLICT (id) DO UPDATE SET account_kind = "
           "EXCLUDED.account_kind, status = 'active'",
           pqxx::params{account, text(request, "segment", "CONSUMER"), individual});
    t.exec("INSERT INTO subscriber_mgmt.subscriber (id, account_id, individual_id, charging_mode, "
           "status) VALUES ($1, $2, $3, $4, 'active') ON CONFLICT (id) DO UPDATE SET status = "
           "'active', charging_mode = EXCLUDED.charging_mode, updated_at = now()",
           pqxx::params{subscriber, account, individual, text(request, "chargingMode", "PREPAID")});
    t.exec("INSERT INTO subscriber_mgmt.resource (id, subscriber_id, resource_type, "
           "resource_value) VALUES ($1, $2, 'SUPI', $3) ON CONFLICT (id) DO UPDATE SET status = "
           "'active', valid_from = now(), valid_to = NULL",
           pqxx::params{"res-s-" + k, subscriber, supi});
    if (!msisdn.empty()) {
        t.exec("INSERT INTO subscriber_mgmt.resource (id, subscriber_id, resource_type, "
               "resource_value) VALUES ($1, $2, 'MSISDN', $3) ON CONFLICT (id) DO UPDATE SET "
               "status = 'active', resource_value = EXCLUDED.resource_value, valid_from = now(), "
               "valid_to = NULL",
               pqxx::params{"res-m-" + k, subscriber, msisdn});
    }
    if (!offering.empty()) {
        t.exec("INSERT INTO subscriber_mgmt.product_subscription (id, subscriber_id, account_id, "
               "product_offering_id, status) VALUES ($1, $2, $3, $4, 'active') ON CONFLICT (id) "
               "DO NOTHING",
               pqxx::params{"ps-" + (returns ? request.at("order").get<std::string>() : k),
                            subscriber,
                            account,
                            offering});
    }
    t.exec("INSERT INTO subscriber_mgmt.subscriber_lifecycle_event (subscriber_id, from_status, "
           "to_status, reason) VALUES ($1, $2, 'active', $3)",
           pqxx::params{subscriber,
                        returns ? std::optional(before[0][0].as<std::string>()) : std::nullopt,
                        "order " + request.at("order").get<std::string>()});
    return returns;
}

void end_product(pqxx::work& t, const std::string& id) {
    t.exec("UPDATE subscriber_mgmt.product_subscription SET status = 'expired' WHERE (id = $1 OR "
           "characteristics->>'includedOf' = $1) AND status = 'active'",
           pqxx::params{id});
}

// A bought product. What was paid stands with it; the bill takes it from there (ADR-0986). False:
// one of the members is no active customer.
bool add_product(pqxx::work& t,
                 const json& request,
                 const std::string& subscriber,
                 const std::string& account) {
    const auto id = "ps-" + request.at("order").get<std::string>();
    const auto& product = request.at("product");
    const auto sharing = product.value("sharing", json::object());
    json characteristics{{"includedOf", id}};
    if (!sharing.empty()) {
        characteristics["sharing"] = sharing;
    }
    if (request.at("action") == "renew") {
        characteristics["networkToTell"] = true; // ADR-1072
    }
    t.exec("INSERT INTO subscriber_mgmt.product_subscription (id, subscriber_id, account_id, "
           "product_offering_id, status, start_date, end_date, characteristics) VALUES ($1, $2, "
           "$3, $4, 'active', $5::timestamptz, $6::timestamptz, $7::jsonb || "
           "jsonb_build_object('oneTimePrice', jsonb_build_object('value', $8::numeric, 'unit', "
           "$9::text)))",
           pqxx::params{id,
                        subscriber,
                        account,
                        request.at("offering").get<std::string>(),
                        product.at("start").get<std::string>(),
                        product.at("end").get<std::string>(),
                        characteristics.dump(),
                        product.at("price").at("value").get<std::string>(),
                        product.at("price").at("unit").get<std::string>()});
    const auto members = sharing.value("members", json::array());
    if (members.empty()) {
        return true;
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
               pqxx::params{id, members.dump()})
            .affected_rows();
    return static_cast<std::size_t>(added) == members.size();
}

} // namespace

CustomerOrders::Outcome CustomerOrders::apply(const json& request) {
    static const std::map<std::string, Transition> kTransitions{
        {"activate", {{}, "active"}},
        {"modify", {{"active", "suspended"}, ""}},
        {"buy", {{"active"}, ""}},
        {"renew", {{"active"}, ""}},
        {"suspend", {{"active"}, "suspended"}},
        {"resume", {{"suspended"}, "active"}},
        {"terminate", {{"active", "suspended"}, "terminated"}},
    };
    const auto action = request.at("action").get<std::string>();
    const auto order = request.at("order").get<std::string>();
    const auto subscriber = request.at("subscriber").get<std::string>();
    const auto transition = kTransitions.find(action);
    if (transition == kTransitions.end() || !subscriber.starts_with("sub-")) {
        return {.status = "rejected", .error = "there is no such action or customer"};
    }
    const auto reason = "order " + order;
    auto lease = pool_.acquire();
    try {
        pqxx::work t(lease.conn());
        t.exec("SET LOCAL lock_timeout = '5s'");
        t.exec("SET LOCAL statement_timeout = '5s'");
        const auto row =
            t.exec("SELECT status, account_id FROM subscriber_mgmt.subscriber WHERE id "
                   "= $1 FOR UPDATE",
                   pqxx::params{subscriber});
        const auto stored = t.exec("SELECT from_status IS NOT NULL FROM "
                                   "subscriber_mgmt.subscriber_lifecycle_event WHERE subscriber_id "
                                   "= $1 AND reason = $2",
                                   pqxx::params{subscriber, reason});
        if (!stored.empty() ||
            (action == "renew" &&
             !t.exec("SELECT 1 FROM subscriber_mgmt.product_subscription WHERE id = $1",
                     pqxx::params{"ps-" + order})
                  .empty())) { // stored before, only the order did not hear of it
            return {.status = "completed",
                    .error = {},
                    .returns = !stored.empty() && stored[0][0].as<bool>()};
        }
        if (action == "activate") {
            const bool returns = activate(t, request, subscriber);
            t.commit();
            return {.status = "completed", .error = {}, .returns = returns};
        }
        const auto from = row.empty() ? std::string("unknown") : row[0][0].as<std::string>();
        if (!transition->second.from.contains(from)) {
            return {.status = "conflict", .error = "the customer is " + from};
        }
        const auto account = row[0][1].as<std::string>();
        const auto to = transition->second.to.empty() ? from : transition->second.to;
        if (action == "modify" || action == "terminate") { // a bought product outlives a modify
            t.exec("UPDATE subscriber_mgmt.product_subscription SET status = 'terminated', "
                   "end_date = now() WHERE subscriber_id = $1 AND status = 'active' AND (end_date "
                   "IS NULL OR $2)",
                   pqxx::params{subscriber, action == "terminate"});
        }
        if (action == "buy" || action == "renew") {
            if (!add_product(t, request, subscriber, account)) {
                return {.status = "rejected", .error = "one of the members is no active customer"};
            }
        }
        if (action == "renew") {
            end_product(t, request.at("after").get<std::string>());
            t.commit();
            return {.status = "completed", .error = {}};
        }
        if (action == "modify") {
            t.exec(
                "INSERT INTO subscriber_mgmt.product_subscription (id, subscriber_id, "
                "account_id, product_offering_id, status) VALUES ($1, $2, $3, $4, 'active')",
                pqxx::params{
                    "ps-" + order, subscriber, account, request.at("offering").get<std::string>()});
        }
        if (action == "terminate") {
            t.exec("UPDATE subscriber_mgmt.resource SET status = 'released', valid_to = now() "
                   "WHERE subscriber_id = $1 AND status = 'active'",
                   pqxx::params{subscriber});
        }
        t.exec("UPDATE subscriber_mgmt.subscriber SET status = $2, updated_at = now() WHERE id = "
               "$1",
               pqxx::params{subscriber, to});
        t.exec("INSERT INTO subscriber_mgmt.subscriber_lifecycle_event (subscriber_id, "
               "from_status, to_status, reason) VALUES ($1, $2, $3, $4)",
               pqxx::params{subscriber, from, to, reason});
        t.commit();
        return {.status = "completed", .error = {}};
    } catch (const pqxx::unique_violation&) {
        return {.status = "conflict", .error = "the number belongs to another customer"};
    } catch (const pqxx::integrity_constraint_violation&) {
        return {.status = "rejected", .error = "there is no such product, segment or payment mode"};
    }
}

std::optional<json> CustomerOrders::customer(const std::string& subscriber) {
    auto lease = pool_.acquire();
    pqxx::nontransaction n(lease.conn());
    const auto rows = n.exec(
        "SELECT s.status, a.account_kind, s.charging_mode, "
        "(SELECT resource_value FROM subscriber_mgmt.resource WHERE subscriber_id = s.id AND "
        " resource_type = 'MSISDN' AND status = 'active' LIMIT 1), "
        "(SELECT product_offering_id FROM subscriber_mgmt.product_subscription WHERE "
        " subscriber_id = s.id AND status = 'active' AND end_date IS NULL "
        " ORDER BY start_date DESC, id DESC LIMIT 1) "
        "FROM subscriber_mgmt.subscriber s JOIN subscriber_mgmt.account a ON a.id = s.account_id "
        "WHERE s.id = $1",
        pqxx::params{subscriber});
    if (rows.empty()) {
        return std::nullopt;
    }
    const auto row = rows[0];
    return std::make_optional(json{{"status", row[0].as<std::string>()},
                                   {"segment", row[1].as<std::string>()},
                                   {"chargingMode", row[2].as<std::string>()},
                                   {"msisdn", row[3].as<std::string>("")},
                                   {"offering", row[4].as<std::string>("")}});
}

bool CustomerOrders::applied(const std::string& subscriber, const std::string& order) {
    auto lease = pool_.acquire();
    pqxx::nontransaction n(lease.conn());
    return !n.exec("SELECT 1 FROM subscriber_mgmt.subscriber_lifecycle_event WHERE subscriber_id = "
                   "$1 AND reason = $2",
                   pqxx::params{subscriber, "order " + order})
                .empty();
}

json CustomerOrders::products_of_orders(const json& orders) {
    auto lease = pool_.acquire();
    pqxx::nontransaction n(lease.conn());
    json out = json::array();
    for (const auto& row : n.exec("SELECT o FROM jsonb_array_elements_text($1::jsonb) o JOIN "
                                  "subscriber_mgmt.product_subscription p ON p.id = 'ps-' || o",
                                  pqxx::params{orders.dump()})) {
        out.push_back(row[0].as<std::string>());
    }
    return out;
}

json CustomerOrders::due(const std::string& step, int most) {
    // ADR-1072: the steps that ask the UDR take customers in any order, so that those it does not
    // take cannot keep the others waiting.
    static const std::map<std::string, std::pair<std::string, std::string>> kWhich{
        {"renew",
         {"p.end_date < now() - interval '1 day'",
          "p.end_date <= now() AND p.characteristics ? 'oneTimePrice' AND "
          "coalesce(p.characteristics->'sharing'->'renew' = 'true'::jsonb, false) ORDER BY "
          "p.end_date"}},
        {"tell",
         {"p.start_date < now() - interval '1 day'",
          "p.characteristics ? 'networkToTell' ORDER BY random()"}},
        {"end",
         {"p.end_date < now() - interval '1 day'",
          "p.end_date <= now() AND p.characteristics ? 'oneTimePrice' AND NOT "
          "coalesce(p.characteristics->'sharing'->'renew' = 'true'::jsonb, false) ORDER BY "
          "random()"}}};
    const auto& [overdue, which] = kWhich.at(step);
    auto lease = pool_.acquire();
    pqxx::nontransaction n(lease.conn());
    json out = json::array();
    for (const auto& row : n.exec(
             "SELECT p.id, p.subscriber_id, r.resource_value, " + overdue +
                 " FROM subscriber_mgmt.product_subscription p JOIN subscriber_mgmt.resource r ON "
                 "r.subscriber_id = p.subscriber_id AND r.resource_type = 'SUPI' AND r.status = "
                 "'active' WHERE p.status = 'active' AND " +
                 which + " LIMIT $1",
             pqxx::params{most})) {
        out.push_back({{"product", row[0].as<std::string>()},
                       {"subscriber", row[1].as<std::string>()},
                       {"supi", row[2].as<std::string>()},
                       {"overdue", row[3].as<bool>()}});
    }
    return out;
}

std::optional<json> CustomerOrders::product(const std::string& id) {
    auto lease = pool_.acquire();
    pqxx::nontransaction n(lease.conn());
    // A renewal follows without a gap, unless the product ended long ago.
    const auto rows = n.exec(
        "SELECT p.product_offering_id, coalesce(p.characteristics->'sharing', '{}')::text, "
        "p.account_id, s.status, s.charging_mode, CASE WHEN p.end_date > now() - interval '1 hour' "
        "THEN to_char(p.end_date" +
            kUtc +
            " END FROM subscriber_mgmt.product_subscription p JOIN subscriber_mgmt.subscriber s ON "
            "s.id = p.subscriber_id WHERE p.id = $1 AND p.status = 'active'",
        pqxx::params{id});
    if (rows.empty()) {
        return std::nullopt;
    }
    const auto row = rows[0];
    json out{{"offering", row[0].as<std::string>()},
             {"sharing", json::parse(row[1].as<std::string>())},
             {"account", row[2].as<std::string>()},
             {"status", row[3].as<std::string>()},
             {"chargingMode", row[4].as<std::string>()}};
    if (!row[5].is_null()) {
        out["next"] = row[5].as<std::string>();
    }
    return std::make_optional(std::move(out));
}

void CustomerOrders::mark(const std::string& id, const std::string& what) {
    auto lease = pool_.acquire();
    pqxx::work t(lease.conn());
    if (what == "ended") {
        end_product(t, id);
    } else if (what == "told") {
        t.exec("UPDATE subscriber_mgmt.product_subscription SET characteristics = characteristics "
               "- 'networkToTell' WHERE id = $1",
               pqxx::params{id});
    } else {
        t.exec("UPDATE subscriber_mgmt.product_subscription SET characteristics = "
               "jsonb_set(characteristics, '{sharing,renew}', 'false') WHERE id = $1",
               pqxx::params{id});
    }
    t.commit();
}

json CustomerOrders::purchases(const std::string& subscriber) {
    auto lease = pool_.acquire();
    pqxx::nontransaction n(lease.conn());
    json out = json::array();
    for (const auto& row :
         n.exec("SELECT product_offering_id, characteristics->>'includedOf', to_char(end_date AT "
                "TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') FROM "
                "subscriber_mgmt.product_subscription WHERE subscriber_id = $1 AND status = "
                "'active' AND end_date > now() AND characteristics ? 'includedOf' ORDER BY "
                "end_date",
                pqxx::params{subscriber})) {
        out.push_back({{"offering", row[0].as<std::string>()},
                       {"purchase", row[1].as<std::string>()},
                       {"end", row[2].as<std::string>()}});
    }
    return out;
}

void add_customer_order_routes(sbi_core::http2::Server& server, CustomerOrders& orders) {
    const std::string root = "/internal-customer/v1";
    const auto problem = [](int status, const char* title, const std::string& why) {
        return sbi_core::http2::problem_response(status, title, why, std::nullopt);
    };
    const auto not_there = [problem] { return problem(404, "Not Found", "there is none"); };
    const auto with_body = [problem](auto work) {
        return [problem, work](const Request& req) -> Response {
            try {
                return work(json::parse(req.body));
            } catch (const json::exception&) {
                return problem(400, "Bad Request", "the request is not understood");
            }
        };
    };
    server.add_route("POST", root + "/order", with_body([&orders, problem](const json& body) {
                         const auto done = orders.apply(body);
                         return done.status == "completed"
                                    ? Response::json(200, json{{"returns", done.returns}}.dump())
                                : done.status == "conflict"
                                    ? problem(409, "Conflict", done.error)
                                    : problem(400, "Bad Request", done.error);
                     }));
    server.add_route("POST", root + "/order/products", with_body([&orders](const json& body) {
                         return Response::json(200, orders.products_of_orders(body).dump());
                     }));
    server.add_route("GET",
                     root + "/customer/{subscriber}/order/{order}",
                     [&orders, not_there](const Request& req) {
                         return orders.applied(req.path_params.at("subscriber"),
                                               req.path_params.at("order"))
                                    ? Response::json(200, "{}")
                                    : not_there();
                     });
    server.add_route(
        "GET", root + "/customer/{subscriber}", [&orders, not_there](const Request& req) {
            const auto customer = orders.customer(req.path_params.at("subscriber"));
            return customer.has_value() ? Response::json(200, customer->dump()) : not_there();
        });
    server.add_route(
        "GET", root + "/customer/{subscriber}/purchases", [&orders](const Request& req) {
            return Response::json(200, orders.purchases(req.path_params.at("subscriber")).dump());
        });
    for (const auto& [step, most] : {std::pair<std::string, int>{"renew", 1000},
                                     {"tell", 100}, // the UDR takes most of the time
                                     {"end", 100}}) {
        server.add_route("GET", root + "/due/" + step, [&orders, step, most](const Request&) {
            return Response::json(200, orders.due(step, most).dump());
        });
    }
    server.add_route("GET", root + "/product/{id}", [&orders, not_there](const Request& req) {
        const auto product = orders.product(req.path_params.at("id"));
        return product.has_value() ? Response::json(200, product->dump()) : not_there();
    });
    for (const std::string what : {"ended", "told", "not-renewed"}) {
        server.add_route(
            "POST", root + "/product/{id}/" + what, [&orders, what](const Request& req) {
                orders.mark(req.path_params.at("id"), what);
                return Response::json(200, "{}");
            });
    }
}

} // namespace subscriber_management
