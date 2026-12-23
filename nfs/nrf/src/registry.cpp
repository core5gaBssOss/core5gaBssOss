#include "registry.hpp"

#include "sbi_core/datetime.hpp"

namespace nrf {

std::optional<nlohmann::json> NfRegistry::put(const std::string& nf_instance_id,
                                              nlohmann::json profile) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::optional<nlohmann::json> replaced;
    if (const auto it = profiles_.find(nf_instance_id); it != profiles_.end()) {
        replaced.emplace(std::move(it->second));
    }
    profiles_[nf_instance_id] = std::move(profile);
    last_heartbeat_[nf_instance_id] = std::chrono::steady_clock::now();
    return replaced;
}

std::optional<nlohmann::json> NfRegistry::get(const std::string& nf_instance_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = profiles_.find(nf_instance_id);
    if (it == profiles_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

std::optional<tl::expected<nlohmann::json, sbi_core::http2::Response>>
NfRegistry::update(const std::string& nf_instance_id, const ProfileEdit& edit) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = profiles_.find(nf_instance_id);
    if (it == profiles_.end()) {
        return std::nullopt;
    }
    auto edited = edit(it->second);
    if (edited) {
        it->second = *edited;
        last_heartbeat_[nf_instance_id] = std::chrono::steady_clock::now();
    }
    return edited;
}

std::optional<nlohmann::json> NfRegistry::remove(const std::string& nf_instance_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    last_heartbeat_.erase(nf_instance_id);
    const auto it = profiles_.find(nf_instance_id);
    if (it == profiles_.end()) {
        return std::nullopt;
    }
    std::optional<nlohmann::json> removed;
    removed.emplace(std::move(it->second));
    profiles_.erase(it);
    return removed;
}

std::vector<nlohmann::json> NfRegistry::list_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<nlohmann::json> result;
    result.reserve(profiles_.size());
    for (const auto& [id, profile] : profiles_) {
        result.push_back(profile);
    }
    return result;
}

std::vector<nlohmann::json> NfRegistry::search_by_type(const std::string& target_nf_type) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<nlohmann::json> result;
    for (const auto& [id, profile] : profiles_) {
        if (profile.value("nfType", "") == target_nf_type) {
            result.push_back(profile);
        }
    }
    return result;
}

void NfRegistry::touch_heartbeat(const std::string& nf_instance_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    last_heartbeat_[nf_instance_id] = std::chrono::steady_clock::now();
}

std::vector<std::pair<std::string, nlohmann::json>>
NfRegistry::sweep_expired(std::chrono::seconds margin) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::pair<std::string, nlohmann::json>> expired;
    for (auto it = profiles_.begin(); it != profiles_.end();) {
        const auto& profile = it->second;
        if (!profile.contains("heartBeatTimer") || !profile.at("heartBeatTimer").is_number()) {
            ++it;
            continue;
        }
        const auto heartbeat_timer =
            std::chrono::seconds(profile.at("heartBeatTimer").get<std::int64_t>());
        const auto last_it = last_heartbeat_.find(it->first);
        const auto last = (last_it != last_heartbeat_.end()) ? last_it->second : now;
        if (now - last > heartbeat_timer + margin) {
            last_heartbeat_.erase(it->first);
            expired.emplace_back(it->first, std::move(it->second));
            it = profiles_.erase(it);
        } else {
            ++it;
        }
    }
    return expired;
}

nlohmann::json SubscriptionRegistry::create(nlohmann::json subscription_data,
                                            std::string api_root) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string id = std::to_string(next_id_++);
    subscription_data["subscriptionId"] = id;
    subscriptions_[id] = Subscriber{subscription_data, std::move(api_root)};
    return subscription_data;
}

bool SubscriptionRegistry::set_validity_time(const std::string& subscription_id,
                                             const std::string& validity_time) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(subscription_id);
    if (it == subscriptions_.end()) {
        return false;
    }
    it->second.data["validityTime"] = validity_time;
    return true;
}

bool SubscriptionRegistry::remove(const std::string& subscription_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscriptions_.erase(subscription_id) > 0;
}

std::vector<SubscriptionRegistry::Subscriber> SubscriptionRegistry::active(std::time_t now) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Subscriber> result;
    result.reserve(subscriptions_.size());
    for (auto it = subscriptions_.begin(); it != subscriptions_.end();) {
        const auto& data = it->second.data;
        if (data.contains("validityTime") && data.at("validityTime").is_string()) {
            const auto until =
                sbi_core::parse_rfc3339_to_time_t(data.at("validityTime").get<std::string>());
            if (until.has_value() && *until <= now) {
                it = subscriptions_.erase(it);
                continue;
            }
        }
        result.push_back(it->second);
        ++it;
    }
    return result;
}

std::string StoredSearchStore::put(nlohmann::json nf_instances) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string id = "search-" + std::to_string(next_id_++);
    results_.emplace(id, std::move(nf_instances));
    return id;
}

std::optional<nlohmann::json> StoredSearchStore::get(const std::string& search_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = results_.find(search_id);
    if (it == results_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

} // namespace nrf
