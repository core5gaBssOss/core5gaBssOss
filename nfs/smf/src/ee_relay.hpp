#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>

// ADR-0662: Nsmf_EventExposure (TS29508_Nsmf_EventExposure.yaml) delivers PDU_SES_EST and
// PDU_SES_REL, and relays UPF_EVENT subscriptions to the UPF's Nupf_EventExposure: the SMF part of
// UE Communication analytics (TS 23.288 V19.7.0 6.7.3.4 steps 2c-2d; TS 23.502 V19.9.0
// 4.15.4.5.2 steps 3-4; 5.2.26.2.1, "SMF shall use Service Based Interface subscription service
// operation to subscribe this UPF event"). Pure logic here; main.cpp sends.
//
// Disclosed scope:
// - target: one SUPI (`supi`). `anyUeInd`, `groupId` and `gpsi` are not served for UPF_EVENT (the
//   any-UE flow, 4.15.4.5.3, is not built); PDU_SES_EST/REL also accept `anyUeInd` true;
// - filters: `dnn`, `snssai` and `pduSeId` narrow the sessions; `dnai`, `upfId`, `ssId`/`bssId`,
//   the Area of Interest and `appIds` are not applied;
// - one UPF subscription per matching PDU session, created at subscription time for the live
//   sessions and at establishment for later ones, removed at session release and at
//   unsubscription. No UPF relocation handling (4.15.4.5.6);
// - notifMethod ON_EVENT_DETECTION (and absent) maps to the UPF's CONTINUOUS trigger, which the
//   UPF of this build refuses for USER_DATA_USAGE_MEASURES (ADR-0661); PERIODIC and ONE_TIME map
//   one to one.
namespace smf::ee {

inline constexpr const char* kPduSesEst = "PDU_SES_EST";
inline constexpr const char* kPduSesRel = "PDU_SES_REL";
inline constexpr const char* kUpfEvent = "UPF_EVENT";
inline constexpr const char* kSmccExp = "SMCC_EXP"; // ADR-0939

// What a PDU session contributes to an EventNotification and to a UPF subscription. From the SM
// context the SMF stores at establishment.
struct SessionInfo {
    std::string sm_context_ref;
    std::string supi;
    int pdu_session_id = 0;
    std::string dnn;
    nlohmann::json snssai;      // null when unknown
    std::string ue_ipv4;        // empty when the session has none
    std::string ue_ipv6_prefix; // the same
    std::string upf_ip;         // the N4 peer, to pick the UPF instance; empty when unknown
    nlohmann::json more = nlohmann::json::object(); // other members of the EventNotification
};
SessionInfo session_info(const std::string& sm_context_ref, const nlohmann::json& sm_context);

struct Notification {
    std::string uri;
    nlohmann::json body; // NsmfEventExposureNotification
    std::string sub_id;
    std::optional<std::int64_t> max_reports; // the subscription's maxReportNbr
};
// Whether the subscription's `expiry` has passed (TS 29.508 NsmfEventExposure). An unreadable one
// counts as passed, as at the AMF (ADR-0651).
bool expired(const nlohmann::json& sub, std::chrono::system_clock::time_point now);
// PDU_SES_EST / PDU_SES_REL notifications for every stored subscription (NsmfEventExposure, with
// its subId) that has the event and whose target and filters match the session.
std::vector<Notification> session_event_notifications(const std::vector<nlohmann::json>& subs,
                                                      const std::string& event,
                                                      const SessionInfo& session,
                                                      const std::string& timestamp);

// A subscription the SMF cannot relay: the body member (JSON pointer) and why. Answered 400
// OPTIONAL_IE_INCORRECT with invalidParams.
struct Rejection {
    std::string pointer;
    std::string reason;
};

bool has_upf_event(const nlohmann::json& sub);
// Checked when a subscription with UPF_EVENT is created or replaced.
std::optional<Rejection> check_upf_event_subscription(const nlohmann::json& sub);
// Whether `sub` targets this session (SUPI and the dnn/snssai/pduSeId filters).
bool targets(const nlohmann::json& sub, const SessionInfo& session);
// The Nupf_EventExposure CreateEventSubscription bodies for one session: one per EventSubscription
// with UPF_EVENT. Empty when the session has no UE IPv4.
std::vector<nlohmann::json> upf_subscription_bodies(const nlohmann::json& sub,
                                                    const SessionInfo& session);

// The nupf-ee base URL ("https://ip:port") from an NRF SearchResult: the UPF instance whose
// ipv4Addresses has `upf_ip`, else the first instance with an nupf-ee service.
std::optional<std::string> nupf_ee_base(const nlohmann::json& search_result,
                                        const std::string& upf_ip);

// The UPF subscriptions created on behalf of each SMF subscription. Thread-safe.
class UpfLinks {
public:
    struct Link {
        std::string sm_context_ref;
        std::string upf_subscription_url; // absolute, from the UPF's Location
    };
    void add(const std::string& sub_id, Link link);
    // Unsubscription: every link of the subscription.
    std::vector<Link> take_subscription(const std::string& sub_id);
    // Session release: every link of the session, across subscriptions.
    std::vector<Link> take_session(const std::string& sm_context_ref);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, std::vector<Link>> by_sub_;
};

// One worker thread with a bounded queue, so establishment and release never wait on a consumer
// or a UPF. A task offered to a full queue is dropped and false returned (logged by the caller).
class Dispatcher {
public:
    explicit Dispatcher(std::size_t capacity);
    ~Dispatcher();
    Dispatcher(const Dispatcher&) = delete;
    Dispatcher& operator=(const Dispatcher&) = delete;
    bool post(std::function<void()> task);

private:
    void run(std::stop_token stop);
    std::size_t capacity_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<std::function<void()>> tasks_;
    std::jthread worker_;
};

} // namespace smf::ee
