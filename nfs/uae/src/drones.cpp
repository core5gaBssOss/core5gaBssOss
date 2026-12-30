#include "drones.hpp"

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace uae {

using nlohmann::json;

namespace {

bool over(const Drones::Drone& drone, Drones::Clock::time_point now) {
    return drone.until.has_value() && *drone.until <= now;
}

} // namespace

Drones::Drones(nf_config::StateMap& state, std::size_t most, std::chrono::seconds longest)
    : state_(state), most_(most), longest_(longest) {
    for (const auto& [gpsi, text] : state_.load()) {
        const auto kept = json::parse(text);
        Drone drone{.uav_id = kept.at("uavId").get<std::string>(),
                    .information = kept.at("information").get<std::string>(),
                    .until = std::nullopt,
                    .a_kid = kept.value("aKid", ""),
                    .address = kept.value("address", "")};
        if (kept.contains("until")) {
            drone.until = sbi_core::parse_rfc3339(kept.at("until").get<std::string>());
        }
        drones_.emplace(gpsi, std::move(drone));
    }
}

bool Drones::add(const std::string& gpsi, const DroneRequest& request, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    const auto it = drones_.find(gpsi);
    const bool update = it != drones_.end() && !over(it->second, now);
    if (it == drones_.end() && drones_.size() >= most_) {
        return false;
    }
    Drone drone{.uav_id = request.uav_id,
                .information = request.information,
                .until = std::nullopt,
                .a_kid = request.a_kid,
                .address = request.address};
    if (request.lifetime.has_value()) {
        drone.until = now + *request.lifetime;
    } else if (update) { // 6.6.1: "the registration lifetime is not updated"
        drone.until = it->second.until;
    }
    if (longest_.count() > 0) {
        drone.until = std::min(drone.until.value_or(now + longest_), now + longest_);
    }
    json kept{{"uavId", drone.uav_id},
              {"information", drone.information},
              {"aKid", drone.a_kid},
              {"address", drone.address}};
    if (drone.until.has_value()) {
        kept["until"] = sbi_core::format_rfc3339(*drone.until);
    }
    state_.put(gpsi, kept.dump());
    drones_.insert_or_assign(gpsi, std::move(drone));
    return true;
}

bool Drones::remove(const std::string& gpsi) {
    const std::lock_guard lock(mutex_);
    if (drones_.erase(gpsi) == 0) {
        return false;
    }
    state_.remove(gpsi);
    return true;
}

std::optional<Drones::Drone> Drones::get(const std::string& gpsi, Clock::time_point now) const {
    const std::lock_guard lock(mutex_);
    const auto it = drones_.find(gpsi);
    return it == drones_.end() || over(it->second, now) ? std::nullopt : std::optional(it->second);
}

std::vector<std::string> Drones::all(Clock::time_point now) const {
    const std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (const auto& [gpsi, drone] : drones_) {
        if (!over(drone, now)) {
            out.push_back(gpsi);
        }
    }
    return out;
}

std::vector<std::string> Drones::expire(Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    std::vector<std::string> gone;
    std::erase_if(drones_, [&](const auto& entry) {
        if (!over(entry.second, now)) {
            return false;
        }
        state_.remove(entry.first);
        gone.push_back(entry.first);
        return true;
    });
    return gone;
}

std::size_t Drones::size() const {
    const std::lock_guard lock(mutex_);
    return drones_.size();
}

} // namespace uae
