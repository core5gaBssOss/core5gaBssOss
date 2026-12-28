#include "sm_context_store.hpp"

namespace smf {

SmContextStore::SmContextStore(nf_config::StateMap* state, std::uint64_t first_id)
    : next_id_(first_id), state_(state) {
    if (state_ != nullptr) {
        for (const auto& [id, text] : state_->load()) {
            contexts_.emplace(id, nlohmann::json::parse(text));
        }
    }
}

std::string SmContextStore::create(nlohmann::json context) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string ref = "smctx-" + std::to_string(next_id_++);
    if (state_ != nullptr) {
        state_->put(ref, context.dump());
    }
    contexts_.emplace(ref, std::move(context));
    return ref;
}

std::optional<nlohmann::json> SmContextStore::get(const std::string& sm_context_ref) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(sm_context_ref);
    if (it == contexts_.end()) {
        return std::nullopt;
    }
    return std::make_optional(it->second);
}

bool SmContextStore::update(const std::string& sm_context_ref, nlohmann::json context) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(sm_context_ref);
    if (it == contexts_.end()) {
        return false;
    }
    if (state_ != nullptr) {
        state_->put(sm_context_ref, context.dump());
    }
    it->second = std::move(context);
    return true;
}

bool SmContextStore::merge(const std::string& sm_context_ref, const nlohmann::json& changes) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(sm_context_ref);
    if (it == contexts_.end()) {
        return false;
    }
    it->second.update(changes);
    if (state_ != nullptr) {
        state_->put(sm_context_ref, it->second.dump());
    }
    return true;
}

bool SmContextStore::remove(const std::string& sm_context_ref) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool known = contexts_.erase(sm_context_ref) > 0;
    if (known && state_ != nullptr) {
        state_->remove(sm_context_ref);
    }
    return known;
}

std::vector<nlohmann::json> SmContextStore::snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<nlohmann::json> out;
    out.reserve(contexts_.size());
    for (const auto& [ref, ctx] : contexts_) {
        out.push_back(ctx);
    }
    return out;
}

std::vector<std::pair<std::string, nlohmann::json>> SmContextStore::snapshot_with_refs() {
    std::lock_guard<std::mutex> lock(mutex_);
    return {contexts_.begin(), contexts_.end()};
}

} // namespace smf
