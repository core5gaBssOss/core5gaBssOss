#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "downlink.hpp"
#include "usage_meter.hpp"

// ADR-0661: the UPF's USER_DATA_USAGE_MEASURES event (TS29564_Nupf_EventExposure.yaml), the
// UPF input of UE Communication analytics (TS 23.288 V19.7.0 6.7.3.4 step 2f, TS 23.502 4.15.4).
// Pure logic: what a subscription asks for, which session it names, when a report is due and
// what the NotificationData carries. main.cpp reads the counters and sends the POST.
//
// Disclosed scope:
// - one session, selected by the subscription's `ueIpAddress`: its `ipv4Addr` (the UE IP of the
//   session's downlink PDR, ADR-0645), or its `ipv6Addr` or `ipv6Prefix` (ADR-0881, a /64 or
//   longer); no `anyUe`, no selection by SUPI alone
//   (the UPF is not told the SUPI over N4);
// - `measurementTypes` VOLUME_MEASUREMENT only and `granularityOfMeasurement` PER_SESSION or
//   PER_FLOW (ADR-0942): no per-application measurement, no throughput, no packet counts (the URR
//   counts octets, ADR-0646). PER_FLOW tells the session and, one by one, the flows of its SDF
//   PDRs that had traffic; `trafficFilters` would name others, and is refused;
// - triggers ONE_TIME and PERIODIC; CONTINUOUS is refused;
// - the volumes are the URR's cumulative counts, so a session with no URR (no quota from the
//   CHF) has nothing to report and gets no notification;
// - no muting, no sampling ratio, no partitioning, no bundling, no SUBSCRIPTION_TERMINATION
//   report when maxReports or expiry ends a subscription;
// - `expiry` is read only as a UTC DateTime (Z or +00:00); another offset is refused.
namespace upf::usage_exposure {

using Clock = std::chrono::system_clock;

inline constexpr const char* kUserDataUsageMeasures = "USER_DATA_USAGE_MEASURES";

enum class Trigger { kOneTime, kPeriodic };

struct Plan {
    std::string notify_uri;
    std::string correlation_id;
    pfcp_core::UeAddresses ue; // one of the two
    Trigger trigger = Trigger::kOneTime;
    std::chrono::seconds rep_period{0};
    bool immediate = false;
    std::optional<int> max_reports;
    std::optional<Clock::time_point> expiry;
    // Echoed into each NotificationItem when the subscription carried them.
    nlohmann::json supi;
    nlohmann::json dnn;
    nlohmann::json snssai;
    bool per_flow = false; // granularityOfMeasurement PER_FLOW
};

// A subscription this UPF cannot serve: the body member (a JSON pointer under the
// CreateEventSubscription body) and why. Answered 400 OPTIONAL_IE_INCORRECT with invalidParams.
struct Rejection {
    std::string pointer;
    std::string reason;
};

// std::monostate: the subscription has no USER_DATA_USAGE_MEASURES event; it is stored as before
// (ADR-0203) and nothing reports it.
using PlanResult = std::variant<std::monostate, Plan, Rejection>;
PlanResult plan_for(const nlohmann::json& upf_event_subscription);

// TS29571 TrafficVolume: '^\d+(\.\d+)? (B|kB|MB|GB|TB)$'. Always whole octets with unit B, so
// nothing is rounded.
std::string traffic_volume(std::uint64_t octets);

// TS29571 DateTime (RFC 3339, UTC, second resolution).
std::string date_time(Clock::time_point t);
std::optional<Clock::time_point> parse_date_time(const std::string& s);

// One NotificationItem (eventType, ueIpv4Addr or ueIpv6Prefix, timeStamp, startTime,
// userDataUsageMeasurements with the volumeMeasurement of the session, then for PER_FLOW one with
// flowInfo for each flow that had traffic).
struct Measured {
    usage::Volumes session;
    std::vector<std::pair<std::string, usage::Volumes>> flows{}; // by flow description
};
nlohmann::json notification_item(const Plan& plan,
                                 const Measured& measured,
                                 Clock::time_point now,
                                 Clock::time_point start);
// NotificationData: notificationItems and correlationId.
nlohmann::json notification_data(const Plan& plan, nlohmann::json item);

// The subscriptions being reported, keyed by subscriptionId. Thread-safe: the SBI thread adds,
// changes and removes; the reporting thread asks what is due.
class Reporter {
public:
    void add(const std::string& subscription_id, Plan plan, Clock::time_point now);
    void remove(const std::string& subscription_id);

    struct Due {
        std::string subscription_id;
        Plan plan;
        Clock::time_point start;
        bool last = false;    // the subscription ends after this report (ONE_TIME, maxReports)
        bool expired = false; // past its expiry: no report, the subscription ends
    };
    // The reports due at `now`, each counted as sent, and the subscriptions past their expiry.
    // Both expired subscriptions and those whose last report this is are dropped from the
    // reporter; the caller removes them from the subscription store too.
    std::vector<Due> due(Clock::time_point now);
    // A report that went out outside due() (the immediate report in the 201's reportList).
    // Returns false when that was the subscription's last report.
    bool count_report(const std::string& subscription_id, Clock::time_point now);

    std::size_t size() const;

private:
    struct Entry {
        Plan plan;
        Clock::time_point start;
        Clock::time_point next;
        int sent = 0;
    };
    bool last_after_send(const Entry& e) const;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, Entry> entries_;
};

// UE address -> the session's uplink TEID (the key of every Datapath per-session operation). Filled
// from the downlink Create PDR's UE IP (ADR-0645), emptied at Session Deletion. Thread-safe.
class SessionByUeIp {
public:
    void put(const pfcp_core::UeAddresses& ue, std::uint32_t teid);
    std::optional<std::uint32_t> get(const pfcp_core::UeAddresses& ue) const;
    void remove_teid(std::uint32_t teid);

private:
    mutable std::mutex mutex_;
    downlink::SessionByAddress teid_by_address_;
    std::unordered_map<std::uint32_t, pfcp_core::UeAddresses> addresses_by_teid_;
};

} // namespace upf::usage_exposure
