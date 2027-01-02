#pragma once

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <cstddef>
#include <exception>
#include <string>
#include <unordered_map>
#include <utility>

#include "nf_config/state_map.hpp"

namespace nf_config {

// ADR-1111: the entries of a store, which the NF also has after a restart. An entry can only be
// read in place: each change goes through put() or erase(), so none can miss the StateMap. Without
// a StateMap the entries are in memory only. Not locked: the store has its own lock.
//
// V is JSON or converts to and from it. V must not hold a time of the steady clock, which means
// nothing after a restart.
template <typename V> class KeptMap {
public:
    using Entries = std::unordered_map<std::string, V>;
    using const_iterator = typename Entries::const_iterator;

    // Throws when the StateMap cannot be read. An entry that cannot be understood is left out.
    explicit KeptMap(StateMap* state = nullptr) : state_(state) {
        if (state_ == nullptr) {
            return;
        }
        for (const auto& [key, text] : state_->load()) {
            try {
                entries_.emplace(key, nlohmann::json::parse(text).template get<V>());
            } catch (const std::exception& e) {
                spdlog::error("an entry of an earlier start is left out: {}", e.what());
            }
        }
    }

    const_iterator begin() const { return entries_.begin(); }
    const_iterator end() const { return entries_.end(); }
    const_iterator find(const std::string& key) const { return entries_.find(key); }
    const V& at(const std::string& key) const { return entries_.at(key); }
    bool contains(const std::string& key) const { return entries_.contains(key); }
    std::size_t size() const { return entries_.size(); }
    bool empty() const { return entries_.empty(); }

    const V& put(const std::string& key, V value) {
        if (state_ != nullptr) {
            state_->put(key, nlohmann::json(value).dump());
        }
        return entries_.insert_or_assign(key, std::move(value)).first->second;
    }

    std::size_t erase(const std::string& key) {
        const auto erased = entries_.erase(key);
        if (erased > 0 && state_ != nullptr) {
            state_->remove(key);
        }
        return erased;
    }

    // The next entry, as of std::unordered_map.
    const_iterator erase(const_iterator at) {
        if (state_ != nullptr) {
            state_->remove(at->first);
        }
        return entries_.erase(at);
    }

private:
    StateMap* state_;
    Entries entries_;
};

} // namespace nf_config
