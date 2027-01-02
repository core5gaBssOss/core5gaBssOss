#pragma once

// Namf_EventExposure_Notify (TS 23.502 V19.9.0 5.2.2.3.4, TS 29.518 V19.8.0 5.3.2.4.1; callback
// onEventReport of TS29518_Namf_EventExposure.yaml, body AmfEventNotification, 204 expected).
// ADR-0651. Until this, the AMF stored Namf_EventExposure subscriptions and never notified them
// (subscriptions.hpp's disclosed gap). Three UE events are delivered, from the NGAP paths that
// already host the LI hooks:
//   - registration (REGISTRATION ACCEPT sent): REGISTRATION_STATE_REPORT (rmState REGISTERED) and
//     LOCATION_REPORT (the UplinkNASTransport's UserLocationInformation);
//   - deregistration (UE-originated, ADR-0393): REGISTRATION_STATE_REPORT (DEREGISTERED);
//   - location change (PathSwitchRequest acknowledged, HandoverNotify): LOCATION_REPORT.
// They are the AMF inputs of TS 23.288 V19.7.0 Table 6.7.2.2-1 (UE mobility: SUPI, the TA or cell
// the UE enters, timestamp) and the MM registration state the NWDAF and DCCF consume.
//
// Disclosed, not implemented (each listed in ADR-0651):
//   - targets: anyUE, supi and includeSupiList are matched; groupId is not (needs the UDM's group
//     membership), gpsi/pei-only subscriptions are not; excludeSupiList is honoured.
//   - PRESENCE_IN_AOI_REPORT (ADR-0921): areas of tracking areas or NR cells in areaList, from the
//     UE's last known location. Its registration area is the one tracking area it is in, so
//     adjustAoIOnRa changes nothing. Not presenceInfoList, notifyForGroupList and
//     notifyForSnssaiDnnList: such an event reports nothing.
//   - UES_IN_AREA_REPORT: only as an immediate report from the last known locations (ADR-0899).
//   - triggers: ONE_TIME (also when options is absent, TS 29.518 6.2.6.2.2 options: "absence ...
//   shall be
//     interpreted as ONE_TIME") and CONTINUOUS. PERIODIC only for
//     SIGNALLING_MEASUREMENT_UE_RELATED_REPORT (ADR-0945); else it is stored and never reported.
//   - immediateFlag for other events than UES_IN_AREA_REPORT and PRESENCE_IN_AOI_REPORT, and the
//   ONE_TIME LOCATION_REPORT
//     "current location after the subscription", are not served.
//   - event filters (areaList, locationFilterList, ...) are ignored: every matching event reports.
//   - NR location only; an E-UTRA or non-3GPP location is not reported.
//   - subscription-change notifications (SUBSCRIPTION_ID_CHANGE/ADDITION) need a second AMF.

#include "sbi_core/http2_client.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "access.hpp"
#include "li_core/xiri.hpp"
#include "subscriptions.hpp"

namespace amf {

struct UeEvent {
    enum class Kind { Registered, Deregistered, LocationChanged };
    Kind kind = Kind::Registered;
    std::string supi;
    std::optional<sbi_gen::UserLocation> location; // NR only, see to_sbi_user_location
    std::chrono::system_clock::time_point at;
    Access access = Access::ThreeGpp;
};

// TS 29.571 NrLocation from the NGAP UserLocationInformation the LI code already decodes
// (li_location.hpp). nullopt for an E-UTRA-only location (not reported, disclosed above).
std::optional<sbi_gen::UserLocation> to_sbi_user_location(const li_core::xiri::UserLocation& uli);

// ADR-0899: the last known NR location of each registered UE.
class UeLocations {
public:
    void note(const UeEvent& event);
    // UEs whose last known location is in one of the areas (tracking areas or NR cells).
    std::int64_t count_in(const std::vector<sbi_gen::AmfEventArea>& areas) const;
    std::optional<sbi_gen::NrLocation> of(const std::string& supi) const;
    // Since when that location is known (ADR-1114).
    std::optional<std::chrono::system_clock::time_point> since(const std::string& supi) const;
    std::vector<std::pair<std::string, sbi_gen::NrLocation>> all() const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, sbi_gen::NrLocation> locations_;
    std::unordered_map<std::string, std::chrono::system_clock::time_point> since_;
};

// ADR-0921, TS 29.518 table 6.2.6.3.3-1 PRESENCE_IN_AOI_REPORT, TS 23.502 Annex D.1: what each
// subscription was told last of the UEs in and out of its areas.
class AreaPresence {
public:
    // The first reports of subscription `id`, from the last known locations: of each UE it names,
    // or for any UE of those in an area (of nobody when there is none).
    std::vector<sbi_gen::AmfEventReport> first(const std::string& id,
                                               const sbi_gen::AmfEventSubscription& sub,
                                               const UeLocations& locations,
                                               std::chrono::system_clock::time_point now);
    // The reports for an event of a UE: nothing when it is where it was.
    std::vector<sbi_gen::AmfEventReport>
    changed(const std::string& id, const sbi_gen::AmfEventSubscription& sub, const UeEvent& event);
    void forget_if(const std::function<bool(const std::string& id)>& gone);

private:
    std::mutex mutex_;
    // By subscription, then by SUPI and index of the event: the state in each area.
    std::unordered_map<std::string,
                       std::map<std::pair<std::string, std::size_t>, std::vector<std::string>>>
        told_;
};

// ADR-0899, TS 29.518 5.3.2.2.2: the reports for the answer to a new subscription: the number of
// UEs in an area for each UES_IN_AREA_REPORT with immediateFlag, and with `presence` who is in an
// area for each PRESENCE_IN_AOI_REPORT with it. `done` is set when the subscription has nothing
// more to report (ONE_TIME, and every event is in the answer).
std::vector<sbi_gen::AmfEventReport> immediate_reports(const sbi_gen::AmfEventSubscription& sub,
                                                       const UeLocations& locations,
                                                       std::chrono::system_clock::time_point now,
                                                       bool& done,
                                                       AreaPresence* presence = nullptr,
                                                       const std::string& id = {});

// What one subscription produces for one event. `reports_sent` is how many reports this
// subscription has already produced; `last` is set when this report exhausts it (ONE_TIME, or
// CONTINUOUS reaching maxReports), which the caller turns into removing the subscription.
// nullopt when the subscription does not cover this UE or this event, or has expired. `presence`:
// the reports of AreaPresence for this event.
std::optional<sbi_gen::AmfEventNotification>
build_notification(const sbi_gen::AmfEventSubscription& sub,
                   const UeEvent& event,
                   std::int64_t reports_sent,
                   const std::string& amf_instance_id,
                   bool& last,
                   std::vector<sbi_gen::AmfEventReport> presence = {});

// ADR-0945, TS 29.518 6.2.6.2.42 and 6.2.6.2.43: how many requests each UE sent and how many the
// AMF refused, for the subscriptions to SIGNALLING_MEASUREMENT_UE_RELATED_REPORT, once per their
// repPeriod. Only requests whose UE is known for certain (authenticated, or integrity protected)
// count: one that merely names a UE could come from anybody. Counted from the moment the
// notifier sees a subscription.
class SignallingCounts {
public:
    struct Notice {
        std::string id;
        std::vector<sbi_gen::AmfEventNotification> notifications; // at most kUes UEs in each
        bool last = false;                                        // remove the subscription
    };
    static constexpr std::size_t kUes = 1000;

    // `type`: a UeSignallingType. With `rejected`, the answer to a request that is counted already.
    void note(const std::string& supi, const std::string& type, bool rejected = false);

    // What is due at `now` among all the subscriptions there are.
    std::vector<Notice>
    due(const std::vector<std::pair<std::string, sbi_gen::AmfEventSubscription>>& subscriptions,
        const std::string& amf_instance_id,
        std::chrono::system_clock::time_point now);

private:
    struct Count {
        std::int64_t requests = 0;
        std::int64_t rejected = 0;
    };
    struct Open {
        sbi_gen::AmfEventSubscription sub;
        std::chrono::system_clock::time_point since;
        std::int64_t reports = 0;
        std::map<std::string, std::map<std::string, Count>> ues;
    };
    std::atomic<bool> any_{false}; // so that the signalling path takes no lock without one
    std::mutex mutex_;
    std::unordered_map<std::string, Open> open_;
};

// Why a subscription to that report cannot be served.
std::optional<std::string> signalling_error(const sbi_gen::AmfEventSubscription& sub);

// Delivers notifications off the NGAP threads: one worker thread, bounded queue (REVIEW-5ae0ef1
// SUS-02). A full queue drops the event with a warning, never blocks the NGAP procedure. The
// notification carries no access token: TS 33.501 13.4.1.0 exempts notifications.
class EventExposureNotifier {
public:
    EventExposureNotifier(AmfEventSubscriptionStore& subscriptions,
                          AmfEventSubscriptionStore& set_subscriptions,
                          UeLocations& locations,
                          AreaPresence& presence,
                          sbi_core::http2::TlsConfig client_tls,
                          std::string amf_instance_id,
                          std::size_t queue_capacity);
    EventExposureNotifier(const EventExposureNotifier&) = delete;
    EventExposureNotifier& operator=(const EventExposureNotifier&) = delete;
    ~EventExposureNotifier();

    void on_event(UeEvent event);
    SignallingCounts& signalling() { return signalling_; }

private:
    void run(std::stop_token st);
    void deliver(const UeEvent& event);
    void deliver_from(AmfEventSubscriptionStore& store, const UeEvent& event);
    void deliver_signalling();
    // Whether the consumer has ended the subscription by its answer.
    bool send(const std::string& id,
              const sbi_gen::AmfEventSubscription& sub,
              const sbi_gen::AmfEventNotification& notification,
              const std::string& about);

    AmfEventSubscriptionStore& subscriptions_;
    AmfEventSubscriptionStore& set_subscriptions_;
    UeLocations& locations_;
    AreaPresence& presence_;
    SignallingCounts signalling_;
    sbi_core::http2::Client client_;
    const std::string amf_instance_id_;
    const std::size_t capacity_;
    // Reports already sent per subscription id (ids are unique across the two stores: their
    // prefixes differ). Touched only on the worker thread.
    std::unordered_map<std::string, std::int64_t> reports_sent_;

    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<UeEvent> queue_;
    std::jthread thread_; // last member: started after, and joined before, the others
};

} // namespace amf
