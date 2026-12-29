#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "TS29518_Namf_MBSBroadcast.hpp"
#include "nf_config/state_map.hpp"

// Private to nfs/amf. Five id-keyed subscription stores, plus one id-keyed non-subscription
// resource store reusing the same IdKeyedStore template, backing:
//   - N1N2MessageSubscribe / N1N2MessageUnSubscribe   (TS29518_Namf_Communication.yaml,
//     UeN1N2InfoSubscriptionCreateData, scoped to a ueContextId)
//   - NonUeN2InfoSubscribe / NonUeN2InfoUnSubscribe    (NonUeN2InfoSubscriptionCreateData)
//   - AMFStatusChangeSubscribe / UnSubscribe / SubscribeModfy (SubscriptionData_Namf_Communication)
//   - CreateSubscription / ModifySubscription / DeleteSubscription
//   (TS29518_Namf_EventExposure.yaml,
//     AmfEventSubscription, individual-subscription family at /subscriptions)
//   - CreateAMFSetLevelBulkSubscription / Modify.../Delete... (same AmfEventSubscription schema,
//     genuinely separate resource family/id space at /set-subscriptions per the YAML -- kept as a
//     second store instance, not merged with the one above, same "distinct resource, not a rename"
//     precedent as nfs/udr's OperatorSpecificDataStore vs PolicyOperatorSpecificDataStore)
//
// All five follow the same trivial assign-id/store/remove shape as
// nfs/nrf/src/registry.hpp's SubscriptionRegistry -- factored into one template here since it's
// genuinely repeated within this NF (not a speculative abstraction; see CLAUDE.md's "three
// similar lines is better than a premature abstraction" -- this is well past that bar). In-memory
// only, no persistence across restarts, same disclosed simplification as NRF's registry (ADR-0015).
//
// Disclosed gap shared with NRF's SubscriptionRegistry: notification DELIVERY is not implemented
// here at all (NRF at least attempts best-effort delivery). AMF has no trigger path that would ever
// fire one yet -- the events these subscriptions describe (N1/N2 message arrival, non-UE N2 info,
// AMF status change, and now AmfEventSubscription's own eventList -- registration/connectivity/
// reachability/etc.) all ultimately originate from real UE/RAN activity or operational state
// changes this lab build cannot produce (no NGAP/N2, no multi-AMF deployment). Subscriptions are
// stored and can be created/removed correctly; nothing notifies them. Not silently omitted -- there
// is currently no honest way to test delivery without fabricating a trigger.
//
// Update (ADR-0651): the Namf_EventExposure subscriptions (both stores) are now notified, from
// the NGAP registration, deregistration, PathSwitchRequest and HandoverNotify paths -- see
// event_exposure.hpp for what is and is not covered. The other three stores still only store.

namespace amf {

template <typename T> class IdKeyedStore {
public:
    // With a StateMap the items survive a restart, for a T that converts to and from JSON
    // (ADR-0873). `first_id` is then above every earlier one.
    explicit IdKeyedStore(std::string id_prefix,
                          nf_config::StateMap* state = nullptr,
                          std::uint64_t first_id = 1)
        : id_prefix_(std::move(id_prefix)), next_id_(first_id), state_(state) {
        if constexpr (kHasJson) {
            if (state_ != nullptr) {
                for (const auto& [id, text] : state_->load()) {
                    items_.emplace(id, nlohmann::json::parse(text).template get<T>());
                }
            }
        }
    }

    std::string create(T value) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string id = id_prefix_ + std::to_string(next_id_++);
        save(id, value);
        items_.emplace(id, std::move(value));
        return id;
    }

    std::optional<T> get(const std::string& id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = items_.find(id);
        if (it == items_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    // Returns false if id doesn't exist (caller's responsibility to turn that into a 404).
    bool update(const std::string& id, T value) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = items_.find(id);
        if (it == items_.end()) {
            return false;
        }
        save(id, value);
        it->second = std::move(value);
        return true;
    }

    // A copy of every (id, value), for the Namf_EventExposure notifier (event_exposure.hpp), which
    // must not hold the store's lock across an outbound HTTP call.
    std::vector<std::pair<std::string, T>> snapshot() {
        std::lock_guard<std::mutex> lock(mutex_);
        return {items_.begin(), items_.end()};
    }

    // The first (id, value) that `wanted` accepts.
    template <typename Wanted> std::optional<std::pair<std::string, T>> find(const Wanted& wanted) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [id, value] : items_) {
            if (wanted(value)) {
                return std::pair{id, value};
            }
        }
        return std::nullopt;
    }

    bool remove(const std::string& id) {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool known = items_.erase(id) > 0;
        if (known && state_ != nullptr) {
            state_->remove(id);
        }
        return known;
    }

private:
    static constexpr bool kHasJson = requires(const T& t, const nlohmann::json& j) {
        nlohmann::json(t);
        j.get<T>();
    };

    void save(const std::string& id, const T& value) {
        if constexpr (kHasJson) {
            if (state_ != nullptr) {
                state_->put(id, nlohmann::json(value).dump());
            }
        }
    }

    std::string id_prefix_;
    std::mutex mutex_;
    std::unordered_map<std::string, T> items_;
    std::uint64_t next_id_;
    nf_config::StateMap* state_;
};

// N1N2MessageSubscribe's resource is scoped by BOTH ueContextId (path) and subscriptionId
// (assigned) -- N1N2MessageUnSubscribe must 404 if subscriptionId exists but under a different
// ueContextId, not just check subscriptionId alone. IdKeyedStore alone can't express that second
// dimension, so it's paired with the owning ueContextId here.
struct UeN1N2Subscription {
    std::string ue_context_id;
    sbi_gen::UeN1N2InfoSubscriptionCreateData data;
};

using UeN1N2SubscriptionStore = IdKeyedStore<UeN1N2Subscription>;
using NonUeN2SubscriptionStore = IdKeyedStore<sbi_gen::NonUeN2InfoSubscriptionCreateData>;
using AmfStatusSubscriptionStore = IdKeyedStore<sbi_gen::SubscriptionData_Namf_Communication>;
// Backs both /subscriptions and /set-subscriptions (Namf_EventExposure) -- instantiated twice in
// main.cpp with distinct id prefixes, since the two are genuinely separate resource collections per
// TS29518_Namf_EventExposure.yaml even though they share the same AmfEventSubscription schema.
using AmfEventSubscriptionStore = IdKeyedStore<sbi_gen::AmfEventSubscription>;
// Backs Namf_MBSBroadcast's ContextCreate/ContextDelete/ContextUpdate (ADR-0200) -- not a
// subscription, just the same real assign-id/store/remove shape reused for a different resource
// type (a broadcast MBS session context, keyed by server-assigned mbsContextRef).
using MbsBroadcastContextStore = IdKeyedStore<sbi_gen::ContextCreateReqData>;

} // namespace amf
