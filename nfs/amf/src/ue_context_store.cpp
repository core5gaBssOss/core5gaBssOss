#include "ue_context_store.hpp"

namespace amf {

UeContextStore::UeContextStore(nf_config::StateMap* state) : state_(state) {
    if (state_ != nullptr) {
        for (const auto& [id, text] : state_->load()) {
            contexts_.emplace(id, nlohmann::json::parse(text));
        }
    }
}

std::size_t UeContextStore::size() {
    const std::lock_guard lock(mutex_);
    return contexts_.size();
}

void UeContextStore::put(const std::string& ue_context_id, nlohmann::json context) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ != nullptr) {
        state_->put(ue_context_id, context.dump());
    }
    contexts_[ue_context_id] = std::move(context);
}

std::optional<nlohmann::json> UeContextStore::get(const std::string& ue_context_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(ue_context_id);
    if (it == contexts_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool UeContextStore::change(const std::string& ue_context_id,
                            const std::function<void(nlohmann::json&)>& apply,
                            bool create) {
    const std::lock_guard lock(mutex_);
    const auto it = contexts_.find(ue_context_id);
    if (it == contexts_.end() && !create) {
        return false;
    }
    auto context = it == contexts_.end() ? nlohmann::json::object() : it->second;
    apply(context);
    if (state_ != nullptr) {
        state_->put(ue_context_id, context.dump());
    }
    contexts_[ue_context_id] = std::move(context);
    return true;
}

bool UeContextStore::remove(const std::string& ue_context_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool known = contexts_.erase(ue_context_id) > 0;
    if (known && state_ != nullptr) {
        state_->remove(ue_context_id);
    }
    return known;
}

std::optional<nlohmann::json>
UeContextStore::take(const std::string& ue_context_id,
                     const std::function<bool(const nlohmann::json&)>& wanted) {
    const std::lock_guard lock(mutex_);
    const auto it = contexts_.find(ue_context_id);
    if (it == contexts_.end() || !wanted(it->second)) {
        return std::nullopt;
    }
    if (state_ != nullptr) {
        state_->remove(ue_context_id);
    }
    auto context = std::move(it->second);
    contexts_.erase(it);
    return context;
}

} // namespace amf
