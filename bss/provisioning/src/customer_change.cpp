// ADR-0876: orders that change a customer who exists -- modify (another product), buy, suspend,
// resume, terminate. Same saga as the activation (ADR-0382): a task in the charging database, then
// one at the UDR; a repeat of the order finishes what is not done and never does a task twice.

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <exception>
#include <map>
#include <mutex>
#include <pqxx/pqxx>
#include <regex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

#include "included_amounts.hpp"
#include "provisioning_store.hpp"

namespace provisioning {

using nlohmann::json;

namespace {

struct Transition {
    std::set<std::string> from;
    std::string to; // empty: the status stays
    const char* order_action;
};

// TMF622 has the actions add, modify and delete; suspend and resume are changes to it.
const std::map<std::string, Transition>& transitions() {
    static const std::map<std::string, Transition> table{
        {"modify", {{"active", "suspended"}, "", "modify"}},
        {"buy", {{"active"}, "", "add"}},
        {"suspend", {{"active"}, "suspended", "modify"}},
        {"resume", {{"suspended"}, "active", "modify"}},
        {"terminate", {{"active", "suspended"}, "terminated", "delete"}},
    };
    return table;
}

std::string text(const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

ProvisionResult refused(ProvisionResult r, const char* status, std::string why) {
    r.status = status;
    r.error = std::move(why);
    return r;
}

std::string event_reason(const std::string& order_id) {
    return "order " + order_id;
}

// Why a product cannot be bought again. Anything else that fails is no reason to end it.
struct NotRenewable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// ADR-0986: the price from the balance (prepaid) and the product, in one transaction. What was paid
// stands with the product; the bill takes it from there.
template <typename Product>
void pay_and_add(pqxx::work& t,
                 const ProvisionResult& r,
                 const std::string& account_id,
                 const std::string& offering,
                 const std::optional<Product>& product,
                 const json& sharing,
                 const std::string& after = "") { // the product that this one follows
    if (!product.has_value()) {
        throw NotRenewable("the product is not sold for a time any more");
    }
    const bool prepaid =
        t.exec("SELECT charging_mode = 'PREPAID' FROM subscriber_mgmt.subscriber WHERE id = $1",
               pqxx::params{r.subscriber_id})
            .one_row()[0]
            .template as<bool>();
    if (prepaid) {
        const auto paid =
            t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = remaining_value_amount "
                   "- $2::numeric, updated_at = now() WHERE id = $1 AND ($2::numeric = 0 OR "
                   "(remaining_value_amount >= $2::numeric AND remaining_value_unit = $3))",
                   pqxx::params{r.supi, product->price, product->unit});
        if (paid.affected_rows() != 1) {
            throw NotRenewable("the balance does not cover the price of the product");
        }
        t.exec(
            "INSERT INTO balance_mgmt.adjust_balance (id, description, bucket_id, "
            "party_account_id, reason, amount_value, amount_units, status, usage_type) VALUES "
            "($1, $2, $3, $4, 'product bought', -($5::numeric), $6, 'completed', 'monetary')",
            pqxx::params{r.order_id, offering, r.supi, account_id, product->price, product->unit});
    }
    t.exec(
        "INSERT INTO subscriber_mgmt.product_subscription (id, subscriber_id, account_id, "
        "product_offering_id, status, start_date, end_date, characteristics) SELECT $1, $2, $3, "
        "$4, 'active', s.at, s.at + make_interval(mins => CASE $6 WHEN 'minutes' THEN $5::int WHEN "
        "'hours' THEN $5::int * 60 WHEN 'days' THEN $5::int * 1440 ELSE $5::int * 10080 END), "
        "jsonb_build_object('oneTimePrice', jsonb_build_object('value', $7::numeric, 'unit', "
        "$8::text), 'includedOf', $1::text) || $9::jsonb FROM (SELECT coalesce((SELECT end_date "
        "FROM subscriber_mgmt.product_subscription WHERE id = $10 AND end_date > now() - "
        "interval '1 hour'), now()) AS at) s",
        pqxx::params{"ps-" + r.order_id,
                     r.subscriber_id,
                     account_id,
                     offering,
                     product->amount,
                     product->duration,
                     product->price,
                     product->unit,
                     (sharing.empty() ? json::object() : json{{"sharing", sharing}}).dump(),
                     after});
    add_included(t, "ps-" + r.order_id, offering, sharing);
}

void end_purchase(pqxx::work& t, const std::string& purchase) {
    t.exec("UPDATE subscriber_mgmt.product_subscription SET status = 'expired' WHERE (id = $1 OR "
           "characteristics->>'includedOf' = $1) AND status = 'active'",
           pqxx::params{purchase});
}

} // namespace

std::optional<ProvisioningStore::Customer>
ProvisioningStore::customer(const std::string& subscriber_id) {
    auto lease = charging_->acquire();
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
        pqxx::params{subscriber_id});
    if (rows.empty()) {
        return std::nullopt;
    }
    const auto row = rows[0];
    return Customer{.status = row[0].as<std::string>(),
                    .segment = row[1].as<std::string>(),
                    .charging_mode = row[2].as<std::string>(),
                    .msisdn = row[3].as<std::string>(""),
                    .offering = row[4].as<std::string>("")};
}

bool ProvisioningStore::bss_applied(const std::string& subscriber_id, const std::string& order_id) {
    auto lease = charging_->acquire();
    pqxx::nontransaction n(lease.conn());
    return !n.exec("SELECT 1 FROM subscriber_mgmt.subscriber_lifecycle_event WHERE subscriber_id = "
                   "$1 AND reason = $2",
                   pqxx::params{subscriber_id, event_reason(order_id)})
                .empty();
}

std::optional<ProvisioningStore::TimedProduct>
ProvisioningStore::timed_product(const std::string& offering) {
    auto lease = charging_->acquire();
    pqxx::nontransaction n(lease.conn());
    const auto rows = n.exec(
        "SELECT t.duration_amount, lower(t.duration_units), "
        "coalesce(sum(p.price_value) FILTER (WHERE lower(p.price_type) = 'onetime'), 0)::text, "
        "coalesce(min(p.price_unit) FILTER (WHERE lower(p.price_type) = 'onetime'), ''), "
        "count(DISTINCT p.price_unit) FILTER (WHERE lower(p.price_type) = 'onetime') "
        "FROM product_catalog.product_offering o JOIN product_catalog.offering_term t ON "
        "t.offering_id = o.id LEFT JOIN product_catalog.offering_price_ref f ON f.offering_id = "
        "o.id LEFT JOIN product_catalog.product_offering_price p ON p.id = f.price_id WHERE o.id = "
        "$1 AND o.lifecycle_status = 'Active' AND o.is_sellable GROUP BY t.id, t.duration_amount, "
        "t.duration_units",
        pqxx::params{offering});
    static const std::map<std::string, std::string> kUnits{{"minute", "minutes"},
                                                           {"minutes", "minutes"},
                                                           {"hour", "hours"},
                                                           {"hours", "hours"},
                                                           {"day", "days"},
                                                           {"days", "days"},
                                                           {"week", "weeks"},
                                                           {"weeks", "weeks"}};
    if (rows.size() != 1 || rows[0][4].as<int>() > 1) { // one term, one currency
        return std::nullopt;
    }
    const auto unit = kUnits.find(rows[0][1].as<std::string>(""));
    const int amount = rows[0][0].as<int>(0);
    if (unit == kUnits.end() || amount <= 0) {
        return std::nullopt;
    }
    return TimedProduct{.price = rows[0][2].as<std::string>(),
                        .unit = rows[0][3].as<std::string>(),
                        .amount = amount,
                        .duration = unit->second};
}

std::string ProvisioningStore::cannot_pay(const std::string& supi,
                                          const Customer& customer,
                                          const TimedProduct& product) {
    if (customer.charging_mode == "POSTPAID") {
        return {}; // on the bill
    }
    auto lease = charging_->acquire();
    pqxx::nontransaction n(lease.conn());
    const auto rows = n.exec("SELECT $2::numeric = 0 OR (remaining_value_amount >= $2::numeric AND "
                             "remaining_value_unit = $3) FROM balance_mgmt.bucket WHERE id = $1",
                             pqxx::params{supi, product.price, product.unit});
    return !rows.empty() && rows[0][0].as<bool>(false)
               ? std::string()
               : "the balance does not cover the price of the product";
}

void ProvisioningStore::change_bss(const ProvisionResult& r,
                                   const std::string& action,
                                   const std::string& offering,
                                   const json& sharing) {
    const auto& transition = transitions().at(action);
    const auto product = action == "buy" ? timed_product(offering) : std::nullopt;
    auto lease = charging_->acquire();
    pqxx::work t(lease.conn());
    const auto status =
        t.exec("SELECT status, account_id FROM subscriber_mgmt.subscriber WHERE id = $1 FOR UPDATE",
               pqxx::params{r.subscriber_id})
            .one_row();
    if (!t.exec("SELECT 1 FROM subscriber_mgmt.subscriber_lifecycle_event WHERE subscriber_id = $1 "
                "AND reason = $2",
                pqxx::params{r.subscriber_id, event_reason(r.order_id)})
             .empty()) {
        return; // stored before, only the order did not hear of it
    }
    const auto from = status[0].as<std::string>();
    if (!transition.from.contains(from)) {
        throw std::runtime_error("the customer is " + from);
    }
    const auto to = transition.to.empty() ? from : transition.to;
    if (action == "modify" || action == "terminate") { // a bought product outlives a modify
        t.exec("UPDATE subscriber_mgmt.product_subscription SET status = 'terminated', end_date = "
               "now() WHERE subscriber_id = $1 AND status = 'active' AND (end_date IS NULL OR $2)",
               pqxx::params{r.subscriber_id, action == "terminate"});
    }
    if (action == "buy") {
        pay_and_add(t, r, status[1].as<std::string>(), offering, product, sharing);
    }
    if (action == "modify") {
        t.exec("INSERT INTO subscriber_mgmt.product_subscription (id, subscriber_id, account_id, "
               "product_offering_id, status) VALUES ($1, $2, $3, $4, 'active')",
               pqxx::params{
                   "ps-" + r.order_id, r.subscriber_id, status[1].as<std::string>(), offering});
    }
    if (action == "terminate") {
        t.exec("UPDATE subscriber_mgmt.resource SET status = 'released', valid_to = now() WHERE "
               "subscriber_id = $1 AND status = 'active'",
               pqxx::params{r.subscriber_id});
    }
    t.exec("UPDATE subscriber_mgmt.subscriber SET status = $2, updated_at = now() WHERE id = $1",
           pqxx::params{r.subscriber_id, to});
    t.exec("INSERT INTO subscriber_mgmt.subscriber_lifecycle_event (subscriber_id, from_status, "
           "to_status, reason) VALUES ($1, $2, $3, $4)",
           pqxx::params{r.subscriber_id, from, to, event_reason(r.order_id)});
    t.commit();
}

tl::expected<json, std::string> ProvisioningStore::change_udr(const ProvisionResult& r,
                                                              const std::string& action) {
    const auto answer = [](const auto& outcome) -> tl::expected<json, std::string> {
        if (!outcome.has_value()) {
            return tl::unexpected(outcome.error().message);
        }
        json out{{"httpStatus", outcome->http_status}};
        if (!outcome->profile_key.empty()) {
            out["networkProfile"] = outcome->profile_key;
        }
        return out;
    };
    if (action == "terminate") {
        return answer(udr_.remove(r.supi));
    }
    // The documents are written whole, from what the charging database now says.
    const auto now = customer(r.subscriber_id);
    if (!now.has_value()) {
        return tl::unexpected(std::string("the customer is gone"));
    }
    const auto profile = network_profile(now->offering);
    if (profile.empty()) {
        return tl::unexpected("no network profile for offering '" + now->offering + "'");
    }
    const bool suspended = now->status == "suspended";
    return answer(udr_.provision_network(r.supi, now->msisdn, profile, suspended, suspended));
}

// ADR-1072: `work` for each of `items`, several at a time; an error is the caller's first one.
template <typename T, typename F>
static void at_the_same_time(const std::vector<T>& items, std::size_t workers, const F& work) {
    std::atomic<std::size_t> next{0};
    std::mutex mutex;
    std::exception_ptr error;
    {
        std::vector<std::jthread> running;
        for (std::size_t n = 0; n < std::min(workers, items.size()); ++n) {
            running.emplace_back([&] {
                try {
                    for (auto at = next++; at < items.size(); at = next++) {
                        work(items[at]);
                    }
                } catch (...) {
                    const std::lock_guard lock(mutex);
                    if (!error) {
                        error = std::current_exception();
                    }
                }
            });
        }
    }
    if (error) {
        std::rethrow_exception(error);
    }
}

std::vector<ProvisioningStore::Ended> ProvisioningStore::products_to(Step step, std::size_t most) {
    // ADR-1072: the steps that ask the UDR take customers in any order, so that those it does not
    // take cannot keep the others waiting.
    static const std::map<Step, std::string> kWhich{
        {Step::Renew,
         "p.end_date < now() - interval '1 day' FROM %s AND p.end_date <= now() AND "
         "p.characteristics ? 'oneTimePrice' AND coalesce(p.characteristics->'sharing'->'renew' = "
         "'true'::jsonb, false) ORDER BY p.end_date"},
        {Step::TellOfRenewal,
         "p.start_date < now() - interval '1 day' FROM %s AND p.characteristics ? 'networkToTell' "
         "ORDER BY random()"},
        {Step::End,
         "p.end_date < now() - interval '1 day' FROM %s AND p.end_date <= now() AND "
         "p.characteristics ? 'oneTimePrice' AND NOT coalesce(p.characteristics->'sharing'->"
         "'renew' = 'true'::jsonb, false) ORDER BY random()"}};
    std::string which = kWhich.at(step);
    which.replace(which.find("%s"),
                  2,
                  "subscriber_mgmt.product_subscription p JOIN subscriber_mgmt.resource r ON "
                  "r.subscriber_id = p.subscriber_id AND r.resource_type = 'SUPI' AND r.status = "
                  "'active' WHERE p.status = 'active'");
    auto lease = charging_->acquire();
    pqxx::nontransaction n(lease.conn());
    std::vector<Ended> out;
    for (const auto& row :
         n.exec("SELECT p.id, p.subscriber_id, r.resource_value, " + which + " LIMIT $1",
                pqxx::params{most})) {
        Ended one{.product = row[0].as<std::string>(), .overdue = row[3].as<bool>(), .who = {}};
        one.who.subscriber_id = row[1].as<std::string>();
        one.who.supi = row[2].as<std::string>();
        out.push_back(std::move(one));
    }
    return out;
}

// One order of a customer runs after the other. False: another instance did it, or the customer
// left.
bool ProvisioningStore::with_the_customer(const Ended& one, const std::function<void()>& work) {
    auto lock = locks_->acquire();
    pqxx::work one_at_a_time(lock.conn());
    one_at_a_time.exec("SELECT pg_advisory_xact_lock(hashtextextended($1, 0))",
                       pqxx::params{one.who.supi});
    {
        auto lease = charging_->acquire();
        pqxx::nontransaction n(lease.conn());
        if (n.exec("SELECT 1 FROM subscriber_mgmt.product_subscription WHERE id = $1 AND status = "
                   "'active'",
                   pqxx::params{one.product})
                .empty()) {
            return false;
        }
    }
    work();
    return true;
}

std::size_t ProvisioningStore::end_expired_products() {
    constexpr std::size_t kRenewAtOnce = 1000;
    constexpr std::size_t kTellAtOnce = 100; // the UDR takes most of the time
    std::atomic<std::size_t> done{0};

    // ADR-1072: all renewals first, in the database only. Until then a customer has no package and
    // pays the price of their own product.
    const auto to_renew = products_to(Step::Renew, kRenewAtOnce);
    at_the_same_time(to_renew, ending_workers_, [&](const Ended& one) {
        with_the_customer(one, [&] {
            switch (renew(one.product)) {
                case Renewal::Done:
                    ++done;
                    break;
                case Renewal::Refused:
                    do_not_renew(one.product); // it is ended below
                    break;
                case Renewal::TryAgain:
                    if (one.overdue) {
                        do_not_renew(one.product);
                    }
                    break;
            }
        });
    });
    if (to_renew.size() == kRenewAtOnce && done > 0) {
        return done; // there are more; the network can wait for them
    }

    // Writes the UDR, so that the SMF ends the open sessions. False: to be tried again.
    const auto told = [this](const Ended& one, const char* what) {
        const auto outcome = change_udr(one.who, "buy");
        if (!outcome.has_value()) {
            spdlog::warn("provisioning: the network did not hear of the {} of product {} of {}, "
                         "{}: {}",
                         what,
                         one.product,
                         one.who.supi,
                         one.overdue ? "given up" : "tried again",
                         outcome.error());
        }
        return outcome.has_value() || one.overdue;
    };

    // Sessions that began between the end and the renewal go on at the price they have until the
    // SMF ends them. The package is there whether the UDR hears of it or not.
    at_the_same_time(
        products_to(Step::TellOfRenewal, kTellAtOnce), ending_workers_, [&](const Ended& one) {
            with_the_customer(one, [&] {
                if (told(one, "renewal")) {
                    auto lease = charging_->acquire();
                    pqxx::work t(lease.conn());
                    t.exec("UPDATE subscriber_mgmt.product_subscription SET characteristics = "
                           "characteristics - 'networkToTell' WHERE id = $1",
                           pqxx::params{one.product});
                    t.commit();
                    ++done;
                }
            });
        });

    // The CHF grants nothing from an ended product any more. After a day it is closed even if the
    // UDR did not hear of it.
    at_the_same_time(products_to(Step::End, kTellAtOnce), ending_workers_, [&](const Ended& one) {
        with_the_customer(one, [&] {
            if (told(one, "end")) {
                auto lease = charging_->acquire();
                pqxx::work t(lease.conn());
                end_purchase(t, one.product);
                t.commit();
                ++done;
            }
        });
    });
    return done;
}

void ProvisioningStore::do_not_renew(const std::string& purchase) {
    auto lease = charging_->acquire();
    pqxx::work t(lease.conn());
    t.exec("UPDATE subscriber_mgmt.product_subscription SET characteristics = "
           "jsonb_set(characteristics, '{sharing,renew}', 'false') WHERE id = $1",
           pqxx::params{purchase});
    t.commit();
}

ProvisioningStore::Renewal ProvisioningStore::renew(const std::string& purchase) {
    try {
        ProvisionResult r;
        std::string offering;
        std::string account;
        json sharing;
        {
            auto lease = charging_->acquire();
            pqxx::nontransaction n(lease.conn());
            const auto row =
                n.exec("SELECT p.product_offering_id, coalesce(p.characteristics->'sharing', "
                       "'{}')::text, p.subscriber_id, p.account_id, s.status, (SELECT "
                       "resource_value FROM subscriber_mgmt.resource WHERE subscriber_id = s.id "
                       "AND resource_type = 'SUPI' AND status = 'active' LIMIT 1) FROM "
                       "subscriber_mgmt.product_subscription p JOIN subscriber_mgmt.subscriber s "
                       "ON s.id = p.subscriber_id WHERE p.id = $1",
                       pqxx::params{purchase})
                    .one_row();
            offering = row[0].as<std::string>();
            sharing = json::parse(row[1].as<std::string>());
            r.subscriber_id = row[2].as<std::string>();
            account = row[3].as<std::string>();
            r.supi = row[5].as<std::string>("");
            if (row[4].as<std::string>() != "active" || r.supi.empty()) {
                return Renewal::Refused;
            }
        }
        // ps-ord-<key>, ps-ord-<key>.r2, ps-ord-<key>.r3, ...
        const int number = sharing.value("number", 1) + 1;
        const auto first = sharing.value("first", purchase.substr(3));
        r.order_id = first + ".r" + std::to_string(number);
        sharing["number"] = number;
        sharing["first"] = first;
        const auto product = timed_product(offering);
        auto lease = charging_->acquire();
        pqxx::work t(lease.conn());
        pay_and_add(t, r, account, offering, product, sharing, purchase);
        end_purchase(t, purchase);
        t.exec("UPDATE subscriber_mgmt.product_subscription SET characteristics = characteristics "
               "|| '{\"networkToTell\": true}' WHERE id = $1",
               pqxx::params{"ps-" + r.order_id});
        t.commit();
        return Renewal::Done;
    } catch (const NotRenewable& e) {
        spdlog::warn("provisioning: the product {} is not renewed: {}", purchase, e.what());
        return Renewal::Refused;
    } catch (const std::exception& e) { // the database or its connections, not the customer
        spdlog::warn("provisioning: the renewal of {} is tried again: {}", purchase, e.what());
        return Renewal::TryAgain;
    }
}

ProvisionResult ProvisioningStore::change_customer(const json& request) {
    static const std::regex kImsiSupi("^imsi-[0-9]{5,15}$");
    static const std::regex kKey("^[A-Za-z0-9._-]{1,128}$");
    ProvisionResult r;
    const auto key = text(request, "idempotencyKey");
    const auto action = text(request, "action");
    const auto offering = text(request, "productOfferingId");
    const auto reason = text(request, "reason");
    r.supi = text(request, "supi");
    if (!std::regex_match(r.supi, kImsiSupi)) {
        return refused(r, "rejected", "supi must be imsi-<5..15 digits>");
    }
    if (!std::regex_match(key, kKey)) {
        return refused(r, "rejected", "idempotencyKey is required, 1..128 of A-Z a-z 0-9 . _ -");
    }
    const auto transition = transitions().find(action);
    if (transition == transitions().end()) {
        return refused(r, "rejected", "action must be modify, buy, suspend, resume or terminate");
    }
    const bool with_product = action == "modify" || action == "buy";
    if (with_product == offering.empty()) {
        return refused(r,
                       "rejected",
                       with_product ? "productOfferingId is required to " + action
                                    : "productOfferingId is only for modify and buy");
    }
    if (const auto why = check_sharing(request); !why.empty()) {
        return refused(r, "rejected", why);
    }
    if (action != "buy" && (request.contains("members") || request.contains("renew"))) {
        return refused(r, "rejected", "members and renew are only for buy");
    }
    if (reason.size() > 500) {
        return refused(r, "rejected", "reason must not be longer than 500 characters");
    }
    const auto digits = r.supi.substr(5);
    r.order_id = "ord-" + key;
    r.customer_account_id = "acc-" + digits;
    r.subscriber_id = "sub-" + digits;

    auto lock = locks_->acquire();
    pqxx::work one_at_a_time(lock.conn());
    one_at_a_time.exec("SELECT pg_advisory_xact_lock(hashtextextended($1, 0))",
                       pqxx::params{r.supi});

    const auto known = customer(r.subscriber_id);
    if (!known.has_value()) {
        return refused(r, "notFound", "no customer with this supi");
    }
    r.msisdn = known->msisdn;
    json sharing = json::object(); // ADR-1006
    for (const char* key_of_it : {"members", "memberLimits", "renew"}) {
        if (const auto it = request.find(key_of_it); it != request.end()) {
            sharing[key_of_it] = *it;
        }
    }
    json payload{{"supi", r.supi}, {"action", action}, {"offeringId", offering}};
    if (!sharing.empty()) {
        payload["sharing"] = sharing;
    }
    const std::string bss_task = "task-bss-" + r.order_id;
    const std::string udr_task = "task-udr-" + r.order_id;
    {
        auto lease = orch_->acquire();
        pqxx::work o(lease.conn());
        const auto before =
            o.exec("SELECT p.state, (SELECT request_payload::text FROM "
                   "orchestration.provisioning_task WHERE id = $2), EXISTS (SELECT 1 FROM "
                   "orchestration.product_order n WHERE n.account_id = p.account_id AND "
                   "n.order_date > p.order_date) FROM orchestration.product_order p WHERE p.id = "
                   "$1 FOR UPDATE",
                   pqxx::params{r.order_id, bss_task});
        if (!before.empty()) {
            if (json::parse(before[0][1].as<std::string>("null")) != payload) {
                return refused(r, "conflict", "this idempotencyKey belongs to another order");
            }
            const auto state = before[0][0].as<std::string>();
            if (state != "completed" && before[0][2].as<bool>()) {
                o.exec("UPDATE orchestration.product_order SET state = 'cancelled', updated_at = "
                       "now() WHERE id = $1",
                       pqxx::params{r.order_id});
                o.commit();
                return refused(
                    r, "conflict", "a newer order for this customer exists; this one is cancelled");
            }
        } else {
            if (!transition->second.from.contains(known->status)) {
                return refused(r, "conflict", "the customer is " + known->status);
            }
            if (action == "modify" && offering == known->offering) {
                return refused(r, "conflict", "the customer has this product already");
            }
            if (action == "buy") {
                const auto product = timed_product(offering);
                if (!product.has_value()) {
                    return refused(r,
                                   "rejected",
                                   "productOfferingId is not sold for a time: it needs a term and "
                                   "must be active");
                }
                if (const auto why = cannot_pay(r.supi, *known, *product); !why.empty()) {
                    return refused(r, "conflict", why);
                }
            }
            // The SIM keys come with the activation only: without it there is nothing to change.
            const auto activation =
                o.exec("SELECT p.id, p.state FROM orchestration.product_order p JOIN "
                       "orchestration.product_order_item i ON i.product_order_id = p.id WHERE "
                       "p.account_id = $1 AND i.action = 'add' AND i.characteristics->>'change' "
                       "IS NULL ORDER BY p.order_date DESC LIMIT 1",
                       pqxx::params{r.customer_account_id});
            if (!activation.empty() && activation[0][1].as<std::string>() != "completed") {
                return refused(r,
                               "conflict",
                               "the activation " + activation[0][0].as<std::string>() +
                                   " is not finished; send it again first");
            }
            o.exec(
                "INSERT INTO orchestration.product_order (id, state, customer_id, account_id, "
                "channel, note, order_date) VALUES ($1, 'inProgress', $2, $2, 'gui', $3::jsonb, "
                "clock_timestamp())",
                pqxx::params{
                    r.order_id,
                    r.customer_account_id,
                    (reason.empty() ? json::array() : json::array({{{"text", reason}}})).dump()});
            o.exec("INSERT INTO orchestration.product_order_item (id, product_order_id, action, "
                   "product_offering_id, segment, charging_mode, characteristics) VALUES ($1, $2, "
                   "$3, $4, $5, $6, $7::jsonb)",
                   pqxx::params{"oi-" + r.order_id,
                                r.order_id,
                                transition->second.order_action,
                                with_product ? offering : known->offering,
                                known->segment,
                                known->charging_mode,
                                json{{"change", action}}.dump()});
            o.exec(
                "INSERT INTO orchestration.service_order (id, product_order_id, order_item_id, "
                "state, service_spec, subscriber_id) VALUES ($1, $2, $3, 'inProgress', "
                "'mobile-line', $4)",
                pqxx::params{"so-" + r.order_id, r.order_id, "oi-" + r.order_id, r.subscriber_id});
            for (const auto& [id, node] :
                 {std::pair{bss_task, "bss-charging"}, std::pair{udr_task, "udr-subscription"}}) {
                o.exec("INSERT INTO orchestration.provisioning_task (id, product_order_id, node, "
                       "op, idempotency_key, request_payload) VALUES ($1, $2, $3, $4, $1, "
                       "$5::jsonb)",
                       pqxx::params{id, r.order_id, node, action, payload.dump()});
            }
        }
        o.commit();
    }

    // The charging database first: a session that starts because of the change at the UDR finds the
    // new product and price there.
    if (!task_done(bss_task)) {
        try {
            change_bss(r, action, offering, sharing);
            record_task(bss_task, true, json::object(), "");
        } catch (const std::exception& e) {
            record_task(bss_task, false, json::object(), e.what());
        }
    }
    if (task_done(bss_task) && !task_done(udr_task)) {
        const auto outcome = change_udr(r, action);
        record_task(udr_task,
                    outcome.has_value(),
                    outcome.value_or(json::object()),
                    outcome.has_value() ? std::string() : outcome.error());
    }
    finish_order(r);
    return r;
}

} // namespace provisioning
