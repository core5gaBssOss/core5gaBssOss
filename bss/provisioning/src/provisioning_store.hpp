#pragma once

// Provisioning module store (project_customer_onboarding_orchestration). The workflow runner's
// data layer: it owns the orchestration DB (TMF622/641/652 orders + provisioning_task saga state)
// and writes the charging DB SID chain (Party -> Account -> Service(subscriber) -> Resource ->
// ProductSubscription -> Balance bucket) transactionally, then runs the network-side tasks through
// node adapters (UDR subscription/auth/policy: UdrAdapter, ADR-0382).
//
// Saga (ADR-0382): every order has one provisioning_task per node. The order's state is derived
// from its tasks -- completed only when all are done, failed otherwise -- and resending the same
// order (same idempotencyKey) resumes every task that is not done. The UDR write is a replace, so
// a resumed task is safe. SIM keys travel only in the request: they are never logged, never
// written to request_payload/response/last_error, and never returned by GET.
//
// Fail-fast (architecture rule): both DB pools connect at construction or the process exits.

#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <nf_config/pg_pool.hpp>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "udr_adapter.hpp"

namespace provisioning {

// The result of provisioning one customer order: the created SID entity ids + the order id.
struct ProvisionResult {
    std::string order_id;
    std::string customer_account_id;
    std::string subscriber_id;
    std::string supi;
    std::string msisdn;
    // completed | failed | rejected (invalid request, nothing written) | conflict (not possible for
    // this customer now, nothing written) | notFound (no such customer)
    std::string status;
    std::optional<std::string> error;
    nlohmann::json tasks = nlohmann::json::array(); // [{node,status,attempts,lastError?}]
};

class ProvisioningStore {
public:
    ProvisioningStore(const std::string& orchestration_conninfo,
                      const std::string& charging_conninfo,
                      std::size_t pool_size,
                      UdrAdapter& udr);

    // Create + run a customer order. Idempotent on the caller-supplied idempotency key: a repeat
    // returns the same order without double-provisioning. Request shape (our own API, not a
    // generated DTO):
    //   { "idempotencyKey", "segment"(CONSUMER|ENTERPRISE), "chargingMode"(PREPAID|POSTPAID),
    //     "productOfferingId", "individual":{givenName,familyName,email,phone},
    //     "supi", "msisdn", "initialBalance":{unit,amount},
    //     "sim":{"k","opc","sqn"?} }   -- k/opc 32 hex (SIM vendor input file), sqn 12 hex
    ProvisionResult create_customer_order(const nlohmann::json& request);

    // ADR-0876: an order that changes a customer who exists. Our own API:
    //   { "idempotencyKey", "supi", "action": modify|buy|suspend|resume|terminate,
    //     "productOfferingId" (modify and buy only), "reason"? }
    // buy (ADR-0986): a product for a time, next to the customer's own, for its one-time price.
    // The same key again returns the same order, or finishes it. A failed order can no longer be
    // finished once there is a newer one for the customer.
    // With buy also (ADR-1006): "members": [SUPIs] who use what the product includes together with
    // the buyer, "memberLimits": {name: {"amount", "unit"}} for each of them, "renew": true to buy
    // it again when it ends, as long as the balance covers it.
    ProvisionResult change_customer(const nlohmann::json& request);
    // What is left of the amounts that the products of a customer include.
    nlohmann::json included(const std::string& supi);

    // ADR-0986: the products whose time is over. The UDR is written, so the SMF ends the open
    // sessions and the next ones have the price of what is left. Returns how many steps are done;
    // the others are tried again at the next call. ADR-1072: renewals first.
    std::size_t end_expired_products();

    // ADR-0987: how much of a company's shared balance a department or an employee may spend. Our
    // own API; writes the whole of it, so a repeat changes nothing:
    //   { "company": the shared balance, "party": a SUPI or the name of a department,
    //     "department"? (of an employee), "amount"? (absent: no limit of its own),
    //     "period"?: month|day|none }
    // An employee also becomes a member of the balance. status: completed | rejected | notFound.
    ProvisionResult set_company_limit(const nlohmann::json& request);
    // Every department and employee with a row, and what each has used in its period; nullopt: no
    // such shared balance.
    std::optional<nlohmann::json> company_limits(const std::string& company);

    // ADR-1002: a purse, a shared balance with a purpose, filled from its owner's balance. Our own
    // API:
    //   { "purse": its name, "owner": the balance that pays (or "owners": [..], in equal parts),
    //     "amount", "members": [who uses it: a SUPI, or the name under which a partner is charged],
    //     "until"?: a time, "restTo"?: owners | members | a balance: who gets the rest,
    //     "repaidBy"?: a balance that pays back what was used (a loan),
    //     "payTo"? + "confirmBy"?: [..]: when all of them have confirmed, the rest goes to payTo }
    // Departments and limits are those of a company's balance (set_company_limit with "company" =
    // the purse). status: completed | rejected | notFound | conflict.
    ProvisionResult open_purse(const nlohmann::json& request);
    // No new use from now on; the rest goes back when the running sessions have paid.
    ProvisionResult close_purse(const std::string& purse);
    ProvisionResult confirm_purse(const std::string& purse, const nlohmann::json& request);
    // {"add": [names]} or {"remove": [names]}
    ProvisionResult change_purse_members(const std::string& purse, const nlohmann::json& request);
    std::optional<nlohmann::json> purse(const std::string& purse);
    // Gives back the rest of every purse that has ended and of which nothing is held.
    std::size_t end_purses();

    // Order + its provisioning tasks (status), for GET.
    std::optional<nlohmann::json> get_order(const std::string& order_id);

    // ADR-0450: real observability for ADR-0449's pool hardening, one pair per pool.
    std::size_t orch_pool_in_use() const { return orch_ ? orch_->in_use() : 0; }
    std::uint64_t orch_pool_exhaustion_count() const {
        return orch_ ? orch_->exhaustion_count() : 0;
    }
    std::size_t charging_pool_in_use() const { return charging_ ? charging_->in_use() : 0; }
    std::uint64_t charging_pool_exhaustion_count() const {
        return charging_ ? charging_->exhaustion_count() : 0;
    }

private:
    std::unique_ptr<nf_config::PgPool> orch_;     // orchestration DB
    std::unique_ptr<nf_config::PgPool> charging_; // charging DB (SID entities)
    // Connections that only hold the lock of a customer: orders of one customer run one after the
    // other (ADR-0876). A pool of their own, so that waiting orders cannot take the others' work
    // connections.
    std::unique_ptr<nf_config::PgPool> locks_;
    UdrAdapter& udr_;

    // ADR-0988: the key in `network_profiles` for the customers of an offering: its own id, else
    // the service candidate it names in the catalogue (TMF620 serviceCandidate), else "default".
    std::string network_profile(const std::string& offering);

    void
    provision_bss(const nlohmann::json& request, const ProvisionResult& r, const std::string& k);
    // One transaction in the charging database; a repeat finds its own event and does nothing.
    void change_bss(const ProvisionResult& r,
                    const std::string& action,
                    const std::string& offering,
                    const nlohmann::json& sharing);
    struct Ended {
        std::string product;
        bool overdue = false; // for a day
        ProvisionResult who;
    };
    // TellOfRenewal: renewed, and the UDR has not heard of it (`networkToTell`).
    enum class Step { Renew, TellOfRenewal, End };
    std::vector<Ended> products_to(Step step, std::size_t most);
    bool with_the_customer(const Ended& one, const std::function<void()>& work);
    // ADR-1006: buys a product again. Refused: it cannot be paid, or is not sold any more.
    enum class Renewal { Done, Refused, TryAgain };
    Renewal renew(const std::string& purchase);
    void do_not_renew(const std::string& purchase);
    std::size_t ending_workers_; // half of the connections; the orders have the others
    tl::expected<nlohmann::json, std::string> change_udr(const ProvisionResult& r,
                                                         const std::string& action);
    bool task_done(const std::string& task_id);
    // Derives the order's state from its tasks and fills in the answer.
    void finish_order(ProvisionResult& r);
    // What the charging database says about a customer; nullopt: nobody has or had this SUPI.
    struct Customer {
        std::string status, segment, charging_mode, msisdn, offering;
    };
    std::optional<Customer> customer(const std::string& subscriber_id);
    // What `offering` costs once and how long it lasts; nullopt: it is not sold for a time.
    struct TimedProduct {
        std::string price, unit; // of the one-time prices, exact decimals; "0" without one
        int amount = 0;          // of the offering's term
        std::string duration;    // minutes | hours | days | weeks
    };
    std::optional<TimedProduct> timed_product(const std::string& offering);
    // Why this customer cannot pay `product`; empty: they can.
    std::string
    cannot_pay(const std::string& supi, const Customer& customer, const TimedProduct& product);
    bool bss_applied(const std::string& subscriber_id, const std::string& order_id);
    // Records a task outcome; attempts is incremented on every run.
    void record_task(const std::string& task_id,
                     bool ok,
                     const nlohmann::json& response,
                     const std::string& error);
};

} // namespace provisioning
