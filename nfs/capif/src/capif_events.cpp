#include "capif_events.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <string_view>

#include "capif_logic.hpp"

namespace capif {

namespace {

using Ev = sbi_gen::CAPIFEvent;

bool is_service_api_event(const std::string& e) {
    return e == Ev::SERVICE_API_AVAILABLE || e == Ev::SERVICE_API_UNAVAILABLE ||
           e == Ev::SERVICE_API_UPDATE;
}

bool is_invoker_event(const std::string& e) {
    return e == Ev::API_INVOKER_ONBOARDED || e == Ev::API_INVOKER_OFFBOARDED ||
           e == Ev::API_INVOKER_UPDATED || e == Ev::API_INVOKER_AUTHORIZATION_REVOKED;
}

// Whether `have` and `want` share a value.
bool intersects(const std::vector<std::string>& have, const std::vector<std::string>& want) {
    return std::ranges::any_of(
        want, [&have](const auto& w) { return std::ranges::find(have, w) != have.end(); });
}

} // namespace

bool absolute_https_uri(const std::string& uri) {
    constexpr std::string_view kScheme = "https://";
    if (uri.size() <= kScheme.size() ||
        !std::equal(kScheme.begin(), kScheme.end(), uri.begin(), [](char a, char b) {
            return a == std::tolower(static_cast<unsigned char>(b));
        })) {
        return false;
    }
    const char first = uri[kScheme.size()];
    return first != '/' && first != '?' && first != '#';
}

bool reported_event(const std::string& event, const std::string& features) {
    if (is_service_api_event(event) || is_invoker_event(event)) {
        return true;
    }
    return event == Ev::API_INVOKER_ONBOARDING_CRITERIA_FAILED &&
           has_feature(features, kFeatureEventsCapifExt1);
}

std::optional<InvalidIe> check_subscription(const sbi_gen::EventSubscription_CAPIF_Events_API& sub,
                                            const std::string& features,
                                            std::chrono::system_clock::time_point now) {
    if (sub.events.empty()) {
        return InvalidIe{"/events", "at least one event (minItems 1)"};
    }
    for (std::size_t i = 0; i < sub.events.size(); ++i) {
        if (!reported_event(sub.events[i].value, features)) {
            return InvalidIe{"/events/" + std::to_string(i),
                             sub.events[i].value + " is not reported by this CCF"};
        }
    }
    if (!absolute_https_uri(sub.notificationDestination)) {
        return InvalidIe{"/notificationDestination",
                         "not an absolute https URI (CAPIF notifications are sent over TLS)"};
    }
    if (sub.eventFilters) {
        // Table 8.3.4.2.2-1: the nth filter corresponds to the nth event.
        if (sub.eventFilters->size() != sub.events.size()) {
            return InvalidIe{"/eventFilters", "one entry per entry of events", true};
        }
        for (std::size_t i = 0; i < sub.events.size(); ++i) {
            const auto& e = sub.events[i].value;
            const auto& f = (*sub.eventFilters)[i];
            const std::string at = "/eventFilters/" + std::to_string(i);
            // 5.4.2.2.2: the filter attributes each event takes.
            if (is_service_api_event(e) && (f.apiInvokerIds || f.aefIds)) {
                return InvalidIe{at, "an event filter for " + e + " takes apiIds only", true};
            }
            if (is_invoker_event(e) && (f.apiIds || f.aefIds)) {
                return InvalidIe{
                    at, "an event filter for " + e + " takes apiInvokerIds only", true};
            }
        }
    }
    if (sub.eventReq) {
        const auto& r = *sub.eventReq;
        // Table 8.3.4.1-2: only immRep, notifMethod, maxReportNbr, monDur and repPeriod apply.
        if (r.sampRatio || r.partitionCriteria || r.grpRepTime || r.notifFlag ||
            r.notifFlagInstruct || r.mutingSetting) {
            return InvalidIe{"/eventReq",
                             "only immRep, notifMethod, maxReportNbr, monDur and repPeriod apply "
                             "to CAPIF (TS 29.222 table 8.3.4.1-2)",
                             true};
        }
        if (r.notifMethod &&
            r.notifMethod->value == sbi_gen::NotificationMethod_Nsmf_EventExposure::PERIODIC) {
            return InvalidIe{"/eventReq/notifMethod", "PERIODIC reporting is not supported", true};
        }
        if (r.repPeriod) {
            return InvalidIe{"/eventReq/repPeriod", "periodic reporting is not supported", true};
        }
        if (r.maxReportNbr && *r.maxReportNbr < 1) {
            return InvalidIe{"/eventReq/maxReportNbr", "at least 1", true};
        }
        if (r.monDur) {
            const auto end = sbi_core::parse_rfc3339(*r.monDur);
            if (!end) {
                return InvalidIe{"/eventReq/monDur", "not an RFC 3339 date-time", true};
            }
            if (*end <= now) {
                return InvalidIe{"/eventReq/monDur", "already passed", true};
            }
        }
    }
    return std::nullopt;
}

void settle_subscription(sbi_gen::EventSubscription_CAPIF_Events_API& sub,
                         const std::string& features) {
    if (!has_feature(features, kFeatureEnhancedEventReport)) {
        sub.eventFilters = std::nullopt;
        sub.eventReq = std::nullopt;
    }
    sub.requestTestNotification = std::nullopt; // Notification_test_event not supported
    sub.websockNotifConfig = std::nullopt;      // Notification_websocket not supported
}

std::optional<long long> report_limit(const sbi_gen::EventSubscription_CAPIF_Events_API& sub) {
    if (!sub.eventReq) {
        return std::nullopt;
    }
    std::optional<long long> limit;
    if (sub.eventReq->maxReportNbr) {
        limit = *sub.eventReq->maxReportNbr;
    }
    if (sub.eventReq->notifMethod && sub.eventReq->notifMethod->value ==
                                         sbi_gen::NotificationMethod_Nsmf_EventExposure::ONE_TIME) {
        limit = 1;
    }
    return limit;
}

bool expired(const sbi_gen::EventSubscription_CAPIF_Events_API& sub,
             std::chrono::system_clock::time_point now) {
    if (!sub.eventReq || !sub.eventReq->monDur) {
        return false;
    }
    const auto end = sbi_core::parse_rfc3339(*sub.eventReq->monDur);
    return end.has_value() && *end <= now;
}

std::optional<sbi_gen::EventNotification_CAPIF_Events_API>
notification_for(const sbi_gen::EventSubscription_CAPIF_Events_API& sub,
                 const std::string& sub_id,
                 const EventOccurrence& occ,
                 bool for_invoker) {
    const auto features = sub.supportedFeatures.value_or("0");
    bool reported = false;
    for (std::size_t i = 0; i < sub.events.size() && !reported; ++i) {
        if (sub.events[i].value != occ.event) {
            continue;
        }
        if (!sub.eventFilters || i >= sub.eventFilters->size()) {
            reported = true;
            continue;
        }
        const auto& f = (*sub.eventFilters)[i];
        reported = (!f.apiIds || intersects(occ.api_ids, *f.apiIds)) &&
                   (!f.apiInvokerIds || intersects(occ.api_invoker_ids, *f.apiInvokerIds)) &&
                   (!f.aefIds || intersects(occ.aef_ids, *f.aefIds));
    }
    if (!reported) {
        return std::nullopt;
    }
    sbi_gen::EventNotification_CAPIF_Events_API n;
    n.subscriptionId = sub_id;
    n.events.value = occ.event;
    if (has_feature(features, kFeatureEnhancedEventReport)) {
        // Table 8.3.4.2.3-1 NOTE: one attribute, chosen by the event.
        sbi_gen::CAPIFEventDetail d;
        bool any = false;
        if ((occ.event == Ev::SERVICE_API_AVAILABLE || occ.event == Ev::SERVICE_API_UNAVAILABLE) &&
            !occ.api_ids.empty()) {
            d.apiIds = occ.api_ids;
            any = true;
        } else if (occ.event == Ev::SERVICE_API_UPDATE && !occ.apis.empty()) {
            std::vector<sbi_gen::ServiceAPIDescription> apis;
            for (const auto& a : occ.apis) {
                apis.push_back(for_invoker ? capif::for_invoker(a) : a);
            }
            d.serviceAPIDescriptions = std::move(apis);
            any = true;
        } else if (is_invoker_event(occ.event) && !occ.api_invoker_ids.empty()) {
            d.apiInvokerIds = occ.api_invoker_ids;
            any = true;
        } else if (occ.event == Ev::API_INVOKER_ONBOARDING_CRITERIA_FAILED &&
                   !occ.criteria.empty()) {
            d.onboardingCriteria = occ.criteria;
            any = true;
        }
        if (any) {
            n.eventDetail = std::move(d);
        }
    }
    return n;
}

} // namespace capif
