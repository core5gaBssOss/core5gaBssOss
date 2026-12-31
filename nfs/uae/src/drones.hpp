#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "nf_config/state_map.hpp"
#include "uae_info.hpp"

namespace uae {

// The drones and controllers that have registered here (TS 23.255 V19.5.0 7.1a.2, TS 24.257 6.4 to
// 6.6), by GPSI.
class Drones {
public:
    using Clock = std::chrono::system_clock;
    struct Drone {
        std::string uav_id;                     // as it names itself
        std::string information;                // <UAS-UE-information>
        std::optional<Clock::time_point> until; // nothing: until it de-registers
        std::string a_kid;                      // of the key it registered with
        std::string address;                    // where it registered from
    };

    // `longest` 0: no limit. Throws when `state` cannot be read.
    Drones(nf_config::StateMap& state, std::size_t most, std::chrono::seconds longest);

    // A registration or its update. False: there are too many.
    bool add(const std::string& gpsi, const DroneRequest& request, Clock::time_point now);
    bool remove(const std::string& gpsi); // false: not there
    std::optional<Drone> get(const std::string& gpsi, Clock::time_point now) const;
    std::vector<std::string> all(Clock::time_point now) const;
    std::vector<std::string> expire(Clock::time_point now); // those that are gone now
    std::size_t size() const;

private:
    nf_config::StateMap& state_;
    const std::size_t most_;
    const std::chrono::seconds longest_;
    mutable std::mutex mutex_;
    std::map<std::string, Drone> drones_;
};

} // namespace uae
