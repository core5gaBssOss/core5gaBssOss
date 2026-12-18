#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <memory>
#include <optional>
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
//   capif:evsub:<subscriptionId>    -> {"subscriberId", "sub": <EventSubscription>}, the
//   "Individual
//                                      CAPIF Events Subscription" resource (TS 29.222 8.3.2.3) and
//                                      its subscriber (PR 3)
//   capif:evsub-reports:<id>        -> the number of notifications it has sent (maxReportNbr)
//   capif:secctx:<apiInvokerId>     -> {"ctx": <ServiceSecurity>, "aefs": [...], "revoked": [...]},
//                                      the "Individual trusted API invoker" resource (TS 29.222
//                                      8.5.2.3), the AEF each entry resolved to, and the
//                                      authorizations revoked by AEFs (PR 3)
//   capif:provdoms, capif:invokers,
//   capif:svcapis, capif:evsubs,
//   capif:secctxs                   -> the sets of IDs, which the limits count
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
               std::size_t max_service_apis,
               std::size_t max_event_subscriptions)
        : redis_(std::move(redis)), max_provider_domains_(max_provider_domains),
          max_invokers_(max_invokers), max_service_apis_(max_service_apis),
          max_event_subscriptions_(max_event_subscriptions) {}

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

    // Published service APIs. `doc` is {"apfId", "api"}. create: false at max_service_apis.
    bool create_service_api(const std::string& api_id, const nlohmann::json& doc);
    std::optional<nlohmann::json> service_api(const std::string& api_id);
    bool replace_service_api(const std::string& api_id, const nlohmann::json& doc);
    bool delete_service_api(const std::string& api_id);
    // Every stored {"apfId", "api"} document.
    std::vector<nlohmann::json> service_apis();

    // Event subscriptions (PR 3). `doc` is {"id", "subscriberId", "sub"}. create: false at
    // max_event_subscriptions. delete also removes the report count.
    bool create_event_subscription(const std::string& sub_id, const nlohmann::json& doc);
    std::optional<nlohmann::json> event_subscription(const std::string& sub_id);
    bool replace_event_subscription(const std::string& sub_id, const nlohmann::json& doc);
    bool delete_event_subscription(const std::string& sub_id);
    std::vector<nlohmann::json> event_subscriptions();
    // Counts one more notification sent for the subscription; returns the new count.
    long long count_report(const std::string& sub_id);

    // Security contexts (PR 3), one per API invoker, so their number is bounded by max_invokers.
    enum class CreateResult { Created, Exists, Full };
    CreateResult create_security_context(const std::string& invoker_id, const nlohmann::json& doc);
    std::optional<nlohmann::json> security_context(const std::string& invoker_id);
    bool replace_security_context(const std::string& invoker_id, const nlohmann::json& doc);
    bool delete_security_context(const std::string& invoker_id);

private:
    std::vector<nlohmann::json> all_docs(const std::string& set, const std::string& prefix);
    std::optional<nlohmann::json> doc(const std::string& key);

    std::shared_ptr<sw::redis::Redis> redis_;
    std::size_t max_provider_domains_;
    std::size_t max_invokers_;
    std::size_t max_service_apis_;
    std::size_t max_event_subscriptions_;
};

} // namespace capif
