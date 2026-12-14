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

} // namespace capif
