#include "sm_context_store.hpp"

namespace smf {

namespace {

std::string session_key(const nlohmann::json& context) {
    const auto supi = context.find("supi");
    const auto id = context.find("pduSessionId");
    return supi == context.end() || id == context.end() || !supi->is_string() ||
                   !id->is_number_integer()
               ? std::string{}
               : supi->get<std::string>() + "/" + std::to_string(id->get<int>());
}

} // namespace

SmContextStore::SmContextStore(nf_config::StateMap* state, std::uint64_t first_id)
    : next_id_(first_id), state_(state) {
    if (state_ != nullptr) {
        for (const auto& [id, text] : state_->load()) {
            const auto it = contexts_.emplace(id, nlohmann::json::parse(text)).first;
            index_locked(id, it->second);
        }
    }
}

void SmContextStore::index_locked(const std::string& ref, const nlohmann::json& context) {
    if (auto key = session_key(context); !key.empty()) {
        by_session_[std::move(key)].insert(ref);
    }
}

std::vector<std::string> SmContextStore::of_session(const std::string& supi, int pdu_session_id) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto it = by_session_.find(supi + "/" + std::to_string(pdu_session_id));
    return it == by_session_.end() ? std::vector<std::string>{}
                                   : std::vector<std::string>(it->second.begin(), it->second.end());
}

std::string SmContextStore::create(nlohmann::json context) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string ref = "smctx-" + std::to_string(next_id_++);
    if (state_ != nullptr) {
        state_->put(ref, context.dump());
    }
    index_locked(ref, context);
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
    index_locked(sm_context_ref, it->second);
    return true;
}

bool SmContextStore::merge(const std::string& sm_context_ref, const nlohmann::json& changes) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = contexts_.find(sm_context_ref);
    if (it == contexts_.end()) {
        return false;
    }
    it->second.update(changes);
    index_locked(sm_context_ref, it->second);
    if (state_ != nullptr) {
        state_->put(sm_context_ref, it->second.dump());
    }
    return true;
}

bool SmContextStore::remove(const std::string& sm_context_ref) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = contexts_.find(sm_context_ref);
    const bool known = it != contexts_.end();
    if (known) {
        if (const auto of = by_session_.find(session_key(it->second)); of != by_session_.end()) {
            of->second.erase(sm_context_ref);
            if (of->second.empty()) {
                by_session_.erase(of);
            }
        }
        contexts_.erase(it);
    }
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
