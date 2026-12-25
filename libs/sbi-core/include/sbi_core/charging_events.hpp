#pragma once

// One-time events (TS 32.290 5.3.2.2, PEC and IEC) on Nchf_ConvergedCharging, for an NF that
// charges single events and not sessions: the AMF for registrations (ADR-0895), the NEF for API
// calls (ADR-0897). Workers send, so nothing waits for the CHF; an event the CHF did not take is
// repeated with the same idempotency key (TS 29.500 5.2.8), so it makes one CDR. What still waits
// when the NF stops is lost: it is kept in memory only.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

namespace sbi_core {

struct ChargingEventSettings {
    std::chrono::milliseconds timeout{3000};
    std::chrono::milliseconds retry_interval{2000}; // doubled up to retry_interval_max
    std::chrono::milliseconds retry_interval_max{60000};
    std::size_t workers = 2;
    std::size_t max_queued = 10000;
};

struct ChargingEvent {
    std::string chf_base_url;
    std::string body; // ChargingDataRequest
    std::string idempotency_key;
    std::string what; // for the log
};

class ChargingEvents {
public:
    ChargingEvents(ChargingEventSettings settings,
                   std::string nf, // for the log: "amf"
                   std::string nf_instance_id,
                   const std::string& nrf_base,
                   http2::TlsConfig tls);
    // Sends what is queued and was not tried yet, as long as the CHF answers, then stops.
    ~ChargingEvents();
    ChargingEvents(const ChargingEvents&) = delete;
    ChargingEvents& operator=(const ChargingEvents&) = delete;

    void report(ChargingEvent event); // never waits for the CHF
    // One attempt, now: the CHF's answer.
    tl::expected<http2::ClientResponse, std::string> ask(const ChargingEvent& event);

private:
    using Clock = std::chrono::steady_clock;
    struct Entry {
        ChargingEvent event;
        std::size_t attempts = 0;
    };
    bool send(Entry& entry); // true: nothing is left to do for it
    void run();

    const ChargingEventSettings settings_;
    const std::string nf_;
    http2::Client client_;
    OAuth2Client oauth_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::multimap<Clock::time_point, Entry> queue_;
    bool stopping_ = false;
    bool unanswered_ = false; // the last request
    std::vector<std::thread> workers_;
};

} // namespace sbi_core
