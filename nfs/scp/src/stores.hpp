#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include "nf_config/kept_map.hpp"

// Private to nfs/scp -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule. Kept in Valkey over a restart (ADR-1111).

namespace scp {

// Backs Nscp_EventExposure's `/subscriptions` collection + `/subscriptions/{subscriptionId}`
// individual resource. Keyed by an SCP-generated subscriptionId. Value is the raw
// `ScpEventExposureSubscription` (TS29570) as JSON. Real, disclosed (see nfs/scp/src/main.cpp's
// own top comment): the SCP forwards messages (relay.hpp, ADR-0883) but does not report
// its signalling as `ScpSignallingInfo`, so this
// store is real, tested CRUD on the subscription resource itself, with no notification ever
// fired -- same disclosed-gap shape as nfs/nef's own `PfdSubscriptionStore` (ADR-0185).
class ScpEventSubscriptionStore {
public:
    explicit ScpEventSubscriptionStore(nf_config::StateMap* state = nullptr,
                                       std::uint64_t first_id = 1)
        : subscriptions_(state), next_id_(first_id) {}

    std::string create(nlohmann::json subscription);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    // Returns the patched value (RFC 6902 JSON Patch via nlohmann::json::patch(), same precedent
    // as nfs/nrf's own NfRegistry::apply_patch), or nullopt if sub_id doesn't exist or the patch
    // itself throws.
    std::optional<nlohmann::json> patch(const std::string& sub_id, const nlohmann::json& patch_ops);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> subscriptions_;
    std::uint64_t next_id_;
};

} // namespace scp
