#pragma once

// ADR-1004: an NF tells the CHF what is true in the network now, as "the quality of this vehicle is
// missed", so that a price can depend on it (ADR-1003). It uses the CHF's own interface
// `PUT /chf-admin/v1/facts/{subject}/{fact}`, which is not a 3GPP one. One worker sends in order,
// so an older value never comes after a newer one, and each says since when it holds.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <utility>

namespace sbi_core {

// The `charging_facts` setting.
struct ChargingFactsSettings {
    bool enabled = false;
    std::string chf_base_url;
    std::chrono::milliseconds timeout{3000};
    std::chrono::milliseconds retry_interval{2000};
    std::size_t max_queued = 10000;
};

tl::expected<ChargingFactsSettings, std::string>
parse_charging_facts(const nlohmann::json& setting);

class ChargingFacts {
public:
    ChargingFacts(ChargingFactsSettings settings,
                  std::string nf, // for the log: "vae"
                  std::string nf_instance_id,
                  const std::string& nrf_base,
                  http2::TlsConfig tls);
    // Sends what waits as long as the CHF answers, then stops.
    ~ChargingFacts();
    ChargingFacts(const ChargingFacts&) = delete;
    ChargingFacts& operator=(const ChargingFacts&) = delete;

    // Never waits for the CHF. `subject`: a SUPI, a GPSI, a group, "slice-<sst>-<sd>", "network".
    // A value that was told before is not told again. null: it is no longer known. With `until` it
    // is known only until then, and told each time.
    void tell(const std::string& subject,
              const std::string& fact,
              nlohmann::json value,
              std::optional<std::chrono::system_clock::time_point> until = std::nullopt);
    // Waits until the CHF has taken all that was told before, for a charge that is closed right
    // after. False: not in this time.
    bool taken(std::chrono::milliseconds at_most);

private:
    struct Entry {
        std::string subject;
        std::string fact;
        nlohmann::json value;
        std::chrono::system_clock::time_point since;
        std::optional<std::chrono::system_clock::time_point> until;
    };
    bool send(const Entry& entry); // true: nothing is left to do for it
    void run();

    const ChargingFactsSettings settings_;
    const std::string nf_;
    http2::Client client_;
    OAuth2Client oauth_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Entry> queue_;
    std::uint64_t told_count_ = 0; // that ever were in the queue
    std::map<std::pair<std::string, std::string>, nlohmann::json> told_;
    bool stopping_ = false;
    std::thread worker_;
};

// Nothing when the setting does not enable it. Throws std::invalid_argument for one that is wrong.
std::unique_ptr<ChargingFacts> make_charging_facts(const nlohmann::json& config,
                                                   const std::string& nf,
                                                   const std::string& nf_instance_id,
                                                   const std::string& nrf_base,
                                                   const http2::TlsConfig& tls);

} // namespace sbi_core
