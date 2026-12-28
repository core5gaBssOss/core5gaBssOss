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

void UeContextStore::for_each(
    const std::function<void(const std::string&, const nlohmann::json&)>& see) {
    const std::lock_guard lock(mutex_);
    for (const auto& [id, context] : contexts_) {
        see(id, context);
    }
}

void UeContextStore::on_change(std::function<void(const std::string&)> changed) {
    changed_ = std::move(changed);
}

void UeContextStore::tell(const std::string& ue_context_id) const {
    if (changed_) {
        changed_(ue_context_id);
    }
}

void UeContextStore::put(const std::string& ue_context_id, nlohmann::json context) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != nullptr) {
            state_->put(ue_context_id, context.dump());
        }
        contexts_[ue_context_id] = std::move(context);
    }
    tell(ue_context_id);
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
    std::unique_lock lock(mutex_);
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
    lock.unlock();
    tell(ue_context_id);
    return true;
}

bool UeContextStore::remove(const std::string& ue_context_id) {
    std::unique_lock lock(mutex_);
    const bool known = contexts_.erase(ue_context_id) > 0;
    if (known && state_ != nullptr) {
        state_->remove(ue_context_id);
    }
    lock.unlock();
    if (known) {
        tell(ue_context_id);
    }
    return known;
}

std::optional<nlohmann::json>
UeContextStore::take(const std::string& ue_context_id,
                     const std::function<bool(const nlohmann::json&)>& wanted) {
    std::unique_lock lock(mutex_);
    const auto it = contexts_.find(ue_context_id);
    if (it == contexts_.end() || !wanted(it->second)) {
        return std::nullopt;
    }
    if (state_ != nullptr) {
        state_->remove(ue_context_id);
    }
    auto context = std::move(it->second);
    contexts_.erase(it);
    lock.unlock();
    tell(ue_context_id);
    return context;
}

} // namespace amf
