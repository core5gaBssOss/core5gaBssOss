#pragma once

#include <map>
#include <chrono>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <vector>

// ADR-0794. The CAPIF core function's resources in Valkey, one JSON document per resource, keyed
// per resource type, so a restart (or another replica) keeps them:
//   capif:provdom:<apiProvDomId>    -> the "Individual API Provider Domain Registration" resource
//                                      (TS 29.222 8.9.2.3), without "regSec"
//   capif:provdom-regsec:<id>       -> its "regSec", sealed (AES-256-GCM, hex) under the CCF's
//                                      key-encryption key, as the AAnF seals KAKMA (ADR-0514)
//   capif:provfunc:<apiProvFuncId>  -> the apiProvDomId it belongs to (PR 2 checks APF/AEF IDs)
//   capif:invoker:<apiInvokerId>    -> the "Individual On-boarded API Invoker" resource
//                                      (TS 29.222 8.4.2.3)
//   capif:svcapi:<apiId>            -> {"apfId": <publisher>, "api": <ServiceAPIDescription>}, the
//                                      "Individual APF published API" resource (TS 29.222 8.2.2.3)
//                                      and the APF that published it (PR 2)
//   capif:secctx:<apiInvokerId>     -> the "Individual trusted API invoker" resource (TS 29.222
//                                      8.5.2.3) and the service APIs revoked from it (ADR-0993)
//   capif:evsub:<subscriptionId>    -> an "Individual CAPIF Events Subscription" and its subscriber
//   capif:evsubs                    -> the set of their IDs
//   capif:logs                      -> the newest invocation logs, a list, newest first
//   capif:acp:<apiId>               -> the access control policy the last event told
//   capif:provdoms, capif:invokers,
//   capif:svcapis                   -> the sets of IDs, which the limits count
// No secret is kept in clear (REVIEW-5ae0ef1 SEC-12): "regSec" is sealed
// (APIProviderEnrolmentDetails requires it in every response, so it must be recoverable). This CCF
// provides no "onboardingSecret" (TS 29.222 table 8.4.4.2.5-1: "provided by the CCF"; TS 33.122 6.1
// step 5 "if applicable"), so none is stored. Every key is under "capif:", the prefix a Valkey ACL
// user for the CCF can be limited to.
namespace capif {

class CapifStore {
public:
    CapifStore(std::shared_ptr<sw::redis::Redis> redis,
               std::size_t max_provider_domains,
               std::size_t max_invokers,
               std::size_t max_service_apis)
        : redis_(std::move(redis)), max_provider_domains_(max_provider_domains),
          max_invokers_(max_invokers), max_service_apis_(max_service_apis) {}

    // Creates a provider domain and its function index entries atomically. false when the store
    // already holds max_provider_domains domains (nothing written).
    bool create_provider_domain(const std::string& dom_id,
                                const nlohmann::json& doc,
                                const std::vector<std::string>& func_ids);
    std::optional<nlohmann::json> provider_domain(const std::string& dom_id);
    // Replaces an existing domain document and its function index (old entries removed). false if
    // the domain does not exist.
    bool replace_provider_domain(const std::string& dom_id,
                                 const nlohmann::json& doc,
                                 const std::vector<std::string>& func_ids);
    bool delete_provider_domain(const std::string& dom_id);
    // The domain a function ID belongs to, if registered.
    std::optional<std::string> domain_of_function(const std::string& func_id);
    // The sealed regSec (hex) of a domain; written with create/replace, removed with delete.
    void set_regsec_sealed(const std::string& dom_id, const std::string& sealed_hex);
    std::optional<std::string> regsec_sealed(const std::string& dom_id);
    // The key name a domain's sealed regSec is stored under: also the sealing's AAD, so a sealed
    // value copied to another domain does not open.
    static std::string regsec_key(const std::string& dom_id);

    // false when the store already holds max_invokers invokers (nothing written).
    bool create_invoker(const std::string& invoker_id, const nlohmann::json& doc);
    std::optional<nlohmann::json> invoker(const std::string& invoker_id);
    bool replace_invoker(const std::string& invoker_id, const nlohmann::json& doc);
    bool delete_invoker(const std::string& invoker_id);
    std::vector<nlohmann::json> invokers();

    // Published service APIs. `doc` is {"apfId", "api"}. create: false at max_service_apis.
    bool create_service_api(const std::string& api_id, const nlohmann::json& doc);
    std::optional<nlohmann::json> service_api(const std::string& api_id);
    bool replace_service_api(const std::string& api_id, const nlohmann::json& doc);
    bool delete_service_api(const std::string& api_id);
    // Every stored {"apfId", "api"} document.
    std::vector<nlohmann::json> service_apis();

    // ADR-0993. The security context of an API invoker.
    void set_security_context(const std::string& invoker_id, const nlohmann::json& doc);
    std::optional<nlohmann::json> security_context(const std::string& invoker_id);
    bool delete_security_context(const std::string& invoker_id);

    // The service APIs that an API invoker lost by a revocation: they outlive its security context,
    // or negotiating anew would give them back.
    void add_revoked(const std::string& invoker_id, const std::set<std::string>& api_ids);
    std::set<std::string> revoked(const std::string& invoker_id);
    bool restore_revoked(const std::string& invoker_id, const std::string& api_id);
    void delete_revoked(const std::string& invoker_id);

    // ADR-0995. What a peer CAPIF core function has of this one's service APIs, by their apiId.
    std::map<std::string, std::string> shared_at(const std::string& ccf_id);
    void set_shared(const std::string& ccf_id, const std::string& api_id, const std::string& doc);
    void forget_shared(const std::string& ccf_id, const std::string& api_id);
    // API invokers of a peer that have, or had, a token for service APIs here.
    void set_foreign_invoker(const std::string& invoker_id, const nlohmann::json& doc);
    std::optional<nlohmann::json> foreign_invoker(const std::string& invoker_id);
    void delete_foreign_invoker(const std::string& invoker_id);
    std::vector<nlohmann::json> foreign_invokers();

    // ADR-0995. What resource owners allow (RNAA): by GPSI, then by API invoker.
    void set_consent(const std::string& gpsi, const std::string& invoker_id, const std::string& doc);
    std::map<std::string, std::string> consents(const std::string& gpsi);
    bool delete_consent(const std::string& gpsi, const std::string& invoker_id);
    // An authorization code: good once, for `ttl`.
    void
    set_code(const std::string& code, const nlohmann::json& doc, std::chrono::seconds ttl);
    std::optional<nlohmann::json> take_code(const std::string& code);
    // The access tokens a resource owner stands behind, so that they can be revoked.
    void add_owner_token(const std::string& gpsi,
                         const std::string& invoker_id,
                         const std::string& token,
                         std::chrono::seconds ttl);
    std::vector<std::string> take_owner_tokens(const std::string& gpsi,
                                               const std::string& invoker_id);

    // Event subscriptions. create: false at `limit`.
    bool create_event_subscription(const std::string& id,
                                   const nlohmann::json& doc,
                                   std::size_t limit);
    std::optional<nlohmann::json> event_subscription(const std::string& id);
    bool replace_event_subscription(const std::string& id, const nlohmann::json& doc);
    bool delete_event_subscription(const std::string& id);
    std::vector<nlohmann::json> event_subscriptions();
    // Counts one report of a subscription, and gives the number of reports so far.
    long long count_event_report(const std::string& id);

    // Invocation logs: the oldest go once there are more than `limit`.
    void add_log(const nlohmann::json& doc, std::size_t limit);
    // Entries [from, from + count) of the list, newest first; empty at its end.
    std::vector<nlohmann::json> logs(long long from, long long count);

    void set_told_policy(const std::string& api_id, const std::string& policy);
    std::optional<std::string> told_policy(const std::string& api_id);
    void delete_told_policy(const std::string& api_id);

private:
    std::shared_ptr<sw::redis::Redis> redis_;
    std::size_t max_provider_domains_;
    std::size_t max_invokers_;
    std::size_t max_service_apis_;
};

} // namespace capif
