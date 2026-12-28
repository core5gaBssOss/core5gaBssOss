#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

#include "nf_config/state_map.hpp"

namespace smf {

// ADR-0963: the requests that open or close a charging session (Nchf_ConvergedCharging Create and
// Release) and that the CHF has not answered. The CHF may have worked on one whose answer was lost,
// and a session nobody closes keeps its customer's money. So it is sent again, with the same
// idempotency key (TS 29.500 5.2.8), until there is an answer, also after a restart. A session that
// such a Create opened is then released: the UE was refused long ago. Thread-safe.
class ChfRequests {
public:
    using Clock = std::chrono::steady_clock;
    struct Request {
        std::string network; // whose CHF, empty: this network's
        std::string path;    // below /chargingdata: empty for a Create, else "/{ref}/release"
        nlohmann::json body; // ChargingDataRequest
    };
    // The HTTP status and, of a 201, the ChargingDataRef. nullopt: no answer.
    struct Answer {
        int status = 0;
        std::string ref;
    };
    using Send =
        std::function<std::optional<Answer>(const std::string& key, const Request& request)>;

    struct Pauses {
        std::chrono::milliseconds first{1000}; // doubles with each try
        std::chrono::milliseconds longest{30000};
        std::chrono::seconds give_up{std::chrono::hours(24)};
    };

    // Sends what `state` still has at once.
    ChfRequests(Send send, nf_config::StateMap* state, Pauses pauses);
    ChfRequests(Send send, nf_config::StateMap* state)
        : ChfRequests(std::move(send), state, Pauses{}) {}

    // Before the first try, which the caller makes itself.
    void begin(const std::string& key, const Request& request) noexcept;
    // After it. The session of an answered Create is the caller's.
    void answered(const std::string& key) noexcept;
    void not_answered(const std::string& key) noexcept;

    std::size_t open() const;

    // Whether the CHF has decided about the request, for good. Not with a token it does not take
    // (401), when it has no time (408, 429) or when it failed itself.
    static bool decided(int status) {
        return status >= 200 && status < 500 && status != 401 && status != 408 && status != 429;
    }
    // The Release of a session that this Create opened and nobody used.
    static Request release_of(const Request& create, const std::string& ref);

private:
    struct Entry {
        Request request;
        std::int64_t since = 0;               // seconds since 1970
        std::optional<Clock::time_point> due; // none: a try is under way
        std::chrono::milliseconds pause{0};
    };

    void run(const std::stop_token& stop);
    void save_locked(const std::string& key, const Entry& entry);
    void remove_locked(const std::string& key);
    void later_locked(const std::string& key, bool chf_answers);

    Send send_;
    nf_config::StateMap* state_;
    Pauses pauses_;
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::map<std::string, Entry> entries_; // by idempotency key
    std::jthread worker_;                  // last: ends before what it uses
};

} // namespace smf
