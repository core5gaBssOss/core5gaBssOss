#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "TS29222_CAPIF_Access_Control_Policy_API.hpp"
#include "TS29222_CAPIF_Events_API.hpp"
#include "TS29222_CAPIF_Logging_API_Invocation_API.hpp"
#include "TS29222_CAPIF_Publish_Service_API_grp.hpp"
#include "capif_aef/scope.hpp"

// ADR-0993. The decisions of CAPIF_Security_API, CAPIF_Events_API, CAPIF_Access_Control_Policy_API,
// CAPIF_Auditing_API and CAPIF_Open_Discover_Service_API that need neither the network nor the
// store, so tests/conformance can exercise them directly.
namespace capif {

// Features this CCF supports:
//  - Security (TS 29.222 table 8.5.6-1): 3 SecurityInfoPerAPI, 4 RNAA, 5 CAPIF_Ext1 -> 0x1C.
//    CAPIF_Ext2 is another form of the scope than CAPIF_Ext1's and excludes it.
//  - Events (table 8.3.6-1): 3 Enhanced_event_report, 4 ApiStatusMonitoring -> 0xC.
//  - Auditing (table 8.8.6-1): 1 EnQueryInvokeLog -> 0x1.
inline constexpr unsigned long kSecurityFeatures = 0x1C;
inline constexpr unsigned long kEventFeatures = 0xC;
inline constexpr unsigned long kAuditFeatures = 0x1;
inline constexpr unsigned kFeatureSecurityInfoPerApi = 3;
inline constexpr unsigned kFeatureRnaa = 4;
inline constexpr unsigned kFeatureSecurityExt1 = 5; // CAPIF_Ext1
inline constexpr unsigned kFeatureEnhancedEventReport = 3;
inline constexpr unsigned kFeatureApiStatusMonitoring = 4;
inline constexpr unsigned kFeatureEnQueryInvokeLog = 1;

// ---- Security methods (TS 29.222 5.6.2.2, TS 33.122 6.3.1.2) -----------------------------------

[[nodiscard]] bool same_interface(const sbi_gen::InterfaceDescription& a,
                                  const sbi_gen::InterfaceDescription& b);

// What one entry of "securityInfo" is about: the AEF, the service APIs of `apis` it covers there,
// and the security method selected.
struct SecurityChoice {
    std::string aef_id;
    std::set<std::string> api_ids;
    std::optional<std::string> method;
    // The OAuth grant types (RNAA) that every API covered offers there; empty: none.
    std::set<std::string> grants;
};

// `apis` are the published service APIs that the API invoker is allowed (its "apiList"). The
// method is the first one the API invoker prefers that the CCF supports (`supported`) and that
// every API covered offers there: "securityMethods" of the interface, else of the AEF profile.
[[nodiscard]] SecurityChoice choose(const sbi_gen::SecurityInformation& info,
                                    const std::vector<sbi_gen::ServiceAPIDescription>& apis,
                                    const std::set<std::string>& supported);

// The code challenge of RFC 7636 4.2 for a code verifier, method S256; empty when it is not one
// (4.1: 43 to 128 unreserved characters).
[[nodiscard]] std::string code_challenge(const std::string& verifier);

// The claims in the second part of a JWT, for one this CCF issued itself: no signature is checked.
[[nodiscard]] nlohmann::json claims_of(std::string part);

// What is in both: an API only where both have it, with the levels of the narrower one.
[[nodiscard]] Scope common(const Scope& a, const Scope& b);

// The root of an AEF's own APIs (AEF_Security_API, TS 29.222 9.1): the first interface of its
// profile in `api` with an address, else its domain name. nullopt when it published neither.
[[nodiscard]] std::optional<std::string> aef_root(const sbi_gen::ServiceAPIDescription& api,
                                                  const std::string& aef_id);

// ---- Access control policy (TS 29.222 8.6) -----------------------------------------------------

// One line of the operator's configuration: "*" stands for every API name or every API invoker.
struct PolicyRule {
    std::string api_name = "*";
    std::string api_invoker_id = "*";
    sbi_gen::ApiInvokerPolicy policy;
};
[[nodiscard]] std::optional<std::string> check(const PolicyRule& rule);

// The policy of `invoker_id` on the API `api_name`: the most precise rule decides (invoker and API,
// then the invoker, then the API, then "*" and "*"). nullopt when no rule is about it.
[[nodiscard]] std::optional<sbi_gen::ApiInvokerPolicy>
policy_of(const std::vector<PolicyRule>& rules,
          const std::string& api_name,
          const std::string& invoker_id);

// ---- Events (TS 29.222 8.3) --------------------------------------------------------------------

struct Event {
    std::string type; // CAPIFEvent
    std::string api_id;
    std::string invoker_id;
    std::string aef_id;
    std::string provider_domain; // whose API it is; empty when it is about no single API
    sbi_gen::CAPIFEventDetail detail;
};

// Who subscribed. An API invoker gets events of service APIs and those about itself; a function of
// a provider domain also those about any API invoker, but the calls and the access control policies
// only of its own domain's APIs.
struct EventSubscriber {
    std::string id;
    std::string provider_domain; // empty: an API invoker
};
[[nodiscard]] bool may_subscribe(const EventSubscriber& who, const std::string& event);

[[nodiscard]] bool wants(const EventSubscriber& who,
                         const std::vector<sbi_gen::CAPIFEvent>& events,
                         const std::vector<sbi_gen::CAPIFEventFilter>& filters,
                         const Event& event);

// ---- Auditing (TS 29.222 table 8.8.2.2.3.1-1) --------------------------------------------------

struct LogQuery {
    std::optional<std::string> aef_id;
    std::optional<std::string> api_invoker_id;
    std::optional<std::chrono::system_clock::time_point> from;
    std::optional<std::chrono::system_clock::time_point> to;
    std::optional<std::string> api_id;
    std::optional<std::string> api_name;
    std::optional<std::string> api_version;
    std::optional<std::string> protocol;
    std::optional<std::string> operation;
    std::optional<std::string> result;
    std::optional<std::string> resource_name;
};
// The entries of `log` that match, or nullopt when none does. An entry without "invocationTime"
// does not match a query with a time range.
[[nodiscard]] std::optional<sbi_gen::InvocationLog> matching(const sbi_gen::InvocationLog& log,
                                                             const LogQuery& query);

} // namespace capif
