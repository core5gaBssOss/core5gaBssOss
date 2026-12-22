#pragma once
// MO SMS from the SMSF to the SMS-IWMSC (ADR-0843): Niwmsc_SMService_MoForwardSm
// (TS29579_Niwmsc_SMService.yaml, POST {apiRoot}/niwmsc-smservice/v1/mo-sm-infos/{supi}/sendsms),
// TS 23.540 clause 5.2.2 steps 2-5 and 5.2.3, TS 29.579 clause 5.2.2.2.2.
//
//   UE --> AMF --UplinkSMS CP-DATA(RP-DATA [SMS-SUBMIT])--> SMSF     (step 1)
//   SMSF --CP-ACK--> AMF --> UE                                       (at once, main.cpp)
//   SMSF --Nnrf_NFDiscovery SMS_IWMSC, niwmsc-smservice--> NRF        (step 2a)
//   SMSF --MoForwardSm [CP-DATA(RP-DATA)]--> SMS-IWMSC                (step 3)
//   SMS-IWMSC --200 [CP-DATA(RP-ACK / RP-ERROR)] or an error--> SMSF  (steps 4-5, 5.2.3 step 4)
//   SMSF --CP-DATA(RP-ACK / RP-ERROR)--> AMF --> UE                   (step 6; `done` callback)
//
// The binary part sent is the UE's CP-DATA as received and the delivery report is read as the
// CP-DATA reply to it -- the same disclosed reading of "may encode e.g. CP-DATA, CP-ACK, CP-ERROR"
// (TS 29.579 clause 6.1.6.5.2) the SMSF's MtForwardSm already uses (mt_sms.hpp).
//
// Off the SBI request path: the AMF's UplinkSMS is answered SMSF_ACCEPTED without waiting for the
// SC. `workers` threads take jobs from one queue of at most `max_queued`; past that, a job is
// answered at once with RP-ERROR #42 Congestion (TS 24.011 table 8.4 part 1).
//
// Disclosed:
// - The SMS-IWMSC is the first NF profile the NRF returns for SMS_IWMSC with the
//   niwmsc-smservice service (no selection by SUPI/GPSI/location/SC address, step 2a's optional
//   parameters, and no IwmscInfo matching); its base URL is kept for `discovery_cache` seconds.
//   `base_url` in config/smsf.json skips discovery.
// - No SMS-IWMSC found (or discovery failed): the fallback reply, the RP-ERROR of
//   sms_procedures.hpp (step 2b; there is no MAP/Diameter path).
// - Nothing is persisted: a queued MO SMS is lost on SMSF restart (the UE's TR1M then expires).
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "sms_core/sms.hpp"

namespace smsf {

struct IwmscPolicy {
    std::optional<std::string> base_url; // skips NRF discovery when set
    std::chrono::seconds discovery_cache{60};
    std::size_t workers = 4;
    std::size_t max_queued = 256;
};

class IwmscForwarder {
public:
    struct Job {
        std::string supi;
        std::vector<std::uint8_t> payload;  // the UE's CP-DATA as received
        std::uint8_t message_reference = 0; // the RP-DATA's RP-MR
        sms_core::RpMessage fallback;       // the reply when no SMS-IWMSC takes it
        // Called once, on a worker thread (or the caller's, when the queue is full), with the RP
        // reply for the UE.
        std::function<void(const sms_core::RpMessage& reply)> done;
    };

    IwmscForwarder(IwmscPolicy policy,
                   std::string nrf_base_url,
                   std::string smsf_instance_id,
                   sbi_core::http2::TlsConfig tls);
    ~IwmscForwarder();
    IwmscForwarder(const IwmscForwarder&) = delete;
    IwmscForwarder& operator=(const IwmscForwarder&) = delete;

    void submit(Job job);

private:
    void run();
    sms_core::RpMessage forward(const Job& job);
    std::optional<std::string> iwmsc_base();

    IwmscPolicy policy_;
    std::string nrf_base_url_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client nrf_oauth_;   // scope nnrf-disc
    sbi_core::OAuth2Client iwmsc_oauth_; // scope niwmsc-smservice, target SMS_IWMSC
    std::mutex base_mutex_;
    std::optional<std::string> cached_base_;
    std::chrono::steady_clock::time_point cached_at_{};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    bool stopping_ = false;
    std::vector<std::thread> workers_;
};

} // namespace smsf
