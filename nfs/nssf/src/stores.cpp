#include "stores.hpp"

namespace nssf {

bool NssaiAvailabilityStore::put(const std::string& nf_id, nlohmann::json info) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto known = data_.find(nf_id); known != data_.end() && known->second == info) {
        return false;
    }
    data_.put(nf_id, std::move(info));
    return true;
}

std::vector<nlohmann::json> NssaiAvailabilityStore::list_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<nlohmann::json> out;
    out.reserve(data_.size());
    for (const auto& [nf_id, info] : data_) {
        out.push_back(info);
    }
    return out;
}

std::vector<std::pair<std::string, nlohmann::json>> NssaiAvailabilityStore::records() {
    std::lock_guard<std::mutex> lock(mutex_);
    return {data_.begin(), data_.end()};
}

std::optional<nlohmann::json> NssaiAvailabilityStore::get(const std::string& nf_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = data_.find(nf_id);
    if (it == data_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

std::expected<nlohmann::json, PatchFailure>
NssaiAvailabilityStore::patch(const std::string& nf_id,
                              const nlohmann::json& patch_ops,
                              const std::function<void(const nlohmann::json&)>& check) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = data_.find(nf_id);
    if (it == data_.end()) {
        return std::unexpected(PatchFailure::NotFound);
    }
    try {
        auto patched = it->second.patch(patch_ops);
        check(patched);
        data_.put(it->first, std::move(patched));
    } catch (const nlohmann::json::exception&) {
        return std::unexpected(PatchFailure::Unappliable);
    }
    return it->second;
}

bool NssaiAvailabilityStore::remove(const std::string& nf_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return data_.erase(nf_id) > 0;
}

std::string NssaiAvailabilitySubscriptionStore::create(nlohmann::json subscription) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string id = "nssai-avail-sub-" + std::to_string(next_id_++);
    subscriptions_.put(id, std::move(subscription));
    return id;
}

std::optional<nlohmann::json>
NssaiAvailabilitySubscriptionStore::get(const std::string& subscription_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(subscription_id);
    if (it == subscriptions_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

std::expected<nlohmann::json, PatchFailure>
NssaiAvailabilitySubscriptionStore::patch(const std::string& subscription_id,
                                          const nlohmann::json& patch_ops,
                                          const std::function<void(const nlohmann::json&)>& check) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(subscription_id);
    if (it == subscriptions_.end()) {
        return std::unexpected(PatchFailure::NotFound);
    }
    try {
        auto patched = it->second.patch(patch_ops);
        check(patched);
        subscriptions_.put(it->first, std::move(patched));
    } catch (const nlohmann::json::exception&) {
        return std::unexpected(PatchFailure::Unappliable);
    }
    return it->second;
}

bool NssaiAvailabilitySubscriptionStore::remove(const std::string& subscription_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscriptions_.erase(subscription_id) > 0;
}

std::vector<std::pair<std::string, nlohmann::json>> NssaiAvailabilitySubscriptionStore::list_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::pair<std::string, nlohmann::json>> result;
    result.reserve(subscriptions_.size());
    for (const auto& [id, sub] : subscriptions_) {
        result.emplace_back(id, sub);
    }
    return result;
}

} // namespace nssf
