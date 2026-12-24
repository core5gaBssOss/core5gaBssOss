#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nf_config/state_map.hpp"

// ADR-0830: the SMF's Default Termination Action (TS 32.255 V19.7.0 5.2.1.8), what happens to a
// rating group's packets when the CHF grants no quota for it. Header-only and pure apart from the
// lock, so it is unit-tested.
namespace smf::no_quota {

enum class Action { Allow, Drop };

inline std::optional<Action> parse_action(std::string_view text) {
    if (text == "allow") {
        return Action::Allow;
    }
    if (text == "drop") {
        return Action::Drop;
    }
    return std::nullopt;
}

// False for the two resultCodes of TS 32.291 (MultipleUnitInformation) that authorize the service
// without units; any other answer without units is a refusal, an absent resultCode included.
inline bool is_refusal(std::string_view result_code) {
    return result_code != "QUOTA_MANAGEMENT_NOT_APPLICABLE" && result_code != "QUOTA_MANAGEMENT";
}

// The flows whose gates this SMF closed. Thread-safe; in this process only.
class BlockedFlows {
public:
    using Clock = std::chrono::steady_clock;
    struct Flow {
        std::uint64_t cp_seid = 0;
        std::uint32_t urr_id = 0;
        std::uint64_t reported_octets = 0; // the UPF's last reported total
    };

    // With a StateMap it survives a restart; the flows ask for quota at once then (ADR-0873).
    explicit BlockedFlows(nf_config::StateMap* state = nullptr) : state_(state) {
        if (state_ == nullptr) {
            return;
        }
        for (const auto& [key, text] : state_->load()) {
            const auto slash = key.find('/');
            const Flow flow{std::stoull(key.substr(0, slash)),
                            static_cast<std::uint32_t>(std::stoul(key.substr(slash + 1))),
                            std::stoull(text)};
            flows_[{flow.cp_seid, flow.urr_id}] = {flow, Clock::now()};
        }
    }

    void block(const Flow& flow, Clock::time_point next_request) {
        const std::lock_guard lock(mutex_);
        if (state_ != nullptr) {
            state_->put(name({flow.cp_seid, flow.urr_id}), std::to_string(flow.reported_octets));
        }
        flows_[{flow.cp_seid, flow.urr_id}] = {flow, next_request};
    }
    bool contains(std::uint64_t cp_seid, std::uint32_t urr_id) const {
        const std::lock_guard lock(mutex_);
        return flows_.contains({cp_seid, urr_id});
    }
    void unblock(std::uint64_t cp_seid, std::uint32_t urr_id) {
        const std::lock_guard lock(mutex_);
        if (flows_.erase({cp_seid, urr_id}) > 0 && state_ != nullptr) {
            state_->remove(name({cp_seid, urr_id}));
        }
    }
    void forget_session(std::uint64_t cp_seid) {
        const std::lock_guard lock(mutex_);
        const auto first = flows_.lower_bound({cp_seid, 0});
        const auto last = flows_.lower_bound({cp_seid + 1, 0});
        if (state_ != nullptr) {
            for (auto it = first; it != last; ++it) {
                state_->remove(name(it->first));
            }
        }
        flows_.erase(first, last);
    }
    // The flows due for a new quota request; each is due again `interval` later.
    std::vector<Flow> take_due(Clock::time_point now, Clock::duration interval) {
        const std::lock_guard lock(mutex_);
        std::vector<Flow> due;
        for (auto& [key, entry] : flows_) {
            if (entry.second <= now) {
                entry.second = now + interval;
                due.push_back(entry.first);
            }
        }
        return due;
    }

private:
    using Key = std::pair<std::uint64_t, std::uint32_t>;
    static std::string name(const Key& key) {
        return std::to_string(key.first) + "/" + std::to_string(key.second);
    }

    nf_config::StateMap* state_;
    mutable std::mutex mutex_;
    std::map<Key, std::pair<Flow, Clock::time_point>> flows_;
};

} // namespace smf::no_quota
