#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "nf_config/kept_map.hpp"

// Private to nfs/nssf -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule. In-memory only, no persistence across restarts -- same disclosed
// simplification as every other NF's store built so far (e.g. nfs/pcf's AmPolicyStore/
// AppSessionStore, see that file's own header for the same reasoning: these hold plain
// nlohmann::json rather than a generated struct because every route handler already builds/reads
// the full JSON representation directly, so a typed store would just add a second place for
// fields to drift out of sync with the wire format).

namespace nssf {

// Why NssaiAvailabilityStore::patch failed (ADR-0802): the two answer differently on the wire.
enum class PatchFailure {
    NotFound,   // no resource for the nfId: 404 RESOURCE_NOT_FOUND (TS 29.531 table 6.2.7.3-1)
    Unappliable // the RFC 6902 patch cannot be applied to it: 400 INVALID_MSG_FORMAT
};

// Backs Nnssf_NSSAIAvailability's `/nssai-availability/{nfId}` resource (NSSAIAvailabilityPut/
// Patch/Delete). Keyed by the NF service consumer's own nfId (an AMF, per the real spec's own
// summary text on all three operations). Value is the raw submitted `NssaiAvailabilityInfo`
// (TS29531) as JSON -- PUT replaces it whole, PATCH applies an RFC 6902 JSON Patch via
// nlohmann::json::patch() (same precedent as nfs/nrf/src/registry.cpp's own NfRegistry::
// apply_patch), DELETE removes it.
class NssaiAvailabilityStore {
public:
    explicit NssaiAvailabilityStore(nf_config::StateMap* state = nullptr) : data_(state) {}

    // False when the same was there already.
    bool put(const std::string& nf_id, nlohmann::json info);
    std::optional<nlohmann::json> get(const std::string& nf_id);
    // Returns the patched value, or why it could not be patched. An unappliable patch, or one whose
    // result `check` refuses by an exception, leaves the stored value unchanged (ADR-0931).
    std::expected<nlohmann::json, PatchFailure>
    patch(const std::string& nf_id,
          const nlohmann::json& patch_ops,
          const std::function<void(const nlohmann::json&)>& check);
    bool remove(const std::string& nf_id);
    // Every stored NssaiAvailabilityInfo: NSSelectionGet checks the per-TA S-NSSAI support in
    // them (ADR-0640).
    std::vector<nlohmann::json> list_all();
    // The same with the nfId of each.
    std::vector<std::pair<std::string, nlohmann::json>> records();

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> data_;
};

// Backs Nnssf_NSSAIAvailability's `/nssai-availability/subscriptions` collection +
// `/nssai-availability/subscriptions/{subscriptionId}` individual resource. Keyed by an
// NSSF-generated subscriptionId. Value is the raw submitted `NssfEventSubscriptionCreateData`
// (TS29531) as JSON -- same store shape as NssaiAvailabilityStore above, same reasoning.
class NssaiAvailabilitySubscriptionStore {
public:
    explicit NssaiAvailabilitySubscriptionStore(nf_config::StateMap* state = nullptr,
                                                std::uint64_t first_id = 1)
        : subscriptions_(state), next_id_(first_id) {}

    std::string create(nlohmann::json subscription);
    std::optional<nlohmann::json> get(const std::string& subscription_id);
    std::expected<nlohmann::json, PatchFailure>
    patch(const std::string& subscription_id,
          const nlohmann::json& patch_ops,
          const std::function<void(const nlohmann::json&)>& check);
    bool remove(const std::string& subscription_id);
    // Real `nssaiAvailabilityNotification` delivery (see main.cpp's deliver_nssai_availability_
    // notification) needs the full {subscriptionId, subscription} set to match each one's own
    // `taiList` against the TAI(s) an update affected.
    std::vector<std::pair<std::string, nlohmann::json>> list_all();

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> subscriptions_;
    std::uint64_t next_id_;
};

} // namespace nssf
