#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "TS29222_CAPIF_Events_API.hpp"

// ADR-0794 PR 3. CAPIF_Events_API (TS 29.222 5.4, 8.3) request logic that needs no network: which
// events this CCF reports, the checks on a subscription, and the notification a subscription gets
// for an event. Kept apart from main.cpp so tests/conformance can exercise it directly.
namespace capif {

// Features this CCF supports (TS 29.222 table 8.3.6-1): 3 Enhanced_event_report, 5 CAPIF_Ext1
// -> 0x14. CAPIF_Ext1 only partly: API_INVOKER_ONBOARDING_CRITERIA_FAILED is reported, the
// SERVICE_API_*_BY_API_INVOKERS_COUNT events are not (ADR-0794 PR 3). Not supported:
// Notification_test_event (1), Notification_websocket (2), ApiStatusMonitoring (4).
inline constexpr unsigned long kEventsFeatures = 0x14;
inline constexpr unsigned kFeatureEnhancedEventReport = 3;
inline constexpr unsigned kFeatureEventsCapifExt1 = 5;

// Whether `uri` is an absolute https URI with a host (TS 29.122 Uri, RFC 3986 absolute-URI): what
// a notification destination must be for this CCF to deliver to it. TS 33.122 6.2-6.6 protects
// every CAPIF reference point with TLS, and the SBI client speaks HTTP/2 over TLS only (ADR-0011),
// so a cleartext http destination is refused (ADR-0794 PR 3, disclosed).
[[nodiscard]] bool absolute_https_uri(const std::string& uri);

// The events this CCF reports (ADR-0794 PR 3, F1). API_INVOKER_ONBOARDING_CRITERIA_FAILED needs
// CAPIF_Ext1 (TS 29.222 table 8.3.6-1).
[[nodiscard]] bool reported_event(const std::string& event, const std::string& features);

// An invalid attribute of a request: its JSON pointer and why.
// `optional_ie`: the attribute is optional in its schema, so the cause is OPTIONAL_IE_INCORRECT
// rather than MANDATORY_IE_INCORRECT (TS 29.500 table 5.2.7.2-1).
struct InvalidIe {
    std::string pointer;
    std::string reason;
    bool optional_ie = false;
};

// Checks an EventSubscription (or the result of applying an EventSubscriptionPatch) against the
// negotiated `features`, at time `now`:
//  - every event is one this CCF reports;
//  - "eventFilters", when present, has one entry per event (table 8.3.4.2.2-1) and each entry
//    uses only the attributes 5.4.2.2.2 lists for its event;
//  - "eventReq" uses only the ReportingInformation attributes table 8.3.4.1-2 makes applicable to
//    CAPIF; notifMethod PERIODIC and repPeriod are not supported (ADR-0794 PR 3); monDur, when
//    present, is an RFC 3339 time after `now`; maxReportNbr, when present, is at least 1;
//  - "notificationDestination" is an absolute https URI.
// nullopt when the subscription is accepted.
[[nodiscard]] std::optional<InvalidIe>
check_subscription(const sbi_gen::EventSubscription_CAPIF_Events_API& sub,
                   const std::string& features,
                   std::chrono::system_clock::time_point now);

// Removes the attributes of features that were not negotiated: "eventFilters" and "eventReq"
// without Enhanced_event_report, "requestTestNotification" and "websockNotifConfig" always (the
// CCF supports neither Notification_test_event nor Notification_websocket).
void settle_subscription(sbi_gen::EventSubscription_CAPIF_Events_API& sub,
                         const std::string& features);

// The number of reports a subscription may still send before it ends: maxReportNbr, 1 for
// notifMethod ONE_TIME, nullopt when unbounded.
[[nodiscard]] std::optional<long long>
report_limit(const sbi_gen::EventSubscription_CAPIF_Events_API& sub);

// Whether the subscription's monitoring duration (eventReq.monDur) has passed at `now`.
[[nodiscard]] bool expired(const sbi_gen::EventSubscription_CAPIF_Events_API& sub,
                           std::chrono::system_clock::time_point now);

// One occurrence of an event, with what filters match against and what its detail carries.
struct EventOccurrence {
    std::string event;
    std::vector<std::string> api_ids;
    std::vector<std::string> api_invoker_ids;
    std::vector<std::string> aef_ids;
    // SERVICE_API_UPDATE: the API as it now is.
    std::vector<sbi_gen::ServiceAPIDescription> apis;
    // API_INVOKER_ONBOARDING_CRITERIA_FAILED: the criteria that were not met.
    std::vector<sbi_gen::OnboardingCriteria> criteria;
};

// The notification `sub` (identified by `sub_id`) gets for `occ`, or nullopt when it does not
// report it: the event is not subscribed, or the subscription's filter for it does not match.
// A filter attribute matches when it shares a value with the occurrence's; every attribute present
// must match. "eventDetail" is included only with Enhanced_event_report and carries only the
// attribute TS 29.222 table 8.3.4.2.3-1 NOTE allows for the event. `for_invoker` sets whether the
// subscriber is an API invoker: then a ServiceAPIDescription is given without its
// "shareableInfo" (TS 29.222 5.2.2.2 step 2c).
[[nodiscard]] std::optional<sbi_gen::EventNotification_CAPIF_Events_API>
notification_for(const sbi_gen::EventSubscription_CAPIF_Events_API& sub,
                 const std::string& sub_id,
                 const EventOccurrence& occ,
                 bool for_invoker);

} // namespace capif
