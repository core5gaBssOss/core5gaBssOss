#pragma once

#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "TS29222_CAPIF_Events_API.hpp"
#include "capif_events.hpp"

// ADR-0794 PR 3. CAPIF_Security_API (TS 29.222 5.6, 8.5; TS 33.122 6.5.2, Annex C) request logic
// that needs no network: selecting a security method per service API interface, the OAuth 2.0
// scope of what an API invoker may access, and the access token itself. Kept apart from main.cpp
// so tests/conformance can exercise it directly.
namespace capif {

// Features this CCF supports (TS 29.222 table 8.5.6-1): 3 SecurityInfoPerAPI -> 0x4. Not
// supported: Notification_test_event (1), Notification_websocket (2), RNAA (4), CAPIF_Ext1 (5),
// CAPIF_Ext2 (6) -- so the scope takes the basic format of table 8.5.4.2.6-1.
inline constexpr unsigned long kSecurityFeatures = 0x4;
inline constexpr unsigned kFeatureSecurityInfoPerApi = 3;

// A revoked authorization: API `api_id` at AEF `aef_id` (Revoke_Authorization, 5.6.2.5).
struct Revocation {
    std::string aef_id;
    std::string api_id;
    bool operator==(const Revocation&) const = default;
};

// The first of the API invoker's preferred methods that the AEF and the CCF both support
// (TS 33.122 6.3.1: the CCF selects the method from the invoker's preference, what the AEF
// supports and its own policy). nullopt when there is none.
[[nodiscard]] std::optional<sbi_gen::SecurityMethod>
select_method(const std::vector<sbi_gen::SecurityMethod>& preferred,
              const std::vector<sbi_gen::SecurityMethod>& aef_supports,
              const std::set<std::string>& ccf_supports);

// Whether two interface descriptions name the same interface: equal address, FQDN, port and API
// prefix (their security methods and grant types are what the AEF supports there, not identity).
[[nodiscard]] bool same_interface(const sbi_gen::InterfaceDescription& a,
                                  const sbi_gen::InterfaceDescription& b);

// The outcome of settling an Obtain_Security_Method (or update) request: the response body, and
// for each of its entries the AEF it resolved to (an entry given by "interfaceDetails" resolves
// to the AEF whose profile lists that interface; nullopt when none does).
struct SettledSecurity {
    sbi_gen::ServiceSecurity body;
    std::vector<std::optional<std::string>> aefs;
};

// Settles a ServiceSecurity request for an API invoker whose allowed APIs are `allowed` (the
// published descriptions of the APIs in its onboarded "apiList"):
//  - each entry has exactly one of "aefId" and "interfaceDetails" (table 8.5.4.2.3-1 NOTE) and at
//    least one "prefSecurityMethods";
//  - "selSecurityMethod" is selected from the methods every matching AEF profile (or interface)
//    of an allowed API supports -- an interface's own securityMethods take precedence over its
//    profile's (table 8.2.4.2.3-1) -- and is left out when there is no allowed API there or no
//    common method (table 8.5.4.2.3-1: "no common supported security method ... or not allowed
//    by the local policy");
//  - with SecurityInfoPerAPI an entry's "apiId" narrows it to that API and is echoed; without it
//    "apiId" is removed, as are "grantType" (RNAA), "authenticationInfo" and
//    "authorizationInfo" (given only to the AEF), "requestTestNotification" and
//    "websockNotifConfig";
//  - "notificationDestination" is an absolute https URI.
// "supportedFeatures" is set to the negotiated features.
[[nodiscard]] std::variant<InvalidIe, SettledSecurity>
settle_security(sbi_gen::ServiceSecurity request,
                const std::vector<sbi_gen::ServiceAPIDescription>& allowed,
                const std::set<std::string>& ccf_supports);

// AEF ID -> the names of the APIs granted there.
using ScopeMap = std::map<std::string, std::set<std::string>>;

// The APIs of `allowed` an API invoker may access at each AEF of its security context, leaving
// out `revoked`: an entry contributes the allowed APIs exposed by its AEF (only its "apiId" when
// it has one). With `only_oauth`, only entries whose selected method is OAUTH contribute.
[[nodiscard]] ScopeMap granted(const SettledSecurity& ctx,
                               const std::vector<sbi_gen::ServiceAPIDescription>& allowed,
                               const std::vector<Revocation>& revoked,
                               bool only_oauth);

// The scope string of TS 29.222 table 8.5.4.2.6-1 (neither CAPIF_Ext1 nor CAPIF_Ext2):
// "3gpp#aefId1:apiName1,apiName2;aefId2:apiName3". Empty when `scope` is empty.
[[nodiscard]] std::string format_scope(const ScopeMap& scope);

// Parses a scope of that format. nullopt when it is not one: no "3gpp#" discriminator, an empty
// AEF or API name, or a space or delimiter where it is prohibited. Additional space-delimited
// strings (table 8.5.4.2.6-1 NOTE 2) are not accepted: their definition is out of scope.
[[nodiscard]] std::optional<ScopeMap> parse_scope(const std::string& scope);

// Whether every API of `requested` is granted in `granted`.
[[nodiscard]] bool scope_within(const ScopeMap& requested, const ScopeMap& granted);

// An application/x-www-form-urlencoded body (the AccessTokenReq of table 8.5.4.2.6-1 NOTE 1):
// name -> value, '+' and percent-encoding decoded. nullopt when a parameter is given more than once
// (RFC 6749 3.2) or an escape is malformed.
[[nodiscard]] std::optional<std::map<std::string, std::string>> parse_form(std::string_view body);

// Signs CAPIF access tokens (TS 33.122 6.5.2.3, Annex C) with an EC P-256 key, ES256 as the NRF's
// (ADR-0012).
class TokenSigner {
public:
    // Throws std::runtime_error when the key file cannot be read.
    explicit TokenSigner(const std::string& private_key_pem_path);

    // A JWS Compact Serialization of the claims TS 29.222 table 8.5.4.2.8-1 and TS 33.122 table
    // C.2.2-1 define: "iss" (the API invoker ID), "client_id" (the API invoker ID), "scope" and
    // "exp" (RFC 7519 NumericDate).
    [[nodiscard]] std::string sign(const std::string& api_invoker_id,
                                   const std::string& scope,
                                   std::chrono::system_clock::time_point exp) const;

private:
    std::string private_key_pem_;
};

} // namespace capif
