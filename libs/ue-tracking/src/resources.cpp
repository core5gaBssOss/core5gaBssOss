#include "ue_tracking/resources.hpp"

#include "sbi_core/uuid.hpp"

#include <utility>

namespace ue_tracking {

using nlohmann::json;

Resources::Resources(nf_config::StateMap& state, std::size_t most) : state_(state), most_(most) {
    for (const auto& [id, text] : state_.load()) {
        resources_.emplace(id, json::parse(text));
    }
}

std::optional<std::string> Resources::add(json resource) {
    const std::lock_guard lock(mutex_);
    if (resources_.size() >= most_) {
        return std::nullopt;
    }
    auto id = sbi_core::generate_uuid_v4();
    state_.put(id, resource.dump());
    resources_.emplace(id, std::move(resource));
    return id;
}

std::optional<json> Resources::get(const std::string& id) const {
    const std::lock_guard lock(mutex_);
    const auto it = resources_.find(id);
    return it == resources_.end() ? std::nullopt : std::optional<json>(std::in_place, it->second);
}

bool Resources::replace(const std::string& id, json resource) {
    const std::lock_guard lock(mutex_);
    const auto it = resources_.find(id);
    if (it == resources_.end()) {
        return false;
    }
    state_.put(id, resource.dump());
    it->second = std::move(resource);
    return true;
}

bool Resources::remove(const std::string& id) {
    const std::lock_guard lock(mutex_);
    if (resources_.erase(id) == 0) {
        return false;
    }
    state_.remove(id);
    return true;
}

std::map<std::string, json> Resources::all() const {
    const std::lock_guard lock(mutex_);
    return resources_;
}

} // namespace ue_tracking
