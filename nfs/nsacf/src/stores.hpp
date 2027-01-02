#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nf_config/kept_map.hpp"

// nfs/nsacf stores: the real state a Network Slice Admission Control Function has to hold to
// answer at all -- per-S-NSSAI quotas, and the identities currently counted against them.
//
// Why identities and not just a counter, which would be less code: TS 29.536's NSAC operations are
// idempotent by design. AMF re-sends an INCREASE for a UE it already registered on that slice
// (a re-registration, a restart, a retried request), and a counter would drift upward forever
// while the network looked full. NSACF is specified to maintain the set of UEs registered per
// slice, so this holds that set. The same applies to PDU sessions, keyed by (SUPI, pduSessionId)
// because one UE can hold several on one slice.
namespace nsacf {

// "sst-sd" (or "sst" when the S-NSSAI carries no SD) -- one canonical key for a slice, since
// std::map cannot key on the generated Snssai struct and the two forms must not collide.
std::string slice_key(std::int64_t sst, const std::optional<std::string>& sd);

enum class Kind { Ues, Pdus };

// What a single admission attempt did. `admitted` false means the slice is at its configured
// maximum -- the caller turns that into the real AcuFailureItem the spec defines, rather than
// this store inventing a ProblemDetails of its own.
struct AdmissionResult {
    bool slice_known = false;
    bool admitted = false;
    std::int64_t current = 0;
    std::int64_t maximum = 0;
};

class SliceAdmissionStore {
public:
    // With a StateMap the admitted UEs and sessions and the shares are there after a restart, each
    // slice's as soon as the slice has a maximum again (ADR-1111).
    explicit SliceAdmissionStore(nf_config::StateMap* state = nullptr);

    // Configured maxima for one slice. A slice with no entry is genuinely unknown to this NSACF
    // (AcuFailureReason::SLICE_NOT_FOUND), which is different from a slice whose quota is zero.
    void configure(const std::string& slice, std::int64_t max_ues, std::int64_t max_pdus);
    void set_maximum(Kind kind, const std::string& slice, std::int64_t maximum);
    // With what was admitted to it: afterwards the slice is unknown.
    void remove(const std::string& slice);

    std::optional<std::pair<std::int64_t, std::int64_t>> quotas(const std::string& slice);
    std::optional<std::int64_t> maximum(Kind kind, const std::string& slice);
    std::vector<std::string> slices();

    // INCREASE for a UE (entry: SUPI) or a PDU session (entry: SUPI and PDU session ID, since one
    // UE may hold several on one slice). Idempotent: an entry that is there is admitted again
    // without counting twice. What other NSACFs hold as a share is not available here (ADR-0914).
    AdmissionResult admit(Kind kind, const std::string& slice, const std::string& entry);
    // False when there was no such entry.
    bool release(Kind kind, const std::string& slice, const std::string& entry);
    bool holds(Kind kind, const std::string& slice, const std::string& entry);

    std::int64_t ue_count(const std::string& slice);
    std::int64_t pdu_count(const std::string& slice);

    // --- shares of the maximum, held by other NSACFs (ADR-0914) ---
    struct Share {
        Kind kind = Kind::Ues;
        std::string slice;
        std::string holder;
        std::int64_t maximum = 0;
        std::chrono::steady_clock::time_point changed;
    };
    // Raises the holder's share by up to `step`, leaves `reserve` free and stays within `limit`.
    // Returns the new share, or nullopt when nothing could be added.
    std::optional<std::int64_t> grow_share(Kind kind,
                                           const std::string& slice,
                                           const std::string& holder,
                                           std::int64_t step,
                                           std::int64_t reserve,
                                           std::optional<std::int64_t> limit = std::nullopt);
    // For a share that the holder is known to have, whether or not it still fits. With
    // `unchanged_since` only when nobody changed it after that time.
    bool set_share(Kind kind,
                   const std::string& slice,
                   const std::string& holder,
                   std::int64_t maximum,
                   std::optional<std::chrono::steady_clock::time_point> unchanged_since = {});
    std::optional<Share> share(Kind kind, const std::string& slice, const std::string& holder);
    std::vector<Share> shares();
    void drop_holder(const std::string& holder);
    // Neither in use here nor given away.
    std::int64_t available(Kind kind, const std::string& slice);

private:
    struct Given {
        std::int64_t maximum = 0;
        std::chrono::steady_clock::time_point changed;
    };
    struct Limit {
        std::int64_t maximum = 0;
        std::set<std::string> entries;
        std::unordered_map<std::string, Given> shares; // by holder

        std::int64_t available() const;
    };
    struct Slice {
        Limit ues;
        Limit pdus;

        Limit& of(Kind kind) { return kind == Kind::Ues ? ues : pdus; }
    };
    Limit* find(Kind kind, const std::string& slice);
    Slice& added(const std::string& slice);
    void keep(Kind kind, const std::string& slice, const std::string& entry);
    void keep_share(Kind kind,
                    const std::string& slice,
                    const std::string& holder,
                    std::int64_t maximum);
    void forget(Kind kind, const char* what, const std::string& slice, const std::string& name);

    std::mutex mutex_;
    std::unordered_map<std::string, Slice> slices_;
    std::unordered_map<std::string, Slice> earlier_; // slices of an earlier start, not added yet
    nf_config::StateMap* state_;
};

// One subscribed slice event, reduced to what reporting actually needs. Deliberately NOT the
// generated SACEventSubscription: this header stays free of the generated headers (as it was
// before), and the reporting loop needs canonical slice keys and a countdown, not the whole DTO.
// `raw` keeps the subscription exactly as it arrived, because GET/PUT/PATCH must return it
// faithfully.
struct SacSubscriptionRecord {
    std::string id;
    std::string notify_uri;
    std::string event_type;    // NUM_OF_REGD_UES | NUM_OF_ESTD_PDU_SESSIONS
    std::string event_trigger; // THRESHOLD | PERIODIC
    std::vector<std::pair<std::int64_t, std::optional<std::string>>> slices;
    std::optional<std::int64_t> threshold_absolute;
    std::optional<std::int64_t> threshold_percent;
    std::optional<std::int64_t> remain_reports;
    std::int64_t period_seconds = 0;
    std::optional<std::chrono::system_clock::time_point> expires_at;
    std::optional<std::string> correlation_id;
    bool active = true;
    std::string raw;
};
void to_json(nlohmann::json& j, const SacSubscriptionRecord& r);
void from_json(const nlohmann::json& j, SacSubscriptionRecord& r);

// Nnsacf_SliceEventExposure subscriptions. In-memory and process-local, matching every other
// event-exposure service this project has built; the ADR states that plainly rather than implying
// durability this does not have.
class SacSubscriptionStore {
public:
    explicit SacSubscriptionStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1)
        : subscriptions_(state), next_id_(first_id) {}

    // Returns the assigned subscriptionId.
    std::string create(SacSubscriptionRecord record);
    std::optional<std::string> get_raw(const std::string& id);
    bool replace(const std::string& id, SacSubscriptionRecord record);
    bool remove(const std::string& id);

    // A snapshot, so the reporting loop never holds the lock while doing HTTP. Expired
    // subscriptions are removed first (TS 29.536 SACEventSubscription.expiry, ADR-0898).
    std::vector<SacSubscriptionRecord> active_snapshot();

    // Counts one delivered report against maxReports. Returns the remaining count after the
    // decrement, and deactivates the subscription when it reaches zero -- TS 29.536's own
    // SACEventState.remainReports/active semantics, not a local invention.
    std::optional<std::int64_t> record_report_sent(const std::string& id);

private:
    std::mutex mutex_;
    nf_config::KeptMap<SacSubscriptionRecord> subscriptions_;
    std::uint64_t next_id_;
};

// Which slices currently have Early Admission Control active, so a notification is sent only when
// the mode really CHANGES rather than on every admission. TS 23.501 §5.15.11.1: NSACF asks the
// serving AMF to switch to EAC as a slice approaches its maximum.
class EacModeStore {
public:
    explicit EacModeStore(nf_config::StateMap* state = nullptr) : active_(state) {}

    // Returns the new mode when it changed (so the caller notifies), nullopt when unchanged.
    std::optional<bool> set_active(const std::string& slice, bool active);

    // The last eacNotificationUri a requesting NF supplied. The URI is carried per-request in
    // UeACRequestData, so NSACF can only notify a consumer that has told it where to send.
    void remember_notification_uri(const std::string& uri);
    std::optional<std::string> notification_uri();

private:
    std::mutex mutex_;
    nf_config::KeptMap<nlohmann::json> active_; // by slice: a bool; under "": the notification URI
};

} // namespace nsacf
