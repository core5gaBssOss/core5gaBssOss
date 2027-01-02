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

#include <chrono>
#include <functional>
#include <memory>
#include <nf_config/pg_pool.hpp>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "owners.hpp"
#include "product_catalog.hpp"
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
    // this customer now, nothing written) | notFound (no such customer) | unavailable (another
    // service does not answer, nothing written)
    std::string status;
    std::optional<std::string> error;
    nlohmann::json tasks = nlohmann::json::array(); // [{node,status,attempts,lastError?}]
};

class ProvisioningStore {
public:
    ProvisioningStore(const std::string& orchestration_conninfo,
                      std::size_t pool_size,
                      UdrAdapter& udr,
                      ProductCatalog& catalog,
                      Owners& owners);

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
    // ADR-1084: purchases that were not finished for so long: the money goes back if the customer
    // does not have the product. Returns how many went back.
    std::size_t settle_purchases(std::chrono::seconds older_than);

    // Order + its provisioning tasks (status), for GET.
    std::optional<nlohmann::json> get_order(const std::string& order_id);

    // ADR-0450: real observability for ADR-0449's pool hardening, one pair per pool.
    std::size_t orch_pool_in_use() const { return orch_ ? orch_->in_use() : 0; }
    std::uint64_t orch_pool_exhaustion_count() const {
        return orch_ ? orch_->exhaustion_count() : 0;
    }

private:
    std::unique_ptr<nf_config::PgPool> orch_; // orchestration DB
    // Connections that only hold the lock of a customer: orders of one customer run one after the
    // other (ADR-0876). A pool of their own, so that waiting orders cannot take the others' work
    // connections.
    std::unique_ptr<nf_config::PgPool> locks_;
    UdrAdapter& udr_;
    ProductCatalog& catalog_;
    Owners& owners_;

    // ADR-0988: the key in `network_profiles` for the customers of an offering: its own id, else
    // the service candidate it names in the catalogue (TMF620 serviceCandidate), else "default".
    std::string network_profile(const std::string& offering);

    void provision_bss(const nlohmann::json& request, const ProvisionResult& r);
    // Once for an order, however often it is asked for.
    void change_bss(const ProvisionResult& r,
                    const std::string& action,
                    const std::string& offering,
                    bool prepaid,
                    const nlohmann::json& sharing);
    static nlohmann::json purchase_request(const ProvisionResult& r,
                                           const std::string& offering,
                                           const ProductCatalog::Product& product,
                                           bool prepaid,
                                           const nlohmann::json& sharing);
    void purchase(const nlohmann::json& balance_request, nlohmann::json customer_request);
    struct Ended {
        std::string product;
        bool overdue = false; // for a day
        ProvisionResult who;
    };
    // `step`: renew, tell (renewed, and the UDR has not heard of it) or end.
    std::vector<Ended> products_to(const char* step);
    // `work` gets the product, while no order of its customer runs.
    bool with_the_customer(const Ended& one,
                           const std::function<void(const nlohmann::json&)>& work);
    void mark(const std::string& product, const char* what); // ended | told | not-renewed
    // ADR-1006: buys a product again. Refused: it cannot be paid, or is not sold any more.
    // Wait: another program does not answer.
    enum class Renewal { Done, Refused, TryAgain, Wait };
    Renewal renew(const Ended& one, const nlohmann::json& product);
    std::size_t ending_workers_; // half of the connections; the orders have the others
    tl::expected<nlohmann::json, std::string> change_udr(const ProvisionResult& r,
                                                         const std::string& action);
    bool task_done(const std::string& task_id);
    // Derives the order's state from its tasks and fills in the answer.
    void finish_order(ProvisionResult& r);
    // What the customer management says about a customer; nullopt: nobody has or had this SUPI.
    struct Customer {
        std::string status, segment, charging_mode, msisdn, offering;
    };
    std::optional<Customer> customer(const std::string& subscriber_id);
    bool bss_applied(const std::string& subscriber_id, const std::string& order_id);
    // Records a task outcome; attempts is incremented on every run.
    void record_task(const std::string& task_id,
                     bool ok,
                     const nlohmann::json& response,
                     const std::string& error);
};

} // namespace provisioning
