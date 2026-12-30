#pragma once

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "TS29222_CAPIF_API_Invoker_Management_API.hpp"

// ADR-0794. The CAPIF core function's request logic that does not need the network, kept apart
// from main.cpp so tests/conformance can exercise it directly.
namespace capif {

// SupportedFeatures (TS 29.571 5.2.2: a hexadecimal string, feature n is bit n-1 of the number it
// encodes, the least significant bit on the right). The features this CCF supports per API,
// TS 29.222 tables 8.4.6-1 and 8.9.6-1:
//  - CAPIF_API_Invoker_Management_API: 3 PatchUpdate, 6 CAPIF_Ext1 -> 0x24;
//  - CAPIF_API_Provider_Management_API: 1 PatchUpdate -> 0x1.
// Not supported: Notification_test_event (1), Notification_websocket (2), ExpirationTime (4) of
// the Invoker Management API, and RNAA (2) of the Provider Management API.
inline constexpr unsigned long kInvokerMgmtFeatures = 0x24;
inline constexpr unsigned long kProviderMgmtFeatures = 0x1;
inline constexpr unsigned kFeatureCapifExt1 = 6;

// TS 29.222 7.8 / TS 29.500 6.6.2: the features both sides support, as a SupportedFeatures
// string ("0" when none). An absent or unparsable `requested` negotiates nothing.
[[nodiscard]] std::string negotiate_features(const std::optional<std::string>& requested,
                                             unsigned long supported);
// Whether feature `n` (1-based) is set in a SupportedFeatures string.
[[nodiscard]] bool has_feature(const std::string& supported_features, unsigned n);

// CAPIF_Ext1 (TS 29.222 table 8.4.4.2.9-1): an OnboardingCriteria lists in "secMethods" the
// security methods the API invoker requests to be supported. This CCF meets a criterion when it
// supports every one of them (`supported`, configuration); "relatedCriteria" (per AEF, service
// API or category) cannot narrow that before service APIs are published (ADR-0794 PR 2), so a
// criterion is judged against the CCF-wide set. Returns the criteria that are not met.
[[nodiscard]] std::vector<sbi_gen::OnboardingCriteria>
unmet_criteria(const std::vector<sbi_gen::OnboardingCriteria>& criteria,
               const std::set<std::string>& supported);

// Constant-time comparison of two strings (REVIEW-5ae0ef1 SEC-10): used where a request must
// repeat a value the CCF issued (the API invoker's certificate). false when the lengths differ.
[[nodiscard]] bool constant_time_equal(const std::string& a, const std::string& b);

// ---- CAPIF_Publish_Service_API / CAPIF_Discover_Service_API (ADR-0794 PR 2) -------------------

// Features this CCF supports (TS 29.222 tables 8.2.6-1 and 8.1.6-1):
//  - Publish: 1 ApiSupportedFeaturePublishing, 2 PatchUpdate -> 0x3;
//  - Discover: 1 ApiSupportedFeatureQuery, 6 MultiStepDiscovery -> 0x21.
inline constexpr unsigned long kPublishFeatures = 0x83;
inline constexpr unsigned long kDiscoverFeatures = 0x21;
inline constexpr unsigned kFeatureApiSupportedFeaturePublishing = 1;
inline constexpr unsigned kFeaturePublishRnaa = 8;
inline constexpr unsigned kFeatureApiSupportedFeatureQuery = 1;
inline constexpr unsigned kFeatureMultiStepDiscovery = 6;

// The GetPubServAPIs filters this CCF applies (TS 29.222 table 8.1.2.2.3.1-1). Each present
// filter must match; a filter on a per-AEF or per-version attribute matches when any AEF profile
// (or any version, resource or custom operation in it) has the value.
struct DiscoverQuery {
    std::optional<std::string> api_name;
    std::optional<std::string> api_version;
    std::optional<std::string> comm_type;
    std::optional<std::string> protocol;
    std::optional<std::string> aef_id;
    std::optional<std::string> data_format;
    std::optional<std::string> api_cat;
    // ApiSupportedFeatureQuery: every feature set here is set in the API's "apiSuppFeats".
    std::optional<std::string> api_supported_features;
    // MultiStepDiscovery: the API's "apiId" is one of these.
    std::vector<std::string> api_ids;
};

[[nodiscard]] bool matches(const sbi_gen::ServiceAPIDescription& api, const DiscoverQuery& q);

// Every feature set in `required` is set in `offered` (SupportedFeatures strings).
[[nodiscard]] bool supports_all(const std::string& offered, const std::string& required);

// What a discovery or an onboarding answer may carry of a published API: TS 29.222 5.2.2.2 step
// 2c, "The shareableInformation for each of serviceAPIDescription is not provided".
[[nodiscard]] sbi_gen::ServiceAPIDescription for_invoker(sbi_gen::ServiceAPIDescription api);

// The answer to an API invoker's requested "apiList" (TS 29.222 table 8.4.4.2.2-1): a requested
// API is allowed when it is published -- matched by its "apiId" when the request gives one,
// otherwise by "apiName" (every published API of that name). `allowed` holds the published
// descriptions (for_invoker), `unmatched` the names of the requested APIs that are not.
struct AllowedApis {
    std::vector<sbi_gen::ServiceAPIDescription> allowed;
    std::vector<std::string> unmatched;
};
[[nodiscard]] AllowedApis
allowed_apis(const std::vector<sbi_gen::ServiceAPIDescription>& requested,
             const std::vector<sbi_gen::ServiceAPIDescription>& published);

} // namespace capif
