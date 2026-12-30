#pragma once

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nf_config/state_map.hpp"

// Private to nfs/nrf -- not shared with any other NF, per CLAUDE.md's "no NF includes another NF's
// private headers" rule. In-memory storage is a deliberate lab simplification (no persistence
// across restarts); see docs/DECISIONS.md for the ADR this NF's implementation supports.

namespace nrf {

// Backs RegisterNFInstance/GetNFInstance/UpdateNFInstance/DeregisterNFInstance/GetNFInstances/
// SearchNFInstances (TS29510_Nnrf_NFManagement.yaml, TS29510_Nnrf_NFDiscovery.yaml).
class NfRegistry {
public:
    // With a StateMap the profiles survive a restart (ADR-0873). An NF that is gone meanwhile is
    // found by its missing heart-beat, counted from the restart.
    explicit NfRegistry(nf_config::StateMap* state = nullptr);

    // Returns the profile this one replaced (200), nullopt for a new registration (201).
    std::optional<nlohmann::json> put(const std::string& nf_instance_id, nlohmann::json profile);

    std::optional<nlohmann::json> get(const std::string& nf_instance_id);

    // NFUpdate partial update / heart-beat (TS 29.510 5.2.2.3.1B, 5.2.2.3.2; ADR-0574). Under one
    // lock: looks the profile up, passes a copy to `edit`, and stores what `edit` returns, so an
    // If-Match check, the patch and its validation see no concurrent PUT. std::nullopt: no such
    // instance. An unexpected value from `edit` (the response to send) leaves the profile as it
    // was. On success the stored (possibly unchanged) profile is returned and the heart-beat
    // refreshed.
    using ProfileEdit = std::function<tl::expected<nlohmann::json, sbi_core::http2::Response>(
        const nlohmann::json& current)>;
    std::optional<tl::expected<nlohmann::json, sbi_core::http2::Response>>
    update(const std::string& nf_instance_id, const ProfileEdit& edit);

    // Returns the removed profile, nullopt when there was none.
    std::optional<nlohmann::json> remove(const std::string& nf_instance_id);

    std::vector<nlohmann::json> list_all();

    // Simplification: filters only on nfType (target-nf-type), which is the one mandatory
    // discriminating query parameter SearchNFInstances actually needs for a single-NRF lab to be
    // useful. Other SearchNFInstances query parameters (service-names, snssais, dnn, ...) are
    // real per TS29510_Nnrf_NFDiscovery.yaml but not implemented -- disclosed gap, not silently
    // dropped; see docs/DECISIONS.md.
    std::vector<nlohmann::json> search_by_type(const std::string& target_nf_type);

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #102, ADR-0079): records "now" as this
    // NF instance's most recent heartbeat, for sweep_expired's own use. Called on both initial
    // registration (put, below) and every later PATCH heartbeat.
    void touch_heartbeat(const std::string& nf_instance_id);

    // Real heartbeat-expiry sweep (open5GS's own real per-NF `t_no_heartbeat` mechanism,
    // src/nrf/nf-sm.c -- this project's own equivalent, not a byte-for-byte port). Removes and
    // returns the profile, by nfInstanceId, of every NF whose OWN profile declares a heartBeatTimer
    // and whose last heartbeat is older than heartBeatTimer + margin -- an NF that never specified
    // heartBeatTimer is never swept (nothing in the spec to expire it against, not invented).
    // Atomic with the check (single lock), so a heartbeat racing the sweep can't be lost.
    std::vector<std::pair<std::string, nlohmann::json>> sweep_expired(std::chrono::seconds margin);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, nlohmann::json> profiles_;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> last_heartbeat_;
    nf_config::StateMap* state_;
};

// Backs CreateSubscription/UpdateSubscription/RemoveSubscription
// (TS29510_Nnrf_NFManagement.yaml's SubscriptionData).
class SubscriptionRegistry {
public:
    // As NfRegistry. `first_id` is above every ID of an earlier start.
    explicit SubscriptionRegistry(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1);

    // Assigns and returns a subscriptionId, stores subscription_data with that id filled in.
    // `api_root` is the one the subscriber reached this NRF at: nfInstanceUri in its notifications
    // starts with it.
    nlohmann::json create(nlohmann::json subscription_data, std::string api_root = {});

    // UpdateSubscription (TS 29.510 5.2.2.5.6): the one attribute it may change. False: no such
    // subscription. The suggested value is kept as sent; the NRF assigns none of its own
    // (ADR-0574).
    bool set_validity_time(const std::string& subscription_id, const std::string& validity_time);

    bool remove(const std::string& subscription_id);

    // Its SubscriptionData.
    std::optional<nlohmann::json> get(const std::string& subscription_id);

    struct Subscriber {
        nlohmann::json data; // SubscriptionData
        std::string api_root;
    };

    // Every subscription still valid at `now`. One whose validityTime has passed is removed
    // (TS 29.510 6.1.6.2.16). Who gets which event: profile_filter.hpp.
    std::vector<Subscriber> active(std::time_t now);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, Subscriber> subscriptions_;
    std::uint64_t next_id_;
    nf_config::StateMap* state_;

    void save(const std::string& id, const Subscriber& subscriber);
};

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md's Tier-B NRF audit, ADR-0193's own follow-up).
// Backs RetrieveStoredSearch/RetrieveCompleteSearch (TS29510_Nnrf_NFDiscovery.yaml) -- caches the
// real `nfInstances` array SearchNFInstances already computed for a given searchId, so a later
// `GET /searches/{searchId}` can re-fetch it without re-running the query. Real, disclosed: this
// project's own SearchNFInstances has no partial-vs-complete-profile distinction (no field
// filtering is implemented), so "stored" and "complete" results are the same real data -- see
// docs/DECISIONS.md. In-memory only. A result is kept as
// long as it is valid (`validityPeriod`); of more than `most`, the oldest go first.
inline constexpr std::chrono::seconds kSearchValidity{60};

class StoredSearchStore {
public:
    using Clock = std::chrono::steady_clock;
    explicit StoredSearchStore(std::size_t most = 10000) : most_(most) {}

    // Assigns and returns a new searchId for this real nfInstances result.
    std::string put(nlohmann::json nf_instances, Clock::time_point now = Clock::now());

    std::optional<nlohmann::json> get(const std::string& search_id,
                                      Clock::time_point now = Clock::now());
    std::size_t size();

private:
    std::mutex mutex_;
    void forget(Clock::time_point now);

    struct Result {
        nlohmann::json nf_instances;
        Clock::time_point until;
    };
    const std::size_t most_;
    std::map<std::uint64_t, Result> results_; // by number: the oldest first
    std::uint64_t next_id_ = 1;
};

} // namespace nrf
