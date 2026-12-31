#include "registrations.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <initializer_list>
#include <utility>

namespace ees {

using nlohmann::json;

namespace {

int how_many(const json& object, std::initializer_list<const char*> names) {
    int out = 0;
    for (const char* name : names) {
        out += object.contains(name) ? 1 : 0;
    }
    return out;
}

bool over(const Registrations::Registration& registration, Registrations::Clock::time_point now) {
    return registration.expires.has_value() && *registration.expires <= now;
}

} // namespace

std::optional<std::string> profile_error(const json& profile) {
    if (profile.value("easId", "").empty()) {
        return "easId is empty";
    }
    if (profile.contains("provId") && profile.value("provId", "").empty()) {
        return "provId is empty";
    }
    const auto& address = profile.at("endPt");
    if (how_many(address, {"uri", "fqdn", "ipv4Addrs", "ipv6Addrs"}) != 1) {
        return "endPt needs exactly one of uri, fqdn, ipv4Addrs and ipv6Addrs";
    }
    for (const char* list : {"ipv4Addrs", "ipv6Addrs"}) {
        if (address.contains(list) && address.at(list).empty()) {
            return std::string("endPt.") + list + " is empty";
        }
    }
    if (how_many(profile, {"type", "flexEasType"}) == 2) {
        return "type and flexEasType exclude each other";
    }
    if (how_many(profile, {"status", "statusVal"}) == 2) {
        return "status and statusVal exclude each other";
    }
    return std::nullopt;
}

Registrations::Registrations(nf_config::StateMap& state, std::size_t most)
    : state_(state), most_(most) {
    for (const auto& [id, text] : state_.load()) {
        const auto kept = json::parse(text);
        Registration registration{.id = id,
                                  .owner = kept.at("owner").get<std::string>(),
                                  .profile = kept.at("profile"),
                                  .expires = std::nullopt};
        if (kept.contains("expires")) {
            registration.expires = Clock::time_point(
                std::chrono::milliseconds(kept.at("expires").get<std::int64_t>()));
        }
        registrations_.emplace(id, std::move(registration));
    }
}

void Registrations::store(const Registration& registration) {
    json kept{{"owner", registration.owner}, {"profile", registration.profile}};
    if (registration.expires.has_value()) {
        kept["expires"] = std::chrono::duration_cast<std::chrono::milliseconds>(
                              registration.expires->time_since_epoch())
                              .count();
    }
    state_.put(registration.id, kept.dump());
}

std::optional<Registrations::Registration> Registrations::add(
    const std::string& owner, json profile, std::optional<Clock::time_point> expires) {
    expire();
    const std::lock_guard lock(mutex_);
    if (registrations_.size() >= most_) {
        return std::nullopt;
    }
    Registration registration{.id = sbi_core::generate_uuid_v4(),
                              .owner = owner,
                              .profile = std::move(profile),
                              .expires = expires};
    store(registration);
    registrations_.emplace(registration.id, registration);
    return registration;
}

std::optional<Registrations::Registration> Registrations::get(const std::string& id) const {
    const std::lock_guard lock(mutex_);
    const auto it = registrations_.find(id);
    return it == registrations_.end() || over(it->second, Clock::now()) ? std::nullopt
                                                                        : std::optional(it->second);
}

bool Registrations::replace(const Registration& registration) {
    const std::lock_guard lock(mutex_);
    const auto it = registrations_.find(registration.id);
    if (it == registrations_.end()) {
        return false;
    }
    store(registration);
    it->second = registration;
    return true;
}

bool Registrations::remove(const std::string& id) {
    const std::lock_guard lock(mutex_);
    const auto it = registrations_.find(id);
    if (it == registrations_.end()) {
        return false;
    }
    const bool was_there = !over(it->second, Clock::now());
    state_.remove(id);
    registrations_.erase(it);
    return was_there;
}

std::vector<Registrations::Registration> Registrations::all() const {
    const std::lock_guard lock(mutex_);
    const auto now = Clock::now();
    std::vector<Registration> out;
    for (const auto& [id, registration] : registrations_) {
        if (!over(registration, now)) {
            out.push_back(registration);
        }
    }
    return out;
}

bool Registrations::expire() {
    const std::lock_guard lock(mutex_);
    const auto now = Clock::now();
    return std::erase_if(registrations_, [&](const auto& entry) {
               if (!over(entry.second, now)) {
                   return false;
               }
               spdlog::info("ees: the registration of {} was not renewed",
                            entry.second.profile.value("easId", ""));
               state_.remove(entry.first);
               return true;
           }) > 0;
}

} // namespace ees
