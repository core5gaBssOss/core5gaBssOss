#pragma once

// ADR-0896: Nudm_UECM_DeregistrationNotification (TS 29.503 5.3.2.3.2, 6.2.5.2) to an AMF that no
// longer serves a UE: another AMF has registered (TS 23.502 4.2.2.2.2 step 14d), or the operator
// ends the registration (4.2.2.3.3 step 1). A worker sends, so no request to the UDM waits for an
// AMF. What still waits when the UDM stops is lost: it is kept in memory only.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

namespace udm {

// The `amf_deregistration_notice` setting.
struct DeregistrationNoticeSettings {
    bool enabled = true;
    std::chrono::milliseconds timeout{3000};
    std::chrono::milliseconds retry_interval{1000}; // doubled after each attempt
    std::size_t attempts = 4;
    std::size_t workers = 2;
    std::size_t max_queued = 10000;
};

tl::expected<DeregistrationNoticeSettings, std::string>
parse_deregistration_notice(const nlohmann::json& setting);

// The reason for the AMF of `before` when `now` replaces its registration; none when no notice is
// due: no AMF was registered, it has purged the UE, or it is the same AMF.
std::optional<std::string> replaced_reason(const std::optional<nlohmann::json>& before,
                                           const nlohmann::json& now);

class DeregistrationNotice {
public:
    DeregistrationNotice(DeregistrationNoticeSettings settings, sbi_core::http2::TlsConfig tls);
    ~DeregistrationNotice(); // sends what was not tried yet, then stops
    DeregistrationNotice(const DeregistrationNotice&) = delete;
    DeregistrationNotice& operator=(const DeregistrationNotice&) = delete;

    // `registration`: the AMF's own, with its deregCallbackUri. Without one nothing is sent (the
    // MAP server's records have none).
    void send(const std::string& supi,
              const nlohmann::json& registration,
              const std::string& access_type,
              const std::string& reason);

private:
    using Clock = std::chrono::steady_clock;
    struct Entry {
        std::string supi;
        std::string url;
        std::string body;
        std::size_t attempts = 0;
    };
    bool post(Entry& entry); // true: nothing is left to do for it
    void run();

    const DeregistrationNoticeSettings settings_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::multimap<Clock::time_point, Entry> queue_;
    bool stopping_ = false;
    std::vector<std::thread> workers_;
};

} // namespace udm
