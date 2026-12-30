#include "vehicles.hpp"

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <utility>

namespace vae {

using nlohmann::json;

namespace {
constexpr std::size_t kMostAreas = 100; // of one vehicle
}

Vehicles::Vehicles(nf_config::StateMap& state, std::size_t most, std::chrono::seconds longest)
    : state_(state), most_(most), longest_(longest) {
    for (const auto& [gpsi, text] : state_.load()) {
        const auto kept = json::parse(text);
        vehicles_.emplace(
            gpsi,
            Vehicle{.ue_id = kept.at("ueId").get<std::string>(),
                    .services = kept.at("services").get<std::set<std::string>>(),
                    .areas = kept.at("areas").get<std::set<std::string>>(),
                    .a_kid = kept.at("aKid").get<std::string>(),
                    .reception = {.address = kept.at("address").get<std::string>(),
                                  .port = kept.at("port").get<unsigned short>(),
                                  .path = kept.at("path").get<std::string>()},
                    .until = sbi_core::parse_rfc3339(kept.at("until").get<std::string>())
                                 .value_or(Clock::time_point{})});
    }
}

void Vehicles::keep(const std::string& gpsi, const Vehicle& vehicle) {
    state_.put(gpsi,
               json{{"ueId", vehicle.ue_id},
                    {"services", vehicle.services},
                    {"areas", vehicle.areas},
                    {"aKid", vehicle.a_kid},
                    {"address", vehicle.reception.address},
                    {"port", vehicle.reception.port},
                    {"path", vehicle.reception.path},
                    {"until", sbi_core::format_rfc3339(vehicle.until)}}
                   .dump());
}

bool Vehicles::add(const std::string& gpsi, Vehicle vehicle, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    const auto it = vehicles_.find(gpsi);
    if (it == vehicles_.end() && vehicles_.size() >= most_) {
        return false;
    }
    if (it != vehicles_.end() && it->second.until > now) {
        vehicle.areas = it->second.areas;
    }
    vehicle.until = now + longest_;
    keep(gpsi, vehicle);
    vehicles_.insert_or_assign(gpsi, std::move(vehicle));
    return true;
}

bool Vehicles::remove(const std::string& gpsi, const std::set<std::string>& services) {
    const std::lock_guard lock(mutex_);
    const auto it = vehicles_.find(gpsi);
    if (it == vehicles_.end()) {
        return false;
    }
    std::size_t gone = 0;
    for (const auto& service : services) {
        gone += it->second.services.erase(service);
    }
    if (it->second.services.empty()) {
        state_.remove(gpsi);
        vehicles_.erase(it);
    } else {
        keep(gpsi, it->second);
    }
    return gone > 0;
}

bool Vehicles::enter(const std::string& gpsi, const std::string& geo_id) {
    const std::lock_guard lock(mutex_);
    const auto it = vehicles_.find(gpsi);
    if (it == vehicles_.end() ||
        (it->second.areas.size() >= kMostAreas && !it->second.areas.contains(geo_id))) {
        return false;
    }
    it->second.areas.insert(geo_id);
    keep(gpsi, it->second);
    return true;
}

bool Vehicles::leave(const std::string& gpsi, const std::string& geo_id) {
    const std::lock_guard lock(mutex_);
    const auto it = vehicles_.find(gpsi);
    if (it == vehicles_.end() || it->second.areas.erase(geo_id) == 0) {
        return false;
    }
    keep(gpsi, it->second);
    return true;
}

std::optional<Vehicles::Vehicle> Vehicles::get(const std::string& gpsi,
                                               Clock::time_point now) const {
    const std::lock_guard lock(mutex_);
    const auto it = vehicles_.find(gpsi);
    return it == vehicles_.end() || it->second.until <= now ? std::nullopt
                                                            : std::optional(it->second);
}

std::map<std::string, Vehicles::Vehicle> Vehicles::all(Clock::time_point now) const {
    const std::lock_guard lock(mutex_);
    std::map<std::string, Vehicle> out;
    for (const auto& [gpsi, vehicle] : vehicles_) {
        if (vehicle.until > now) {
            out.emplace(gpsi, vehicle);
        }
    }
    return out;
}

void Vehicles::expire(Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    std::erase_if(vehicles_, [&](const auto& entry) {
        if (entry.second.until > now) {
            return false;
        }
        state_.remove(entry.first);
        return true;
    });
}

} // namespace vae
