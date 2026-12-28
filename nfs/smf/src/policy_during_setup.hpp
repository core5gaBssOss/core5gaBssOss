#pragma once

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <cstddef>
#include <deque>
#include <exception>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace smf {

// ADR-0953: the PCF's updated decisions (TS 29.512 4.2.3.2) for sessions that are being set up.
// The CHF's first grant can take a policy counter over a step, and the PCF then tells the SMF
// before there is an N4 session to change. They wait here, in their order, until there is one.
class PolicyDuringSetup {
public:
    static constexpr std::size_t kMostPerSession = 16;

    enum class Held { Yes, NotInSetup, Full };

    void begin(const std::string& ref) {
        const std::lock_guard lock(mutex_);
        waiting_.try_emplace(ref);
    }

    Held hold(const std::string& ref, nlohmann::json decision) {
        const std::lock_guard lock(mutex_);
        const auto it = waiting_.find(ref);
        if (it == waiting_.end()) {
            return Held::NotInSetup;
        }
        if (it->second.size() >= kMostPerSession) {
            return Held::Full;
        }
        it->second.push_back(std::move(decision));
        return Held::Yes;
    }

    // What waits now; it goes on waiting.
    std::vector<nlohmann::json> waiting(const std::string& ref) const {
        const std::lock_guard lock(mutex_);
        const auto it = waiting_.find(ref);
        return it == waiting_.end()
                   ? std::vector<nlohmann::json>{}
                   : std::vector<nlohmann::json>(it->second.begin(), it->second.end());
    }

    // The set-up is over. False when decisions wait: they are for finish().
    bool end_if_none_waits(const std::string& ref) {
        const std::lock_guard lock(mutex_);
        const auto it = waiting_.find(ref);
        if (it != waiting_.end() && !it->second.empty()) {
            return false;
        }
        waiting_.erase(ref);
        return true;
    }

    // The set-up is over: gives each decision to `apply`. One that comes meanwhile waits behind
    // them, so none overtakes another. One that cannot be applied does not keep the others back.
    template <typename Apply> void finish(const std::string& ref, const Apply& apply) {
        for (;;) {
            nlohmann::json next;
            {
                const std::lock_guard lock(mutex_);
                const auto it = waiting_.find(ref);
                if (it == waiting_.end()) {
                    return;
                }
                if (it->second.empty()) {
                    waiting_.erase(it);
                    return;
                }
                next = std::move(it->second.front());
                it->second.pop_front();
            }
            try {
                apply(next);
            } catch (const std::exception& e) {
                spdlog::warn("smf: a policy update for smContextRef {} failed: {}", ref, e.what());
            }
        }
    }

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::deque<nlohmann::json>> waiting_;
};

} // namespace smf
