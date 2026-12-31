#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "nf_config/state_map.hpp"

namespace ees {

// What an EASProfile of TS29558_Eees_EASRegistration.yaml must fulfil and its generated type does
// not check: one kind of address in endPt, not both of type and flexEasType, nor of status and
// statusVal, no empty identifiers. The text says what is wrong.
std::optional<std::string> profile_error(const nlohmann::json& profile);

// The application servers that are registered (TS 29.558 V19.8.0 5.2). One that has an expiration
// time and is not renewed is gone from then on.
class Registrations {
public:
    using Clock = std::chrono::system_clock;

    struct Registration {
        std::string id;
        std::string owner;      // the NF instance ID in the access token of who registered it
        nlohmann::json profile; // EASProfile
        std::optional<Clock::time_point> expires; // none: never
    };

    // Throws when `state` cannot be read.
    Registrations(nf_config::StateMap& state, std::size_t most);

    // Nothing: `most` are registered.
    std::optional<Registration>
    add(const std::string& owner, nlohmann::json profile, std::optional<Clock::time_point> expires);
    std::optional<Registration> get(const std::string& id) const;
    // False: it is not there any more.
    bool replace(const Registration& registration);
    bool remove(const std::string& id);
    std::vector<Registration> all() const;
    // Forgets those whose time is over. True: there was one.
    bool expire();

private:
    void store(const Registration& registration);

    nf_config::StateMap& state_;
    const std::size_t most_;
    mutable std::mutex mutex_;
    std::map<std::string, Registration> registrations_;
};

} // namespace ees
