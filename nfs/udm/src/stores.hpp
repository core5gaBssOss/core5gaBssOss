#pragma once

#include "sbi_core/store_quota.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aka_crypto/milenage.hpp"
#include "nf_config/kept_map.hpp"

// Private to nfs/udm -- not shared with any other NF, per CLAUDE.md's "no NF includes another NF's
// private headers" rule. With a StateMap the entries are there after a restart
// (ADR-1111).
//
// ADR-0535 (REVIEW-5ae0ef1 SUS-02): every store is bounded by an sbi_core::StoreQuota -- at most
// `max_entries` keys, and `max_per_consumer` keys created by one access-token sub. An insert of a
// new key that the quota refuses changes nothing and reports it (false / std::nullopt); the
// handler answers 500 INSUFFICIENT_RESOURCES. The three subscription stores also keep each
// subscription's confirmed expiry and drop it once passed (remove_expired, run by a sweeper).

namespace udm {

using Clock = std::chrono::system_clock;

// Re-confirms, under a subscription store's lock, the expiry of a document a modify produced:
// writes the confirmed time into the document and returns it. Throws std::invalid_argument when
// the proposed value is not an RFC 3339 date-time; the store then changes nothing.
using ExpiryFinisher = std::function<Clock::time_point(nlohmann::json&)>;

// One subscriber's AKA material as the UDM uses it for vector generation. Since ADR-0383 it is read
// from the UDR's authentication-subscription document on every request (udr_auth_source.hpp) --
// never held in the UDM. SQN rules: +1 per vector (ADR-0026), SQN_MS + 2^16 on a verified AUTS
// resync (ADR-0037); no full TS 33.102 Annex C windowing.
struct AuthenticationSubscription {
    aka_crypto::Key128 k;
    aka_crypto::Key128 opc;
    aka_crypto::Sqn sqn;
    aka_crypto::Amf amf;
    std::string authentication_method; // "5G_AKA" or "EAP_AKA_PRIME"
    // ADR-0495: AuthenticationSubscription.akmaAllowed / routingId (TS 29.505), relayed to the
    // AUSF as AuthenticationInfoResult.akmaInd / routingId (TS 33.535 6.1 step 2).
    bool akma_allowed = false;
    std::string routing_id;
    bool nswo_allowed = false; // ADR-0912: AuthenticationSubscription.nswoAllowed
};

// The entries of an earlier start count for the store, no longer for the one that made them.
template <typename V>
void readmit(const nf_config::KeptMap<V>& entries, sbi_core::StoreQuota& quota) {
    for (const auto& [key, value] : entries) {
        quota.admit(key, {});
    }
}

nlohmann::json to_json_time(Clock::time_point at);
Clock::time_point from_json_time(const nlohmann::json& at);

// Backs Nudm_UEAU's ConfirmAuth (create) and DeleteAuth (remove). Keyed by a UDM-generated
// authEventId; also tracks the owning supi so DeleteAuth can be scoped correctly, same pattern as
// nfs/udm's own SdmSubscriptionStore.
class AuthEventStore {
public:
    explicit AuthEventStore(sbi_core::StoreLimits limits,
                            nf_config::StateMap* state = nullptr,
                            std::uint64_t first_id = 1)
        : events_(state), next_id_(first_id), quota_(limits) {
        readmit(events_, quota_);
    }
    // std::nullopt: the store is full.
    std::optional<std::string>
    create(const std::string& supi, nlohmann::json event, const std::string& consumer);
    bool remove(const std::string& supi, const std::string& auth_event_id);
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0214). Backs `GetRgAuthData`:
    // real, disclosed design choice -- since TS29503_Nudm_UEAU.yaml's own `RgAuthCtx.authInd`
    // isn't backed by any other real state this project already tracks, this project treats "the
    // FN-RG's UE is authenticated" as "a `ConfirmAuth`-created `AuthEvent` with `success: true`
    // exists for this supi", reusing the exact real event data `ConfirmAuth`/`DeleteAuth` already
    // write/remove -- not a new, separate notion of "authenticated".
    bool has_successful_event(const std::string& supi);

private:
    struct Entry {
        std::string supi;
        nlohmann::json event;

        NLOHMANN_DEFINE_TYPE_INTRUSIVE(Entry, supi, event)
    };
    std::mutex mutex_;
    nf_config::KeptMap<Entry> events_;
    std::uint64_t next_id_;
    sbi_core::StoreQuota quota_;
};

// Backs Nudm_UECM's AMF-3GPP-access registration group (3GppRegistration, Get3GppRegistration,
// Update3GppRegistration, deregAMF). Keyed by ueId (Supi) -- one AMF registration per UE, per
// TS29503_Nudm_UECM.yaml's `/{ueId}/registrations/amf-3gpp-access` resource (singular, not a
// collection).
class AmfRegistrationStore {
public:
    enum class Change { Done, NotRegistered, OtherAmf };

    explicit AmfRegistrationStore(sbi_core::StoreLimits limits,
                                  nf_config::StateMap* state = nullptr)
        : registrations_(state), quota_(limits) {
        readmit(registrations_, quota_);
    }
    // Replaces the registration. false: a new ue_id and the store is full; nothing stored. `before`
    // becomes the one that was replaced. A registration without a PEI keeps the known one, and what
    // tells only of this request is not stored (TS 29.503 table 6.2.6.2.2-1).
    bool put(const std::string& ue_id,
             nlohmann::json registration,
             const std::string& consumer,
             std::optional<nlohmann::json>* before = nullptr);
    std::optional<nlohmann::json> get(const std::string& ue_id);
    // The registration when its AMF still serves the UE: not when it has purged it.
    std::optional<nlohmann::json> serving(const std::string& ue_id);
    // An RFC 7396 JSON Merge Patch; nullopt if ue_id doesn't exist.
    std::optional<nlohmann::json> merge_patch(const std::string& ue_id,
                                              const nlohmann::json& patch);
    // ADR-0896: the same from an AMF, which must be the registered one: its GUAMI is in the patch
    // (TS 29.503 5.3.2.4.2 step 2a).
    Change patch_by_amf(const std::string& ue_id, const nlohmann::json& patch);
    // ADR-0896: sets the purge flag. Returns the registration as it was; none if there was none or
    // it had the flag.
    std::optional<nlohmann::json> purge(const std::string& ue_id);
    bool remove(const std::string& ue_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> registrations_;
    sbi_core::StoreQuota quota_;
};

// Nudm_UECM's AMF non-3GPP-access registration group (ADR-0216) has the same shape and rules.
using AmfNon3GppRegistrationStore = AmfRegistrationStore;

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0215). Backs
// `UpdateRoamingInformation`
// (`/{ueId}/registrations/amf-3gpp-access/roaming-info-update`) -- real, genuinely distinct
// resource from `AmfRegistrationStore` above (its own real `RoamingInfoUpdate` schema, its own
// real `201`-with-`Location`-vs-`204` response pair, not a field merged into the AMF registration
// document itself).
class RoamingInfoUpdateStore {
public:
    explicit RoamingInfoUpdateStore(sbi_core::StoreLimits limits,
                                    nf_config::StateMap* state = nullptr)
        : info_(state), quota_(limits) {
        readmit(info_, quota_);
    }
    // false: a new ue_id and the store is full; nothing stored.
    bool put(const std::string& ue_id, nlohmann::json info, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& ue_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> info_;
    sbi_core::StoreQuota quota_;
};

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0217). Backs Nudm_UECM's SMSF
// registration groups (3GppSmsfRegistration/Get3GppSmsfRegistration/
// UpdateSmsf3GppRegistration/3GppSmsfDeregistration and their real, separate non-3GPP-access
// counterparts). Real, deliberate: kept as two distinct instances of this one class rather than
// merged into a single store, even though both real spec resources share the identical
// `SmsfRegistration` schema -- same "real, distinct resource, not a rename" precedent
// `nfs/udr`'s own `SmsfContext3gppStore`/`SmsfNon3GppContextStore` already established. Keyed by
// ueId, in-memory, same shape as `AmfRegistrationStore` above.
class SmsfRegistrationStore {
public:
    explicit SmsfRegistrationStore(sbi_core::StoreLimits limits,
                                   nf_config::StateMap* state = nullptr)
        : registrations_(state), quota_(limits) {
        readmit(registrations_, quota_);
    }
    // false: a new ue_id and the store is full; nothing stored.
    bool put(const std::string& ue_id, nlohmann::json registration, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& ue_id);
    std::optional<nlohmann::json> merge_patch(const std::string& ue_id,
                                              const nlohmann::json& patch);
    bool remove(const std::string& ue_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> registrations_;
    sbi_core::StoreQuota quota_;
};

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0218). Backs Nudm_UECM's IP-SM-GW
// registration resource (IpSmGwRegistration/GetIpSmGwRegistration/IpSmGwDeregistration -- real
// PUT+GET+DELETE, no PATCH exists for this resource in the real spec at all). Keyed by ueId,
// in-memory, same shape as `AmfRegistrationStore` above minus `merge_patch`.
class IpSmGwRegistrationStore {
public:
    explicit IpSmGwRegistrationStore(sbi_core::StoreLimits limits,
                                     nf_config::StateMap* state = nullptr)
        : registrations_(state), quota_(limits) {
        readmit(registrations_, quota_);
    }
    // false: a new ue_id and the store is full; nothing stored.
    bool put(const std::string& ue_id, nlohmann::json registration, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& ue_id);
    bool remove(const std::string& ue_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> registrations_;
    sbi_core::StoreQuota quota_;
};

// Backs Nudm_UECM's SMF registration group (Registration, RetrieveSmfRegistration,
// UpdateSmfRegistration, SmfDeregistration, GetSmfRegistration). Keyed by (ueId, pduSessionId) --
// a UE can have multiple concurrent PDU sessions, each with its own SMF registration
// (`/{ueId}/registrations/smf-registrations/{pduSessionId}`); GetSmfRegistration additionally
// needs to list every registration for a given ueId
// (`/{ueId}/registrations/smf-registrations`), hence the nested-map shape rather than a single
// flat map keyed by a composed string.
class PerUeRegistrationStore {
public:
    explicit PerUeRegistrationStore(sbi_core::StoreLimits limits,
                                    nf_config::StateMap* state = nullptr);
    // False when the quota refuses a new entry.
    bool put(const std::string& ue_id,
             const std::string& registration_id,
             nlohmann::json registration,
             const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& ue_id, const std::string& registration_id);
    std::optional<nlohmann::json> merge_patch(const std::string& ue_id,
                                              const std::string& registration_id,
                                              const nlohmann::json& patch);
    bool remove(const std::string& ue_id, const std::string& registration_id);
    std::vector<nlohmann::json> list_for_ue(const std::string& ue_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> registrations_; // by UE and registration
    std::unordered_map<std::string, std::set<std::string>> keys_of_ue_;
    sbi_core::StoreQuota quota_;
};

// By PDU session ID, and by nwdafRegistrationId.
using SmfRegistrationStore = PerUeRegistrationStore;
using NwdafRegistrationStore = PerUeRegistrationStore;

// Backs Nudm_SDM's Subscribe/Unsubscribe (`/{ueId}/sdm-subscriptions`). Same
// assign-id/store/remove shape as nfs/nrf's SubscriptionRegistry and nfs/amf's IdKeyedStore --
// UDM-local rather than reused from another NF's private header, per CLAUDE.md. Scoped by ueId
// (stored alongside the subscription data) the same way nfs/amf/src/subscriptions.hpp's
// UeN1N2Subscription pairs a subscription with its owning ueContextId, so Unsubscribe can 404 a
// subscriptionId that exists but belongs to a different ueId.
struct SdmSubscriptionEntry {
    std::string ue_id;
    nlohmann::json data;
    Clock::time_point expires_at; // the confirmed `expires` (ADR-0535)
};
void to_json(nlohmann::json& j, const SdmSubscriptionEntry& e);
void from_json(const nlohmann::json& j, SdmSubscriptionEntry& e);

class SdmSubscriptionStore {
public:
    explicit SdmSubscriptionStore(sbi_core::StoreLimits limits,
                                  nf_config::StateMap* state = nullptr,
                                  std::uint64_t first_id = 1)
        : subscriptions_(state), next_id_(first_id), quota_(limits) {
        readmit(subscriptions_, quota_);
    }
    // std::nullopt: the store is full.
    std::optional<std::string> create(SdmSubscriptionEntry entry, const std::string& consumer);
    std::optional<SdmSubscriptionEntry> get(const std::string& subscription_id);
    bool remove(const std::string& subscription_id);
    // Gap-closure (ADR-0232, task #169): backs Modify (real RFC 7396 JSON Merge Patch, same
    // `.merge_patch()` pattern this file's own registration-store merge_patch methods already
    // use). Real ownership check baked in -- a subscription_id that exists but belongs to a
    // different ue_id returns nullopt, same real 404 semantics `remove` above already applies via
    // the caller's own check in Unsubscribe.
    // ADR-0535: `finish` re-confirms the patched document's `expires`.
    std::optional<SdmSubscriptionEntry> merge_patch(const std::string& subscription_id,
                                                    const std::string& ue_id,
                                                    const nlohmann::json& patch,
                                                    const ExpiryFinisher& finish);
    // Drops every subscription whose confirmed expiry is not after `now`; returns how many.
    std::size_t remove_expired(Clock::time_point now);
    // ADR-0876: the subscriptions of one UE that have not expired, with their IDs.
    std::vector<std::pair<std::string, SdmSubscriptionEntry>> of_ue(const std::string& ue_id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<SdmSubscriptionEntry> subscriptions_;
    std::uint64_t next_id_;
    sbi_core::StoreQuota quota_;
};

// Gap-closure (ADR-0235, task #169): backs Nudm_SDM's shared-data subscription group
// (SubscribeToSharedData/UnsubscribeForSharedData/ModifySharedDataSubs,
// `/shared-data-subscriptions`
// -- real, genuinely NOT per-UE, unlike SdmSubscriptionStore above (no ue_id to scope ownership
// by), same real `SdmSubscription` schema and create/id-assign/merge-patch shape otherwise.
class SharedDataSubscriptionStore {
public:
    explicit SharedDataSubscriptionStore(sbi_core::StoreLimits limits,
                                         nf_config::StateMap* state = nullptr,
                                         std::uint64_t first_id = 1)
        : subscriptions_(state), next_id_(first_id), quota_(limits) {
        readmit(subscriptions_, quota_);
    }
    // std::nullopt: the store is full. `expires_at` is the confirmed `expires` (ADR-0535).
    std::optional<std::string>
    create(nlohmann::json data, Clock::time_point expires_at, const std::string& consumer);
    std::optional<nlohmann::json> get(const std::string& subscription_id);
    bool remove(const std::string& subscription_id);
    // ADR-0535: `finish` re-confirms the patched document's `expires`.
    std::optional<nlohmann::json> merge_patch(const std::string& subscription_id,
                                              const nlohmann::json& patch,
                                              const ExpiryFinisher& finish);
    // Drops every subscription whose confirmed expiry is not after `now`; returns how many.
    std::size_t remove_expired(Clock::time_point now);

private:
    struct Entry {
        nlohmann::json data;
        Clock::time_point expires_at;

        friend void to_json(nlohmann::json& j, const Entry& e) {
            j = {{"data", e.data}, {"expires_at", to_json_time(e.expires_at)}};
        }
        friend void from_json(const nlohmann::json& j, Entry& e) {
            e = {.data = j.at("data"), .expires_at = from_json_time(j.at("expires_at"))};
        }
    };
    std::mutex mutex_;
    nf_config::KeptMap<Entry> subscriptions_;
    std::uint64_t next_id_;
    sbi_core::StoreQuota quota_;
};

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #105, ADR-0082): backs Nudm_EE's
// CreateEeSubscription/UpdateEeSubscription/DeleteEeSubscription
// (`/{ueIdentity}/ee-subscriptions`). Same assign-id/store/remove shape as SdmSubscriptionStore
// above (this file's own established precedent for a UE-scoped subscription resource), kept as a
// distinct type rather than reused -- EE and SDM subscriptions are real, separate TS 29.503
// resources with their own real schemas, same "don't share state across distinct resource types
// even when the shape matches" precedent PCF's own AmPolicyStore/SmPolicyStore already set.
struct EeSubscriptionEntry {
    std::string ue_identity;
    nlohmann::json data;
    Clock::time_point expires_at; // the confirmed reportingOptions.expiry (ADR-0535)
    // ADR-0842: the SUPI a GPSI-keyed subscription stands for, resolved at subscribe time (an
    // SMS-GMSC subscribes by GPSI, TS 23.540 5.1.5 step 11); empty when ue_identity is the SUPI.
    std::string resolved_supi;
    // ADR-0901: the URIs of the subscriptions at the SMFs made for it.
    std::vector<std::string> at_nfs = {};
};
void to_json(nlohmann::json& j, const EeSubscriptionEntry& e);
void from_json(const nlohmann::json& j, EeSubscriptionEntry& e);

class EeSubscriptionStore {
public:
    explicit EeSubscriptionStore(sbi_core::StoreLimits limits,
                                 nf_config::StateMap* state = nullptr,
                                 std::uint64_t first_id = 1)
        : subscriptions_(state), next_id_(first_id), quota_(limits) {
        readmit(subscriptions_, quota_);
    }
    // std::nullopt: the store is full.
    std::optional<std::string> create(EeSubscriptionEntry entry, const std::string& consumer);
    std::optional<EeSubscriptionEntry> get(const std::string& subscription_id);
    // Applies an RFC 6902 JSON Patch (already parsed, UpdateEeSubscription's own real
    // application/json-patch+json content type -- confirmed by reading TS29503_Nudm_EE.yaml
    // directly, NOT the RFC 7396 merge-patch AmfRegistrationStore/PpDataStore below use).
    // Returns nullopt if subscription_id doesn't exist. ADR-0535: `finish` re-confirms the patched
    // document's reportingOptions.expiry.
    std::optional<nlohmann::json> apply_patch(const std::string& subscription_id,
                                              const nlohmann::json& patch_ops,
                                              const ExpiryFinisher& finish);
    bool remove(const std::string& subscription_id);
    // ADR-0842: the subscriptions of `supi` (by SUPI, or by a GPSI resolved to it) that monitor
    // `event_type`, each with its id. A subscription whose every monitoring configuration is of
    // that type is removed from the store as it is returned: TS 23.540 5.1.8 steps 3-4, the UDM
    // "deletes the subscription to UE reachability for SMS event" once it has notified.
    std::vector<std::pair<std::string, EeSubscriptionEntry>>
    take_for_event(const std::string& supi, const std::string& event_type);
    // Drops every subscription whose confirmed expiry is not after `now`; returns how many.
    std::size_t remove_expired(Clock::time_point now);

private:
    std::mutex mutex_;
    nf_config::KeptMap<EeSubscriptionEntry> subscriptions_;
    std::uint64_t next_id_;
    sbi_core::StoreQuota quota_;
};

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #105, ADR-0082): backs Nudm_PP's Get/Update
// (`/{ueId}/pp-data`) -- one PpData document per UE, same put/get/merge_patch/remove shape as
// AmfRegistrationStore above (a singular per-UE document resource, not a collection). Update's
// own real content type is application/merge-patch+json (RFC 7396), confirmed by reading
// TS29503_Nudm_PP.yaml directly.
class PpDataStore {
public:
    explicit PpDataStore(sbi_core::StoreLimits limits, nf_config::StateMap* state = nullptr)
        : pp_data_(state), quota_(limits) {
        readmit(pp_data_, quota_);
    }
    std::optional<nlohmann::json> get(const std::string& ue_id);
    // Creates the document when absent (see stores.cpp). std::nullopt: it was absent and the store
    // is full (ADR-0535); nothing stored.
    std::optional<nlohmann::json>
    merge_patch(const std::string& ue_id, const nlohmann::json& patch, const std::string& consumer);

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> pp_data_;
    sbi_core::StoreQuota quota_;
};

} // namespace udm
