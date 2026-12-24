#include "event_subscription_store.hpp"

namespace smf {

EventSubscriptionStore::EventSubscriptionStore(nf_config::StateMap* state, std::uint64_t first_id)
    : next_id_(first_id), state_(state) {
    if (state_ != nullptr) {
        for (const auto& [id, text] : state_->load()) {
            subscriptions_.emplace(id, nlohmann::json::parse(text));
        }
    }
}

std::string EventSubscriptionStore::create(nlohmann::json subscription) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string sub_id = "evtsub-" + std::to_string(next_id_++);
    if (state_ != nullptr) {
        state_->put(sub_id, subscription.dump());
    }
    subscriptions_.emplace(sub_id, std::move(subscription));
    return sub_id;
}

std::optional<nlohmann::json> EventSubscriptionStore::get(const std::string& sub_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(sub_id);
    if (it == subscriptions_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool EventSubscriptionStore::update(const std::string& sub_id, nlohmann::json subscription) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = subscriptions_.find(sub_id);
    if (it == subscriptions_.end()) {
        return false;
    }
    if (state_ != nullptr) {
        state_->put(sub_id, subscription.dump());
    }
    it->second = std::move(subscription);
    return true;
}

bool EventSubscriptionStore::remove(const std::string& sub_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool known = subscriptions_.erase(sub_id) > 0;
    if (known && state_ != nullptr) {
        state_->remove(sub_id);
    }
    return known;
}

std::vector<nlohmann::json> EventSubscriptionStore::snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<nlohmann::json> out;
    out.reserve(subscriptions_.size());
    for (const auto& [id, sub] : subscriptions_) {
        out.push_back(sub);
    }
    return out;
}

} // namespace smf
