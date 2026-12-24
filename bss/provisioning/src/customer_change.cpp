// ADR-0876: orders that change a customer who exists -- modify (another product), suspend, resume,
// terminate. Same saga as the activation (ADR-0382): a task in the charging database, then one at
// the UDR; a repeat of the order finishes what is not done and never does a task twice.

#include <map>
#include <pqxx/pqxx>
#include <regex>
#include <set>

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
        " subscriber_id = s.id AND status = 'active' ORDER BY start_date DESC, id DESC LIMIT 1) "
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

void ProvisioningStore::change_bss(const ProvisionResult& r,
                                   const std::string& action,
                                   const std::string& offering) {
    const auto& transition = transitions().at(action);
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
    if (action == "modify" || action == "terminate") {
        t.exec("UPDATE subscriber_mgmt.product_subscription SET status = 'terminated', end_date = "
               "now() WHERE subscriber_id = $1 AND status = 'active'",
               pqxx::params{r.subscriber_id});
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
    const auto profile = udr_.profile_of(now->offering);
    if (profile.empty()) {
        return tl::unexpected("no network profile for offering '" + now->offering + "'");
    }
    const bool suspended = now->status == "suspended";
    return answer(udr_.provision_network(r.supi, now->msisdn, profile, suspended, suspended));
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
        return refused(r, "rejected", "action must be modify, suspend, resume or terminate");
    }
    if ((action == "modify") == offering.empty()) {
        return refused(r,
                       "rejected",
                       action == "modify" ? "productOfferingId is required to modify"
                                          : "productOfferingId is only for modify");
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
    const json payload{{"supi", r.supi}, {"action", action}, {"offeringId", offering}};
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
            // The SIM keys come with the activation only: without it there is nothing to change.
            const auto activation =
                o.exec("SELECT p.id, p.state FROM orchestration.product_order p JOIN "
                       "orchestration.product_order_item i ON i.product_order_id = p.id WHERE "
                       "p.account_id = $1 AND i.action = 'add' ORDER BY p.order_date DESC LIMIT 1",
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
                                action == "modify" ? offering : known->offering,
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
            change_bss(r, action, offering);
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
