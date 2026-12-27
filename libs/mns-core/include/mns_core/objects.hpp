// The tree of managed objects of a producer, kept over a restart, and the notifications about it to
// the NtfSubscriptionControl objects in it (TS 28.532 11.1.1, TS 28.622 4.3.22; ADR-0935).
#pragma once

#include "sbi_core/bounded_worker.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "mns_core/prov_mns.hpp"
#include "nf_config/state_map.hpp"

namespace mns {

constexpr const char* kSubscriptionClass = "NtfSubscriptionControl";

class ObjectStore {
public:
    // `base`: the top object, always there. `state` may be null: then nothing outlives a restart.
    // `href_root`: {MnSRoot} of this producer, for the notifications.
    ObjectStore(std::string base, nf_config::StateMap* state, std::string href_root, Send send);

    const std::string& base() const { return base_; }
    std::optional<nlohmann::json> get(const std::string& dn) const;
    std::vector<std::string> below(const std::string& dn) const;
    std::vector<std::string> of_class(const std::string& object_class) const;
    // Creates or changes the object. Nothing happens when nothing differs.
    void put(const std::string& dn, const nlohmann::json& attributes);
    void erase(const std::string& dn);

    // The attributes of a new or changed NtfSubscriptionControl.
    static Result<void> check_subscription(const nlohmann::json& attributes);

private:
    void publish(const std::string& type, const std::string& dn, const nlohmann::json& more);

    const std::string base_;
    nf_config::StateMap* const state_;
    const std::string href_root_;
    const Send send_;
    mutable std::mutex mutex_;
    std::map<std::string, nlohmann::json> objects_;
    std::uint32_t next_notification_ = 1;
    sbi_core::BoundedWorker worker_{1000}; // last: its jobs use the others
};

} // namespace mns
