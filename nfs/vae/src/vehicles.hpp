#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "nf_config/state_map.hpp"
#include "vae_info.hpp"

namespace vae {

// The V2X UEs that have registered for messages of V2X services (TS 23.286 9.2, TS 24.486 6.2 to
// 6.4), by GPSI.
class Vehicles {
public:
    using Clock = std::chrono::system_clock;
    struct Vehicle {
        std::string ue_id; // V2X UE ID
        std::set<std::string> services;
        std::set<std::string> areas; // the geographical areas (GEO ID) it has subscribed to
        std::string a_kid;           // of the key it registered with
        Reception reception;
        Clock::time_point until;
    };

    // Throws when `state` cannot be read.
    Vehicles(nf_config::StateMap& state, std::size_t most, std::chrono::seconds longest);

    // Replaces an older registration, except its areas. False: there are too many.
    bool add(const std::string& gpsi, Vehicle vehicle, Clock::time_point now);
    // Takes services away; with the last one the vehicle goes. False: it had none of them.
    bool remove(const std::string& gpsi, const std::set<std::string>& services);
    bool enter(const std::string& gpsi, const std::string& geo_id); // false: not there, too many
    bool leave(const std::string& gpsi, const std::string& geo_id);
    std::optional<Vehicle> get(const std::string& gpsi, Clock::time_point now) const;
    std::map<std::string, Vehicle> all(Clock::time_point now) const;
    void expire(Clock::time_point now);

private:
    void keep(const std::string& gpsi, const Vehicle& vehicle);

    nf_config::StateMap& state_;
    const std::size_t most_;
    const std::chrono::seconds longest_;
    mutable std::mutex mutex_;
    std::map<std::string, Vehicle> vehicles_;
};

} // namespace vae
