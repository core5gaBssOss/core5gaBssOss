#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "nf_config/state_map.hpp"

namespace amf {

// ADR-0962: the SM contexts this AMF gives up and whose SMF has not confirmed the release
// (Nsmf_PDUSession_ReleaseSMContext). A PDU session that nobody releases keeps its credit at the
// CHF, so a release that got no answer is sent again until there is one, also after a restart.
// Thread-safe.
class SessionReleases {
public:
    using Clock = std::chrono::steady_clock;
    enum class Answer { Released, Refused, None };
    // `i_smf_only`: ismfReleaseOnly of SmContextReleaseData.
    using Send = std::function<Answer(const std::string& sm_context_uri, bool i_smf_only)>;

    struct Pauses {
        std::chrono::milliseconds first{1000}; // doubles with each try
        std::chrono::milliseconds longest{60000};
        std::chrono::seconds give_up{std::chrono::hours(24)};
    };

    // Sends what `state` still has at once.
    SessionReleases(Send send, nf_config::StateMap* state, Pauses pauses);
    SessionReleases(Send send, nf_config::StateMap* state)
        : SessionReleases(std::move(send), state, Pauses{}) {}

    // Before the first try, which the caller makes itself.
    void begin(const std::string& sm_context_uri, bool i_smf_only) noexcept;
    // The same for several that are sent one after the other: an AMF that dies while the SMF does
    // not answer the first one still knows the others.
    void begin(const std::vector<std::string>& sm_context_uris) noexcept;
    // After it.
    void end(const std::string& sm_context_uri, Answer answer) noexcept;

    std::size_t open() const;

private:
    struct Release {
        bool i_smf_only = false;
        std::int64_t since = 0;               // seconds since 1970
        std::optional<Clock::time_point> due; // none: a try is under way
        std::chrono::milliseconds pause{0};
    };

    void run(const std::stop_token& stop);
    void begin_locked(const std::string& uri, bool i_smf_only);
    void answered_locked(const std::string& uri, Answer answer);

    Send send_;
    nf_config::StateMap* state_;
    Pauses pauses_;
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::map<std::string, Release> releases_; // by the URI of the SM context
    std::jthread worker_;                     // last: ends before what it uses
};

} // namespace amf
