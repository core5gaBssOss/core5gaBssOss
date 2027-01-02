// ADR-0876: orders that change a customer who exists -- modify (another product), buy, suspend,
// resume, terminate. Same saga as the activation (ADR-0382): a task at the owners of customers
// and balances (ADR-1084), then one at the UDR; a repeat of the order finishes what is not done and
// never does a task twice.

#include "sbi_core/uri.hpp"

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

// A definite refusal by an owner. Nothing of the order is there.
struct Refused : std::runtime_error {
    bool for_good; // the customer cannot pay, or has left: it makes no sense to ask again
    Refused(const std::string& why, bool good) : std::runtime_error(why), for_good(good) {}
};

std::string path(const std::string& part) {
    return "/" + sbi_core::uri::encode_path_segment(part);
}

} // namespace

std::optional<ProvisioningStore::Customer>
ProvisioningStore::customer(const std::string& subscriber_id) {
    const auto reply = owners_.customers.ask("GET", "/customer" + path(subscriber_id));
    if (!reply.ok) {
        return std::nullopt;
    }
    const auto& c = reply.body;
    return Customer{.status = c.at("status").get<std::string>(),
                    .segment = c.at("segment").get<std::string>(),
                    .charging_mode = c.at("chargingMode").get<std::string>(),
                    .msisdn = c.at("msisdn").get<std::string>(),
                    .offering = c.at("offering").get<std::string>()};
}

bool ProvisioningStore::bss_applied(const std::string& subscriber_id, const std::string& order_id) {
    return owners_.customers
        .ask("GET", "/customer" + path(subscriber_id) + "/order" + path(order_id))
        .ok;
}

// What the balance management is to do for a purchase (ADR-1084).
json ProvisioningStore::purchase_request(const ProvisionResult& r,
                                         const std::string& offering,
                                         const ProductCatalog::Product& product,
                                         bool prepaid,
                                         const json& sharing) {
    if (!product.included_error.empty()) {
        throw std::runtime_error(product.included_error);
    }
    json out{{"order", r.order_id},
             {"balance", r.supi},
             {"account", r.customer_account_id},
             {"offering", offering},
             {"prepaid", prepaid},
             {"price", {{"value", product.timed->price}, {"unit", product.timed->unit}}},
             {"amount", product.timed->amount},
             {"duration", product.timed->duration},
             {"included", json::array()}};
    for (const auto& [name, amount] : product.included) {
        // Whole octets, seconds or units again, as the catalogue's words for them.
        const bool octets = amount.kind == bss_sid::IncludedAmount::Kind::kOctets;
        out["included"].push_back(
            {{"name", name},
             {"amount", octets ? amount.amount / 1e6 : amount.amount},
             {"unit",
              octets                                                   ? "MB"
              : amount.kind == bss_sid::IncludedAmount::Kind::kSeconds ? "SEC"
                                                                       : "UNIT"}});
    }
    for (const char* key : {"members", "memberLimits"}) {
        if (const auto it = sharing.find(key); it != sharing.end()) {
            out[key] = *it;
        }
    }
    return out;
}

// The money and the included amounts first, then the product. When the customer does not get it,
// the money goes back: here, or later in settle_purchases() if this program ends in between.
void ProvisioningStore::purchase(const json& balance_request, json customer_request) {
    const auto bought = owners_.balances.ask("POST", "/purchase", balance_request);
    if (!bought.ok) {
        throw Refused(bought.why, bought.status == 409);
    }
    customer_request["product"]["start"] = bought.body.at("start");
    customer_request["product"]["end"] = bought.body.at("end");
    customer_request["product"]["price"] = balance_request.at("price");
    const auto has = owners_.customers.ask("POST", "/order", customer_request);
    if (!has.ok) {
        const auto& order = balance_request.at("order").get_ref<const std::string&>();
        try {
            owners_.balances.ask("POST", "/purchase" + path(order) + "/undo");
        } catch (const Unavailable& e) {
            spdlog::warn(
                "provisioning: the money of order {} goes back later: {}", order, e.what());
        }
        throw Refused(has.why, has.status == 409);
    }
}

std::size_t ProvisioningStore::settle_purchases(std::chrono::seconds older_than) {
    const auto open =
        owners_.balances.ask("GET", "/purchase?olderThan=" + std::to_string(older_than.count()));
    if (!open.ok) {
        spdlog::warn("provisioning: the open purchases are not known: {}", open.why);
        return 0;
    }
    if (open.body.empty()) {
        return 0;
    }
    json orders = json::array();
    for (const auto& one : open.body) {
        orders.push_back(one.at("order"));
    }
    const auto kept = owners_.customers.ask("POST", "/order/products", orders);
    if (!kept.body.empty()) {
        owners_.balances.ask("POST", "/purchase/keep", kept.body);
    }
    const auto has = kept.body.get<std::set<std::string>>();
    std::size_t undone = 0;
    for (const auto& one : open.body) {
        const auto order = one.at("order").get<std::string>();
        if (has.contains(order)) {
            continue;
        }
        // The order may be on its way again: after it, look once more.
        auto lock = locks_->acquire();
        pqxx::work one_at_a_time(lock.conn());
        one_at_a_time.exec("SELECT pg_advisory_xact_lock(hashtextextended($1, 0))",
                           pqxx::params{one.at("balance").get<std::string>()});
        if (!owners_.customers.ask("POST", "/order/products", json::array({order})).body.empty()) {
            continue; // kept next time
        }
        if (owners_.balances.ask("POST", "/purchase" + path(order) + "/undo").ok) {
            spdlog::warn("provisioning: order {} was not finished; its money is back", order);
            ++undone;
        }
    }
    return undone;
}

void ProvisioningStore::change_bss(const ProvisionResult& r,
                                   const std::string& action,
                                   const std::string& offering,
                                   bool prepaid,
                                   const json& sharing) {
    json request{{"order", r.order_id},
                 {"subscriber", r.subscriber_id},
                 {"account", r.customer_account_id},
                 {"action", action},
                 {"offering", offering}};
    if (action != "buy") {
        if (const auto done = owners_.customers.ask("POST", "/order", request); !done.ok) {
            throw std::runtime_error(done.why);
        }
        return;
    }
    const auto product = catalog_.product(offering);
    if (product == nullptr || !product->timed.has_value()) {
        throw std::runtime_error("the product is not sold for a time any more");
    }
    request["product"] = {{"sharing", sharing}};
    purchase(purchase_request(r, offering, *product, prepaid, sharing), std::move(request));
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
    std::string profile;
    try {
        profile = network_profile(now->offering);
    } catch (const Unavailable& e) {
        return tl::unexpected(std::string(e.what()));
    }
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

std::vector<ProvisioningStore::Ended> ProvisioningStore::products_to(const char* step) {
    std::vector<Ended> out;
    for (const auto& row : owners_.customers.ask("GET", std::string("/due/") + step).body) {
        Ended one{.product = row.at("product").get<std::string>(),
                  .overdue = row.at("overdue").get<bool>(),
                  .who = {}};
        one.who.subscriber_id = row.at("subscriber").get<std::string>();
        one.who.supi = row.at("supi").get<std::string>();
        out.push_back(std::move(one));
    }
    return out;
}

// One order of a customer runs after the other. False: another instance did it, or the customer
// left.
bool ProvisioningStore::with_the_customer(const Ended& one,
                                          const std::function<void(const json&)>& work) {
    auto lock = locks_->acquire();
    pqxx::work one_at_a_time(lock.conn());
    one_at_a_time.exec("SELECT pg_advisory_xact_lock(hashtextextended($1, 0))",
                       pqxx::params{one.who.supi});
    const auto product = owners_.customers.ask("GET", "/product" + path(one.product));
    if (!product.ok) {
        return false;
    }
    work(product.body);
    return true;
}

void ProvisioningStore::mark(const std::string& product, const char* what) {
    owners_.customers.ask("POST", "/product" + path(product) + "/" + what);
}

std::size_t ProvisioningStore::end_expired_products() {
    constexpr std::size_t kRenewAtOnce = 1000; // as the customer management lists them
    std::atomic<std::size_t> done{0};

    // ADR-1072: all renewals first, without the network. Until then a customer has no package and
    // pays the price of their own product.
    const auto to_renew = products_to("renew");
    at_the_same_time(to_renew, ending_workers_, [&](const Ended& one) {
        with_the_customer(one, [&](const json& product) {
            switch (renew(one, product)) {
                case Renewal::Done:
                    ++done;
                    break;
                case Renewal::Refused:
                    mark(one.product, "not-renewed"); // it is ended below
                    break;
                case Renewal::TryAgain:
                    if (one.overdue) {
                        mark(one.product, "not-renewed");
                    }
                    break;
                case Renewal::Wait: // also after a day: no customer is to blame for a silent
                                    // program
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
    at_the_same_time(products_to("tell"), ending_workers_, [&](const Ended& one) {
        with_the_customer(one, [&](const json&) {
            if (told(one, "renewal")) {
                mark(one.product, "told");
                ++done;
            }
        });
    });

    // The CHF grants nothing from an ended product any more. After a day it is closed even if the
    // UDR did not hear of it.
    at_the_same_time(products_to("end"), ending_workers_, [&](const Ended& one) {
        with_the_customer(one, [&](const json&) {
            if (told(one, "end")) {
                mark(one.product, "ended");
                ++done;
            }
        });
    });
    return done;
}

ProvisioningStore::Renewal ProvisioningStore::renew(const Ended& one, const json& product) {
    try {
        if (product.at("status") != "active") {
            return Renewal::Refused;
        }
        const auto offering = product.at("offering").get<std::string>();
        auto sharing = product.at("sharing");
        ProvisionResult r = one.who;
        r.customer_account_id = product.at("account").get<std::string>();
        // ps-ord-<key>, ps-ord-<key>.r2, ps-ord-<key>.r3, ...
        const int number = sharing.value("number", 1) + 1;
        const auto first = sharing.value("first", one.product.substr(3));
        r.order_id = first + ".r" + std::to_string(number);
        sharing["number"] = number;
        sharing["first"] = first;
        const auto sold = catalog_.product(offering);
        if (sold == nullptr || !sold->timed.has_value()) {
            throw Refused("the product is not sold for a time any more", true);
        }
        auto balance =
            purchase_request(r, offering, *sold, product.at("chargingMode") == "PREPAID", sharing);
        if (const auto next = product.find("next"); next != product.end()) {
            balance["start"] = *next;
        }
        purchase(balance,
                 {{"order", r.order_id},
                  {"subscriber", r.subscriber_id},
                  {"account", r.customer_account_id},
                  {"action", "renew"},
                  {"offering", offering},
                  {"after", one.product},
                  {"product", {{"sharing", sharing}}}});
        return Renewal::Done;
    } catch (const Refused& e) {
        spdlog::warn("provisioning: the product {} is not renewed: {}", one.product, e.what());
        return e.for_good ? Renewal::Refused : Renewal::TryAgain;
    } catch (const Unavailable& e) {
        spdlog::warn("provisioning: the renewal of {} waits: {}", one.product, e.what());
        return Renewal::Wait;
    } catch (const std::exception& e) {
        spdlog::warn("provisioning: the renewal of {} is tried again: {}", one.product, e.what());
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
                std::shared_ptr<const ProductCatalog::Product> product;
                try {
                    product = catalog_.product(offering);
                } catch (const Unavailable&) {
                    return refused(r, "unavailable", "the product catalogue does not answer now");
                }
                if (product == nullptr || !product->timed.has_value()) {
                    return refused(r,
                                   "rejected",
                                   "productOfferingId is not sold for a time: it needs a term and "
                                   "must be active");
                }
                if (!product->included_error.empty()) {
                    return refused(r, "rejected", product->included_error);
                }
                auto check = purchase_request(
                    r, offering, *product, known->charging_mode == "PREPAID", sharing);
                check["check"] = true;
                if (const auto possible = owners_.balances.ask("POST", "/purchase", check);
                    !possible.ok) {
                    return refused(
                        r, possible.status == 409 ? "conflict" : "rejected", possible.why);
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

    // The customer and the balance first: a session that starts because of the change at the UDR
    // finds the new product and price there.
    if (!task_done(bss_task)) {
        try {
            change_bss(r, action, offering, known->charging_mode == "PREPAID", sharing);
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
