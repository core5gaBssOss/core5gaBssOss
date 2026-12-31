#pragma once

#include "sbi_core/store_quota.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "expiry.hpp"

// Private to nfs/nef -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule. In-memory only, no persistence across restarts -- same disclosed
// simplification as every other NF's store built so far.
//
// ADR-0536 (REVIEW-5ae0ef1 SUS-02): every store a request can add to is bounded by an
// sbi_core::StoreQuota -- at most `max_entries` keys, and `max_per_consumer` keys created by one
// access-token sub. A create the quota refuses stores nothing and returns the reason; the handler
// answers it (nef_store_refused in main.cpp). Removing an entry releases its key.

namespace nef {

// Backs Nnef_PFDmanagement's `/applications`/`/applications/{appId}`/`/applications/partialpull`
// GET-only resource family. Keyed by `applicationId`. Value is the raw `PfdDataForApp` (TS29551)
// as JSON. Real, disclosed: this YAML has no operation anywhere that lets a caller WRITE PFD
// content into NEF (the real 3GPP AF-to-NEF PFD provisioning path is out of 3GPP's own SBI
// framework scope, not just unbuilt here) -- so this store is seed()-only, same precedent as
// several of UDR's own real "no live write path exists" stores (e.g. `SponsorConnectivityDataStore`
// before ADR-0182's own turn).
class PfdCatalogStore {
public:
    void seed(const std::string& application_id, nlohmann::json pfd_data_for_app);
    std::optional<nlohmann::json> get(const std::string& application_id);
    std::vector<nlohmann::json> get_many(const std::vector<std::string>& application_ids);
    // Real AppFetchPartialUpdate semantics: returns the stored PfdDataForApp only if its own
    // `pfdTimestamp` is later than `since` (ISO8601 UTC strings, lexicographically comparable in
    // this project's own generated DateTime format -- same real, disclosed string-compare
    // precedent used elsewhere), else nullopt ("not changed").
    std::optional<nlohmann::json> get_if_changed_since(const std::string& application_id,
                                                       const std::optional<std::string>& since);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> catalog_;
};

// Backs Nnef_PFDmanagement's `/subscriptions` collection + `/subscriptions/{subscriptionId}`
// individual resource. Keyed by an NEF-generated subscriptionId. Value is the raw
// `PfdSubscription` (TS29551) as JSON.
class PfdSubscriptionStore {
public:
    explicit PfdSubscriptionStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool put(const std::string& sub_id, nlohmann::json subscription);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0207 (gap-closure task #164, first NEF slice). Backs Nnef_DNAIMapping's individual DNAI
// Mapping Subscription resource (TS29591 paths + TS29522_DNAIMapping.yaml schemas) -- keyed by an
// NEF-generated subscriptionId. Same real create/get/remove shape as `PfdSubscriptionStore`
// above, deliberately re-implemented as its own class (not shared) since each real resource type
// has its own real id namespace/lifecycle.
class DnaiMapSubStore {
public:
    explicit DnaiMapSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0207 (gap-closure task #164, first NEF slice). Backs Nnef_EASDeployment's individual EAS
// Deployment Event Subscription resource (TS29591). Keyed by an NEF-generated subscriptionId.
class EasDeploySubStore {
public:
    explicit EasDeploySubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0208 (gap-closure task #164, second NEF slice). Backs Nnef_SMContext's Individual SM
// Context resource (TS29541) -- keyed by an NEF-generated smContextId. `update` applies the real
// `SmContextUpdateData` fields present in the request on top of the stored representation (all
// its own fields are optional per the real YAML, i.e. a partial update), not a full replace.
class SmContextStore {
public:
    explicit SmContextStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json created_data,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sm_context_id);
    bool update(const std::string& sm_context_id, const nlohmann::json& partial_update);
    bool remove(const std::string& sm_context_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> contexts_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0208 (gap-closure task #164, second NEF slice). Backs Nnef_ECSAddress's Individual ECS
// Address Configuration Information Subscription resource (TS29591). `patch` applies a real RFC
// 7396 JSON Merge Patch (matches the YAML's own declared `application/merge-patch+json` request
// content type for `ModifyIndividualSubcription` exactly -- nlohmann::json's own `merge_patch`
// implements RFC 7396 natively, not a hand-rolled approximation).
class EcsAddrCfgInfoSubStore {
public:
    explicit EcsAddrCfgInfoSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool put(const std::string& sub_id, nlohmann::json subscription);
    bool patch(const std::string& sub_id, const nlohmann::json& merge_patch);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0209 (gap-closure task #164, third NEF slice). Backs Nnef_EventExposure's Individual
// Network Exposure Event Subscription resource (TS29591). Same real create/get/put/remove shape
// as `PfdSubscriptionStore` -- no PATCH exists on this real resource (only Create/Get/Replace/
// Delete per its own YAML).
class NefEventExposureSubStore {
public:
    explicit NefEventExposureSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool put(const std::string& sub_id, nlohmann::json subscription);
    bool remove(const std::string& sub_id);
    // ADR-0538: `decide` on every subscription under the lock; a removed one releases its quota.
    // The number removed.
    std::size_t sweep(const std::function<SweepAction(nlohmann::json&)>& decide);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0210 (gap-closure task #164, fourth and final NEF slice). Backs Nnef_TrafficInfluenceData's
// Individual Traffic Influence Subscription resource (TS29591). Same real create/get/put/remove
// shape as `PfdSubscriptionStore` -- no PATCH exists on this real resource.
class TrafficInfluDataSubStore {
public:
    explicit TrafficInfluDataSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool put(const std::string& sub_id, nlohmann::json subscription);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// Shared real create/get/put/patch(RFC 7396 merge-patch)/remove shape backing
// Nnef_Inference/Nnef_Training/Nnef_VFLInference/Nnef_VFLTraining's own Individual Subscription
// resources -- each deliberately its own class (not templated/shared) since each real resource has
// its own real id namespace/lifecycle, same precedent as every other NEF subscription store.
// ADR-0302: the AF-facing TS 29.522 TrafficInfluence subscriptions, keyed by "{afId}/{subId}" so
// one AF cannot read or delete another's -- the resource is genuinely per-AF in the spec's own
// path, and a flat id namespace would quietly make it global.
class AfTrafficInfluenceSubStore {
public:
    explicit AfTrafficInfluenceSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal>
    create(const std::string& af_id, nlohmann::json subscription, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& af_id, const std::string& sub_id);
    std::vector<nlohmann::json> list(const std::string& af_id);
    bool put(const std::string& af_id, const std::string& sub_id, nlohmann::json subscription);
    std::optional<nlohmann::json>
    merge_patch(const std::string& af_id, const std::string& sub_id, const nlohmann::json& patch);
    bool remove(const std::string& af_id, const std::string& sub_id);

private:
    static std::string key(const std::string& af_id, const std::string& sub_id) {
        return af_id + "/" + sub_id;
    }
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0315: AF-facing TS 29.122 AsSessionWithQoS subscriptions, keyed by "{scsAsId}/{subId}" for
// the same reason the TrafficInfluence store is (ADR-0302): the resource is per-AF in the spec's
// own path, and a flat id namespace would quietly make one AF's QoS subscriptions visible to
// another.
class AfQosSubStore {
public:
    explicit AfQosSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal>
    create(const std::string& af_id, nlohmann::json subscription, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& af_id, const std::string& sub_id);
    std::vector<nlohmann::json> list(const std::string& af_id);
    bool put(const std::string& af_id, const std::string& sub_id, nlohmann::json subscription);
    std::optional<nlohmann::json>
    merge_patch(const std::string& af_id, const std::string& sub_id, const nlohmann::json& patch);
    bool remove(const std::string& af_id, const std::string& sub_id);
    // ADR-0315: the PCF app-session this subscription created, so DELETE can tear the right one
    // down. Without it the AF could delete its subscription while the QoS it asked for stayed
    // installed at PCF -- an authorisation that outlives the request that made it.
    void set_app_session(const std::string& af_id,
                         const std::string& sub_id,
                         const std::string& app_session_id);
    std::optional<std::string> app_session(const std::string& af_id, const std::string& sub_id);

private:
    static std::string key(const std::string& af_id, const std::string& sub_id) {
        return af_id + "/" + sub_id;
    }
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::unordered_map<std::string, std::string> app_sessions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0316: AF-facing TS 29.122 MonitoringEvent subscriptions, keyed "{scsAsId}/{subId}" for the
// same per-AF isolation reason as the two AF stores above.
class AfMonitoringSubStore {
public:
    explicit AfMonitoringSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal>
    create(const std::string& af_id, nlohmann::json subscription, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& af_id, const std::string& sub_id);
    // Who made it: the NF instance ID in its token. Empty: nobody, or it is gone.
    std::string consumer(const std::string& af_id, const std::string& sub_id);
    std::vector<nlohmann::json> list(const std::string& af_id);
    bool put(const std::string& af_id, const std::string& sub_id, nlohmann::json subscription);
    bool remove(const std::string& af_id, const std::string& sub_id);
    struct Kept {
        std::string af_id;
        std::string sub_id;
        nlohmann::json subscription;
    };
    std::vector<Kept> all_of(const std::function<bool(const nlohmann::json&)>& wanted);
    // The UDM ee-subscription this created: "{ueIdentity}/{subscriptionId}", so DELETE can remove
    // the right one. Same reasoning as ADR-0315's app-session tracking -- a monitoring
    // subscription the AF deleted must not keep UDM reporting events to a NEF callback for a
    // subscription that no longer exists.
    void set_ee_subscription(const std::string& af_id,
                             const std::string& sub_id,
                             const std::string& ue_identity,
                             const std::string& ee_sub_id);
    std::optional<std::pair<std::string, std::string>> ee_subscription(const std::string& af_id,
                                                                       const std::string& sub_id);
    // ADR-0538: `decide` on every subscription under the lock. The UDM ee-subscriptions of the
    // removed ones, for the caller to delete at the UDM outside the lock.
    std::vector<std::pair<std::string, std::string>>
    sweep(const std::function<SweepAction(nlohmann::json&)>& decide);

private:
    static std::string key(const std::string& af_id, const std::string& sub_id) {
        return af_id + "/" + sub_id;
    }
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::unordered_map<std::string, std::pair<std::string, std::string>> ee_subs_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0319: AF-provisioned UE-ID mappings (TS 29.522 UEId). The provisioned resource is a
// ProSe/Ranging application-layer-id <-> GPSI pair -- NOT an IP-to-identity mapping, which is a
// different thing the lookup operations in the same file ask for.
class AfUeIdMappingStore {
public:
    explicit AfUeIdMappingStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal>
    create(const std::string& af_id, nlohmann::json mapping, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& af_id, const std::string& id);
    std::vector<nlohmann::json> list(const std::string& af_id);
    bool put(const std::string& af_id, const std::string& id, nlohmann::json mapping);
    std::optional<nlohmann::json>
    merge_patch(const std::string& af_id, const std::string& id, const nlohmann::json& patch);
    bool remove(const std::string& af_id, const std::string& id);

private:
    static std::string key(const std::string& af_id, const std::string& id) {
        return af_id + "/" + id;
    }
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> mappings_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0321: AF-facing TS 29.522 ServiceParameter subscriptions, per-AF keyed like the others.
class AfServiceParamSubStore {
public:
    explicit AfServiceParamSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal>
    create(const std::string& af_id, nlohmann::json subscription, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& af_id, const std::string& sub_id);
    std::vector<nlohmann::json> list(const std::string& af_id);
    bool put(const std::string& af_id, const std::string& sub_id, nlohmann::json subscription);
    std::optional<nlohmann::json>
    merge_patch(const std::string& af_id, const std::string& sub_id, const nlohmann::json& patch);
    bool remove(const std::string& af_id, const std::string& sub_id);

private:
    static std::string key(const std::string& af_id, const std::string& sub_id) {
        return af_id + "/" + sub_id;
    }
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

// ADR-0322: one store shape reused by the AF-facing provisioning services that share it.
//
// Deliberately generic where the earlier AF stores were not: AfTrafficInfluenceSubStore,
// AfQosSubStore, AfMonitoringSubStore and AfServiceParamSubStore each carry service-specific
// state (a PCF app-session id, a UDM ee-subscription pair), which is why they are separate
// classes. These three carry NONE -- they are per-AF keyed documents with identical lifecycles --
// so a shared class is the honest expression of that, not a premature abstraction over things
// that differ.
class AfDocumentStore {
public:
    explicit AfDocumentStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal>
    create(const std::string& af_id, nlohmann::json document, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& af_id, const std::string& id);
    std::vector<nlohmann::json> list(const std::string& af_id);
    bool put(const std::string& af_id, const std::string& id, nlohmann::json document);
    std::optional<nlohmann::json>
    merge_patch(const std::string& af_id, const std::string& id, const nlohmann::json& patch);
    // RFC 6902 JSON Patch, for the two services whose PATCH declares
    // application/json-patch+json rather than application/merge-patch+json (ADR-0326:
    // TS29522_ImsParamProvision and TS29522_ImsSessionManagement). Applied under the same lock as
    // every other mutation, so it is atomic with respect to concurrent writers -- a
    // get/apply/put sequence in the handler would not be. Returns nullopt when there is no such
    // document; propagates nlohmann's exception when the patch itself is invalid (unknown op, a
    // failed "test"), which the caller renders as a 400.
    std::optional<nlohmann::json>
    json_patch(const std::string& af_id, const std::string& id, const nlohmann::json& patch);
    // Create at a caller-chosen id, for the APIs whose PUT is an upsert -- TS 29.122/29.522
    // define several where the AF names the resource and PUT creates it if absent. Distinct from
    // create(), which allocates the id itself. Returns false only if the id is already taken,
    // which the PUT path has already ruled out via put().
    // Since ADR-0536 a new id the quota refuses is the error; otherwise false when the id is taken.
    std::expected<bool, sbi_core::Refusal> create_with_id(const std::string& af_id,
                                                          const std::string& id,
                                                          nlohmann::json document,
                                                          const std::string& consumer);
    bool remove(const std::string& af_id, const std::string& id);
    // ADR-0538: `decide` on every document under the lock; a removed one releases its quota.
    // The number removed and rewritten.
    struct SweepCount {
        std::size_t removed = 0;
        std::size_t rewritten = 0;
    };
    SweepCount sweep(const std::function<SweepAction(nlohmann::json&)>& decide);

private:
    static std::string key(const std::string& af_id, const std::string& id) {
        return af_id + "/" + id;
    }
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> documents_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

class InferEventSubStore {
public:
    explicit InferEventSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool put(const std::string& sub_id, nlohmann::json subscription);
    bool patch(const std::string& sub_id, const nlohmann::json& merge_patch);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

class TrainEventsSubStore {
public:
    explicit TrainEventsSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool put(const std::string& sub_id, nlohmann::json subscription);
    bool patch(const std::string& sub_id, const nlohmann::json& merge_patch);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

class VflInferSubStore {
public:
    explicit VflInferSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool put(const std::string& sub_id, nlohmann::json subscription);
    bool patch(const std::string& sub_id, const nlohmann::json& merge_patch);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

class NefVflTrainSubStore {
public:
    explicit NefVflTrainSubStore(sbi_core::StoreLimits limits) : quota_(limits) {}
    std::expected<std::string, sbi_core::Refusal> create(nlohmann::json subscription,
                                                         const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& sub_id);
    bool put(const std::string& sub_id, nlohmann::json subscription);
    bool patch(const std::string& sub_id, const nlohmann::json& merge_patch);
    bool remove(const std::string& sub_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> subscriptions_;
    std::uint64_t next_id_ = 1;
    sbi_core::StoreQuota quota_;
};

} // namespace nef
