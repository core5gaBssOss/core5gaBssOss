#pragma once

// The SMS-GMSC side (TS 23.540 5.1.2, 5.1.5, 5.1.8): a queued message is delivered by
//   Nudm_UECM_SendRoutingInfoForSM (GPSI)            -> the recipient's SUPI and serving SMSF
//   Nsmsf_SMService_MtForwardSm (SUPI, CP-DATA(RP-DATA [SMS-DELIVER]))  -> the UE's report
// and when the recipient cannot take it now (no SMSF registered, UE unreachable, memory full) the
// SMS-GMSC subscribes at the UDM for UE_REACHABILITY_FOR_SMS / UE_MEMORY_AVAILABLE_FOR_SMS
// (Nudm_EE, 5.1.5 step 11) and delivers again when the UDM notifies (5.1.8 step 5).
//
// Disclosed simplifications / not conformant yet (ADR-0844):
// - The UDM and the SMSF are reached at configured base URLs (`udm_base_url`, `smsf_base_url`),
//   not discovered. With one SMSF (the lab) that is the same SMSF. An SMS router or an IP-SM-GW is
//   found through the NRF by the instance that the UDM names (ADR-1106).
// - Nudm_ReportSMDeliveryStatus (5.1.2 step 8 / 5.1.5 step 8) is not sent: the YAML gives
//   SmDeliveryStatus.smStatusReport only as `type: string`, and the text that defines its values
//   (TS 29.503) is not on disk -- an invented value would be worse than no report.
// - No SMS-STATUS-REPORT to the originator (TP-SRR ignored), no failure report to the SC
//   (5.1.5 step 10): the SC and the SMS-GMSC are one process, the outcome is the row's state.
// - A retry timer (`retry_seconds`) runs besides the UDM's alert, so a notification that never
//   comes cannot strand a message until it expires.

#include "sbi_core/http2_client.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "sms_routing/sms_routing.hpp"
#include "store.hpp"

namespace smsc {

inline constexpr const char* kEventReachability = "UE_REACHABILITY_FOR_SMS";
inline constexpr const char* kEventMemory = "UE_MEMORY_AVAILABLE_FOR_SMS";

enum class Verdict {
    Delivered,
    Absent,        // no SMSF / UE not reachable: wait for UE_REACHABILITY_FOR_SMS
    MemoryFull,    // the UE's RP-ERROR #22: wait for UE_MEMORY_AVAILABLE_FOR_SMS
    UnknownUser,   // the UDM knows no such subscriber: failed for good
    Rejected,      // the UE refused it (another RP-Cause): failed for good
    TryAgainLater, // no answer, congestion, an unexpected answer
};

struct Outcome {
    Verdict verdict = Verdict::TryAgainLater;
    std::string why;
};

// The SendRoutingInfoForSM answer when it is not 200.
Outcome classify_routing_error(long status, const std::string& cause);
// The MtForwardSm answer when it is not 200.
Outcome classify_mt_error(long status, const std::string& cause);
// The delivery report in the MtForwardSm 200: CP-DATA(RP-ACK / RP-ERROR) from the UE.
Outcome classify_mt_report(std::span<const std::uint8_t> report, std::uint8_t message_reference);

// The MtForwardSm payload: CP-DATA (TI flag 0, TI 0) carrying RP-DATA (network -> MS) with
// RP-OA = the SC address and the SMS-DELIVER, its TP-MMS set from `more_waiting`.
Bytes mt_payload(const ClaimedMessage& m, const std::string& sc_address_digits);
std::uint8_t mt_message_reference(const ClaimedMessage& m);

struct GmscConfig {
    std::string nrf_base_url;
    std::string udm_base_url;
    std::string smsf_base_url;
    std::string sc_address;        // E.164 digits, the RP-OA of every MT RP-DATA
    std::string callback_base_url; // this SMSC's own https://host:port, for the UDM's notify
    std::size_t workers = 2;
    std::chrono::milliseconds poll_interval{1000};
    std::chrono::seconds lease{120};
    std::chrono::seconds retry{300};          // absent / memory full, besides the UDM alert
    std::chrono::seconds transient_retry{30}; // no answer, congestion
    std::chrono::seconds retention{86400};    // finished rows kept this long
};

// Where the UDM's notifications come in (a consumer-chosen callback URI, TS 29.503 EeSubscription
// callbackReference); {gpsi} names the recipient the subscription was made for.
inline constexpr const char* kAlertPath = "/smsc-callbacks/v1/ue-sms-events/{gpsi}";

class Gmsc {
public:
    Gmsc(SmsStore& store, GmscConfig config, sbi_core::http2::TlsConfig tls);
    ~Gmsc();
    Gmsc(const Gmsc&) = delete;
    Gmsc& operator=(const Gmsc&) = delete;

    // A message was queued: wake a worker now rather than at the next poll.
    void nudge();
    // TS 23.540 5.1.8 step 3-5: the UDM says the recipient can take SMS (one MonitoringReport
    // array as received). Returns how many messages became due.
    std::size_t on_alert(const std::string& recipient_gpsi, const std::string& event_type);

    // One delivery attempt, as a worker makes it (exposed for tests).
    Outcome deliver(const ClaimedMessage& m);

private:
    void run(const std::stop_token& stop);
    void settle(const ClaimedMessage& m, const Outcome& o);
    void subscribe_alert(const std::string& recipient_gpsi, const char* event_type);

    SmsStore& store_;
    GmscConfig config_;
    sbi_core::http2::Client client_;
    sms_routing::Finder finder_; // the SMS router and the IP-SM-GW
    std::mutex mutex_;
    std::condition_variable_any cv_;
    bool nudged_ = false;
    std::vector<std::jthread> workers_;
};

} // namespace smsc
