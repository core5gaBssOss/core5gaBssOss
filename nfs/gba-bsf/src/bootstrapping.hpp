#pragma once

// ADR-0911, Ub: a UE proves with HTTP Digest AKA that it has the SIM, and both sides then have the
// key Ks (TS 33.220 4.5.2, TS 24.109 clause 4 and annex A, RFC 3310).

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "gba_keys.hpp"
#include "subscribers.hpp"

namespace gba_bsf {

using Clock = std::chrono::system_clock;

struct Session {
    std::string b_tid;
    std::string impi;
    Key256 ks{};
    aka_crypto::Key128 rand{};
    Clock::time_point created;
    Clock::time_point expires;
    nlohmann::json guss;
    bool gba_u = false;
};

// Whether the UICC keeps the keys, from BsfInfo.uiccType of the user security settings.
bool has_gba_u_uicc(const nlohmann::json& guss);

struct UbRequest {
    std::string method;
    std::string target;
    std::string authorization; // empty: none
    std::string user_agent;
    std::string body;
};

struct UbResponse {
    unsigned int status = 500;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    const char* result = "error"; // for the metric
};

// Thread-safe. The keys are only in this process: after a restart the UEs bootstrap again.
class Bootstrapping {
public:
    struct Config {
        // The names under which UEs reach this BSF (TS 23.003 16.2); a UE's realm is one of them.
        std::set<std::string> names;
        std::chrono::seconds key_lifetime{86400};
        std::chrono::seconds challenge_lifetime{60};
        unsigned int most_failures = 3; // N of TS 24.109 4.3
        std::size_t most_sessions = 100'000;
        std::size_t most_challenges = 10'000;
    };

    Bootstrapping(Config config, Subscribers& subscribers);

    UbResponse handle(const UbRequest& request, Clock::time_point now);

    std::optional<Session> session(const std::string& b_tid, Clock::time_point now);
    // TS 33.223 5.1.3 step 5: a push to a UICC that keeps the keys replaces its Ks.
    void forget(const std::string& impi);

private:
    struct Challenge {
        std::string impi;
        std::string realm;
        std::string opaque;
        SubscriberAnswer subscriber;
        bool gba_u = false;
        unsigned int failures = 0; // of this user, in a row
        Clock::time_point expires;
    };

    // `ue_id` "impi-...". Sends a challenge that is still open again: a request that asks for one
    // costs the network no new vector then, and cannot invalidate somebody else's.
    UbResponse challenge(const std::string& impi,
                         const std::string& realm,
                         const std::optional<Resync>& resync,
                         unsigned int failures,
                         bool stale,
                         Clock::time_point now);
    UbResponse accept(const Challenge& open,
                      const std::map<std::string, std::string>& digest,
                      const UbRequest& request,
                      Clock::time_point now);
    // These three with mutex_ held.
    void drop(const std::string& impi); // its challenge
    void drop_tmpi(const std::string& impi);
    void tidy(Clock::time_point now);

    const Config config_;
    Subscribers& subscribers_;
    std::mutex mutex_;
    std::map<std::string, Challenge> challenges_; // by nonce
    std::map<std::string, std::string> nonces_;   // by IMPI
    std::map<std::string, Session> sessions_;     // by B-TID
    std::map<std::string, std::string> b_tids_;   // by IMPI
    std::map<std::string, std::string> impis_;    // by TMPI
    std::map<std::string, std::string> tmpis_;    // by IMPI
    Clock::time_point next_tidy_;
};

} // namespace gba_bsf
