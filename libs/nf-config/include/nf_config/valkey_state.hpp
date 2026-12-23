#pragma once

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nf_config/redis.hpp"
#include "nf_config/redis_router.hpp"
#include "nf_config/state_map.hpp"

// An NF's state in Valkey, for its next start (ADR-0873).
namespace nf_config {

// A StateMap in Valkey: hashes "<name>:<bucket>", so that a cluster spreads one store. put() and
// remove() do not throw: while Valkey does not answer, the changes wait here and a thread of this
// object writes them later. An NF that ends in that time loses them.
class ValkeyMap final : public StateMap {
public:
    ValkeyMap(RedisRouter redis, std::string name)
        : redis_(std::move(redis)), name_(std::move(name)),
          worker_([this](const std::stop_token& stop) { run(stop); }) {}

    void put(const std::string& key, const std::string& value) override { change(key, value); }
    void remove(const std::string& key) override { change(key, std::nullopt); }

    // Throws when Valkey does not answer: an NF must not start as if it had no state.
    std::vector<std::pair<std::string, std::string>> load() override {
        std::unordered_map<std::string, std::string> found; // HSCAN may give an entry twice
        for (std::size_t bucket = 0; bucket < kBuckets; ++bucket) {
            long long cursor = 0;
            do {
                std::vector<std::pair<std::string, std::string>> part;
                cursor = redis_.with_idempotent([&](auto& r) {
                    part.clear();
                    return r.hscan(hash_name(bucket), cursor, 500, std::back_inserter(part));
                });
                for (auto& [key, value] : part) {
                    found.insert_or_assign(std::move(key), std::move(value));
                }
            } while (cursor != 0);
        }
        return {std::make_move_iterator(found.begin()), std::make_move_iterator(found.end())};
    }

    // Changes that Valkey does not have yet.
    std::size_t waiting() const {
        const std::lock_guard lock(mutex_);
        return waiting_.size();
    }

private:
    static constexpr std::size_t kBuckets = 64;
    using Value = std::optional<std::string>; // nullopt: removed

    std::string hash_name(std::size_t bucket) const { return name_ + ":" + std::to_string(bucket); }

    // FNV-1a: the same in every build, unlike std::hash.
    static std::size_t bucket_of(const std::string& key) {
        std::uint64_t hash = 14695981039346656037ULL;
        for (const char c : key) {
            hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
        }
        return hash % kBuckets;
    }

    void write(const std::string& key, const Value& value) {
        redis_.with_idempotent([&](auto& r) {
            if (value.has_value()) {
                r.hset(hash_name(bucket_of(key)), key, *value);
            } else {
                r.hdel(hash_name(bucket_of(key)), key);
            }
        });
    }

    void change(const std::string& key, Value value) {
        {
            const std::lock_guard lock(mutex_);
            if (down_) {
                waiting_.insert_or_assign(key, std::move(value));
                return;
            }
        }
        try {
            write(key, value);
        } catch (const std::exception& e) {
            const std::lock_guard lock(mutex_);
            if (!down_) {
                spdlog::error("{}: Valkey does not take the state ({}); it is written later",
                              name_,
                              e.what());
            }
            down_ = true;
            waiting_.insert_or_assign(key, std::move(value));
        }
    }

    void run(const std::stop_token& stop) {
        std::unique_lock lock(mutex_);
        while (!stop.stop_requested()) {
            wake_.wait_for(lock, stop, std::chrono::seconds(1), [] { return false; });
            if (!down_) {
                continue;
            }
            flush(lock);
        }
        if (down_) {
            flush(lock); // the last chance
        }
    }

    void flush(std::unique_lock<std::mutex>& lock) {
        while (!waiting_.empty()) {
            const auto [key, value] = *waiting_.begin();
            lock.unlock();
            bool written = false;
            try {
                write(key, value);
                written = true;
            } catch (const std::exception&) { // tried again in a second
            }
            lock.lock();
            if (!written) {
                return;
            }
            if (const auto it = waiting_.find(key);
                it != waiting_.end() && it->second == value) { // not changed meanwhile
                waiting_.erase(it);
            }
        }
        down_ = false;
        spdlog::info("{}: Valkey has the whole state again", name_);
    }

    RedisRouter redis_;
    std::string name_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::unordered_map<std::string, Value> waiting_;
    bool down_ = false;
    std::jthread worker_; // last: ends before what it uses
};

// The Valkey of the settings `redis_url`, `redis_mode` and `redis_pool_size` (environment
// <PREFIX>_REDIS_URL and so on), or nullopt when redis_url is absent or empty: the state is then in
// memory only. A server that stops answering holds a caller for a second, not for ever.
inline std::optional<RedisRouter>
state_valkey(const nlohmann::json& config, const std::string& prefix, const std::string& nf) {
    const auto setting = [&](const char* key, const char* env) {
        return optional<std::string>(config, key, (prefix + env).c_str());
    };
    auto url = setting("redis_url", "_REDIS_URL").value_or("");
    if (url.empty()) {
        return std::nullopt;
    }
    const auto mode = setting("redis_mode", "_REDIS_MODE").value_or("single");
    if (mode != "single" && mode != "cluster") {
        fatal(nf + ": redis_mode must be \"single\" or \"cluster\", got \"" + mode + "\"");
    }
    const int pool =
        optional<int>(config, "redis_pool_size", (prefix + "_REDIS_POOL_SIZE").c_str()).value_or(8);
    const auto add = [&url](const std::string& name, const std::string& value) {
        if (url.find(name + "=") == std::string::npos) {
            url += (url.find('?') == std::string::npos ? "?" : "&") + name + "=" + value;
        }
    };
    add("pool_size", std::to_string(std::clamp(pool, 1, 1024)));
    add("connect_timeout", "1s");
    add("socket_timeout", "1s");
    const auto auth = redis_auth(config, prefix);
    return mode == "cluster" ? RedisRouter(connect_redis_cluster_or_die(url, nf, auth))
                             : RedisRouter(connect_redis_or_die(url, nf, auth));
}

// What an NF keeps for its next start, under one name. Two running NFs must not have one name: each
// would take the other's sessions for its own.
class NfState {
public:
    // Without `redis` nothing is kept: map() gives nullptr and the IDs start from 1.
    NfState(std::optional<RedisRouter> redis, std::string name)
        : redis_(std::move(redis)), name_(std::move(name)) {
        if (redis_.has_value()) {
            start_ = static_cast<std::uint64_t>(
                redis_->with_idempotent([&](auto& r) { return r.incr(name_ + ":starts"); }));
        }
    }

    // Lives as long as this object.
    StateMap* map(const std::string& store) {
        if (!redis_.has_value()) {
            return nullptr;
        }
        maps_.push_back(std::make_unique<ValkeyMap>(*redis_, name_ + ":" + store));
        return maps_.back().get();
    }

    // Above every ID that an earlier start gave out.
    std::uint64_t first_id() const { return (start_ << 32U) + 1; }

    // The same at every start; `fresh` at the first one.
    std::string instance_id(const std::string& fresh) const {
        if (!redis_.has_value()) {
            return fresh;
        }
        return redis_->with_idempotent([&](auto& r) {
            const auto key = name_ + ":instance-id";
            r.setnx(key, fresh);
            return r.get(key).value();
        });
    }

    bool kept() const { return redis_.has_value(); }

private:
    std::optional<RedisRouter> redis_;
    std::string name_;
    std::uint64_t start_ = 0;
    std::vector<std::unique_ptr<ValkeyMap>> maps_;
};

} // namespace nf_config
