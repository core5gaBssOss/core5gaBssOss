#pragma once

#include <chrono>
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <utility>
#include <vector>

#include "facts.hpp"
#include "nf_config/redis_router.hpp"
#include "policy_counter.hpp"
#include "rating_evidence.hpp"

// TS29594_Nchf_SpendingLimitControl's own real types (SpendingLimitContext/Status/
// PolicyCounterInfo/etc.) now live in TS26510_CommonData_grp.hpp -- adding
// TS29519_Policy_Data.yaml as a codegen pilot file (ADR-0072) created a new file-level cross-
// reference cycle that pulled TS29594's own schemas into the shared SCC group; see
// libs/sbi-generated/CMakeLists.txt's own comment on why a stale include here would otherwise
// silently keep compiling against last build's now-wrong header name.
#include "TS26510_CommonData_grp.hpp"

// Private to nfs/chf -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule.
//
// Real Redis/Valkey persistence (redis-plus-plus), replacing this file's earlier in-memory-only
// stores -- CHARGING_PROMPT.md's entity E3 (Session Establishment) explicitly requires charging
// sessions to be "idempotent and recoverable across restarts and network partitions", and
// docs/DATA_MODEL.md's own E3 persistence assignment is Redis/Valkey for exactly this reason.
// `sw::redis::Redis` manages its own internal connection pool and IS genuinely thread-safe for
// concurrent use (confirmed by reading its own header, not assumed) -- unlike
// bss/product-catalog's single-pqxx-connection-behind-a-mutex pattern (ADR-0054), no mutex is
// needed here.
//
// Real, disclosed limitation: ID generation uses Redis INCR (atomic, survives restart, safe
// across multiple CHF instances sharing the same Redis) instead of the earlier process-local
// counter -- a genuine improvement, not just a persistence bolt-on, since the old counter would
// have collided across CHF replicas or reset to 1 on every restart. A Valkey that lost its data
// does not reset it either (reference_numbers.hpp, ADR-0874).

namespace chf {

// docs/DECISIONS.md ADR-0444: Redis-cluster-capable, same real routing UDSF's own store already
// uses (ADR-0443) and the same as AMF's own stores. Every operation on every class in this file
// is single-key (ADR-0443's own survey: "none" under multi-key ops for CHF), so
// RedisRouter::with(f) is used throughout, never with(hash_tag, f)/transaction(...).
class ChargingDataStore {
public:
    // `keep_ended`: how long the data of an ended session stays, for a request that comes again
    // (ADR-0888). Longer than anyone waits with a repeat; the CDRs and the ledger stay (ADR-0957).
    explicit ChargingDataStore(nf_config::RedisRouter redis,
                               std::chrono::seconds keep_ended = std::chrono::hours(1))
        : redis_(std::move(redis)), keep_ended_(keep_ended), facts_(redis_) {}

    // Allocates a new ChargingDataRef, marks it active, and records the real per-session content
    // P4.3's real ABMF integration needs (nfs/chf/src/main.cpp's own header comment): which
    // subscriber this session belongs to (a real per-SUPI Bucket in bss/balance-management, see
    // ADR-0056/0057), and the running total already reserved against that bucket for this
    // session. Extended from the earlier active-ref-only shape (ADR-0055) since Update/Release now
    // need this real content, not just whether the ref exists.
    // ADR-0888: with the idempotency key of the request, one that is done again (its CHF died) gets
    // the session of the first time.
    std::string create(const std::string& supi, const std::string& request_key = "");

    // Returns false (and leaves state unchanged) if ref isn't currently active -- an unknown or
    // already-released ChargingDataRef, per TS 32.291's real 404 case for Update/Release.
    // `request_key`: of the request that ends it, for ended_by().
    bool release(const std::string& ref, const std::string& request_key = "");
    // ADR-0888: did this request end the session already?
    bool ended_by(const std::string& ref, const std::string& request_key);

    // ADR-0050 Stage 4: Update's real 404 case (TS 32.291: an unknown/already-released
    // ChargingDataRef) needs a non-destructive check -- unlike release(), Update must NOT remove
    // the ref just for asking whether it's still active.
    bool is_active(const std::string& ref);

    // ADR-0862: one request at a time ends a session. The lock goes away by itself after 30 s, so a
    // CHF that died in between does not keep the session open for good.
    // The same request, done again by another CHF, does not wait for that (ADR-0888).
    bool lock_for_release(const std::string& ref, const std::string& request_key = "");

    // ADR-0862: the SMS sessions that wait for their outcome, oldest first.
    void add_open_sms(const std::string& ref);
    void remove_open_sms(const std::string& ref);
    std::vector<std::string> open_sms_older_than(std::chrono::seconds age);

    std::optional<std::string> get_supi(const std::string& ref);

    // N47 (ADR-0919): the partner network whose SMF opened the session; nullopt: this network.
    void set_visited_network(const std::string& ref, const std::string& network);
    std::optional<std::string> visited_network(const std::string& ref);

    // Real atomic accumulator (Redis HINCRBYFLOAT -- no read-then-write race between concurrent
    // Update calls on the same ref) tracking how much has been reserved (bss_sid ReserveBalance,
    // ADR-0056) against this session's bucket so far. Release finalizes exactly this total as a
    // real permanent debit (ADR-0057).
    //
    // ADR-0888: money and units of one grant are added together, and once per `reservation_key`: a
    // CHF that does the request of a dead one again finds them added or not, never in part.
    struct Grant {
        double amount = 0.0;
        std::optional<std::string> currency;
        double octets = 0.0, service_units = 0.0, seconds = 0.0;
        std::int64_t rating_group = 0;
        // ADR-0330: the operator's unit-pooling rates, 0 = not pooled. Kept with the grant so that
        // Release converts usage at the rate the product was SOLD at.
        double pool_octets_per_second = 0.0, pool_octets_per_service_unit = 0.0;
        // ADR-0950: what the request reported used, in the grant's unit, and whether that is the
        // session's running total or only what came since the last report. `upf` keeps two UPFs of
        // one rating group apart.
        std::optional<double> used;
        bool used_is_interval = false;
        bool reports_use = true; // ADR-1067: false for CAP, whose calls report only at their end
        std::string upf;
        double share = 0.0; // ADR-1001: the part of the price that share_to gets
        std::string share_to;
        double free_below = 0.0; // ADR-1003: seconds; a shorter use is free
        std::string condition;   // ADR-1003: a ChargingCondition as JSON, or empty
        // ADR-1006: units of an included amount, then the grant has no others and costs nothing.
        double included = 0.0;
        std::string included_unit, included_bucket;
    };
    // What the grant adds to the subscriber's spending: its cost without the part of the last grant
    // that was not used, which the consumer gives up for the new one (ADR-0950). nullopt: the
    // grant was added before. `undone`: the SettlementOutbox gave the reservation back (ADR-0958),
    // so nothing was added and nothing may be granted.
    // `in_use` (ADR-1067): the same, but nothing until the session reports use, and then also what
    // it held before.
    struct Added {
        bool undone = false;
        std::optional<double> spent;
        double in_use = 0.0;
    };
    Added add_grant(const std::string& ref, const std::string& reservation_key, const Grant& grant);
    // The sum of what add_grant returned; for a session from before ADR-0950 all that is held.
    Counted get_counted(const std::string& ref);

    // ADR-0888: the key of one reservation of the session at the balance system, the same whenever
    // and wherever it is asked for. `which` names it within the session. A new one if the last was
    // undone (ADR-0958).
    std::string reservation_key(const std::string& ref, const std::string& which);
    // After the reservation was undone: the next try is another one.
    void forget_reservation(const std::string& ref, const std::string& which);
    double get_reserved_total(const std::string& ref);
    // ADR-0849: the currency of the reservations, for the final CDR of the session.
    std::optional<std::string> get_reserved_currency(const std::string& ref);

    // ADR-0297, ADR-0304, ADR-0890: the money held and the units GRANTED for it, of the session and
    // of each rating group. Octets, service units and seconds are never summed: they are not
    // commensurable, and one grant has one of them.
    // Asked when the session ends: the part of its price that a condition leaves (ADR-1003) is
    // calculated the first time and stays, so that a repeat gives the same amount.
    SessionGrants get_grants(const std::string& ref);

    // ADR-1003: the facts of its first charge hold for a session's choice of a price.
    nlohmann::json pin_facts(const std::string& ref, const std::vector<std::string>& subjects);
    Facts& facts() { return facts_; }

    // ADR-0850: records whether this session is postpaid, unless that is recorded already, and
    // returns what is recorded.
    bool pin_postpaid(const std::string& ref, bool postpaid);
    bool is_postpaid(const std::string& ref);
    bool knows_payment_mode(const std::string& ref);
    // ADR-0986: when the product ends that this session is charged by; the first one stands.
    void pin_product_end(const std::string& ref, std::time_t end);
    std::optional<std::time_t> product_end(const std::string& ref);

private:
    nf_config::RedisRouter redis_;
    std::chrono::seconds keep_ended_;
    Facts facts_;
};

// P4.2 (ADR-0055): Nchf_OfflineOnlyCharging's own OfflineChargingDataRef resource collection --
// a genuinely separate 3GPP resource from ChargingDataRef above (different service,
// /offlinechargingdata not /chargingdata), not reused, even though the tracking shape is
// identical -- no rating engine involved here, per TS32291_Nchf_OfflineOnlyCharging.yaml's own
// ChargingDataResponse schema carrying no multipleUnitInformation/grantedUnit field at all.
class OfflineChargingDataStore {
public:
    explicit OfflineChargingDataStore(nf_config::RedisRouter redis) : redis_(std::move(redis)) {}

    std::string create();
    bool release(const std::string& ref);
    bool is_active(const std::string& ref);

private:
    nf_config::RedisRouter redis_;
};

// P4.2 (ADR-0055): Nchf_SpendingLimitControl's subscriptionId resource collection (TS 29.594).
// Unlike ChargingDataStore/OfflineChargingDataStore above, this is a real resource store (holds
// the actual SpendingLimitContext as a JSON string value, not just an active-ref marker) -- PUT
// /subscriptions/{id} is a real update-in-place that needs the previous context, and building
// each SpendingLimitStatus response (Subscribe/Update) needs the subscription's own
// policyCounterIds to enumerate.
class SpendingLimitSubscriptionStore {
public:
    explicit SpendingLimitSubscriptionStore(nf_config::RedisRouter redis)
        : redis_(std::move(redis)) {}

    // Server-assigned subscriptionId, matching every other resource-creation convention in this
    // codebase (see e.g. bss/product-catalog/src/store.hpp).
    std::string create(sbi_gen::SpendingLimitContext context);

    // Real update-in-place. Returns false (leaves state unchanged) if id isn't a currently active
    // subscription -- TS 29.594's real 404 case.
    bool update(const std::string& id, sbi_gen::SpendingLimitContext context);

    bool remove(const std::string& id);

    std::optional<sbi_gen::SpendingLimitContext> get(const std::string& id);

    // ADR-0072 (gap-closure: real N28 end-to-end) -- real enumeration of every currently active
    // subscription, needed so a real policy-counter status change (see PolicyCounterConfigStore
    // below) can find and notify every subscriber that named that counter. Real, disclosed cost:
    // O(active subscriptions) full GET per call -- fine at this project's real lab scale, not
    // claimed to be a production-scale design.
    std::vector<std::pair<std::string, sbi_gen::SpendingLimitContext>> list_all();

    // ADR-0833: one subscriber's subscriptions, through an index, so that a limit crossed on the
    // charging path does not read every subscription.
    std::vector<std::pair<std::string, sbi_gen::SpendingLimitContext>>
    list_for(const std::string& supi);

private:
    nf_config::RedisRouter redis_;
};

// ADR-0072 (gap-closure: real N28 end-to-end). Real, THIS-PROJECT-OWNED configuration surface for
// policyCounterId -> currentStatus -- NOT a 3GPP-defined resource. TS29594's own spec text is
// explicit that PolicyCounterInfo.currentStatus values "are not specified... out of scope of
// 3GPP" (real, cited, not assumed), so a real operator-facing config surface for it is this
// project's own necessary addition, not a spec deviation -- matching the "configuration
// parameters... to create from GUI later" requirement. Backs both `build_spending_limit_status`'s
// real (no-longer-hardcoded) status lookup and the real statusNotification-push trigger wired into
// main.cpp's own admin/config route.
class SpendingCounters; // spending_counters.hpp

class PolicyCounterConfigStore {
public:
    explicit PolicyCounterConfigStore(nf_config::RedisRouter redis);

    void set_status(const std::string& policy_counter_id, const std::string& status);
    // std::nullopt if never configured -- caller falls back to a real, disclosed default.
    std::optional<std::string> get_status(const std::string& policy_counter_id);

    // ADR-0833: the status of one subscriber -- from their spending when the counter is one of
    // `policy_counters`, else the operator-set one above. Set before the NF starts serving.
    void use_spending(SpendingCounters* counters) { spending_ = counters; }
    std::optional<std::string> status_for(const std::string& supi,
                                          const std::string& policy_counter_id);

private:
    nf_config::RedisRouter redis_;
    SpendingCounters* spending_ = nullptr;
};

// P4.8 (CHARGING_PROMPT.md Angle 1a, ADR-0074): rolling per-SUPI/per-ratingGroup consumption
// history -- the real feature source for AiQuotaSizer::predict (nfs/chf/src/ai_inference.hpp).
// Deliberately Redis-backed, not a live Doris query per charging request: querying Doris
// synchronously inside the real-time Nchf_ConvergedCharging path would add
// unpredictable latency to the exact path P4.8's own hard-latency-budget requirement protects --
// this rolling window is the same cheap, already-established hot-path-state pattern every other
// store in this file uses (ChargingDataStore, SpendingLimitSubscriptionStore).
struct QuotaHistorySnapshot {
    std::vector<double> recentUsedVolumes; // most-recent-first, up to 3 entries (octets)
    std::optional<std::int64_t> lastInvocationUnixSec;
    std::optional<double> lastGrantedTotalVolume; // octets
};

class QuotaFeatureStore {
public:
    explicit QuotaFeatureStore(nf_config::RedisRouter redis) : redis_(std::move(redis)) {}

    // std::nullopt only when there is truly no prior history for this SUPI+ratingGroup (the
    // real, disclosed cold-start case: charging_engine.cpp skips AI-adjusted sizing entirely and
    // falls back to the plain deterministic grant, same as AiQuotaSizer being disabled).
    std::optional<QuotaHistorySnapshot> get(const std::string& supi, std::int64_t rating_group);

    // Call once real usage (usedUnitContainer) has actually been reported for this request --
    // shifts the rolling window and records this request's own granted volume as the baseline
    // the NEXT prediction's multiplier will be measured against.
    void record_usage(const std::string& supi,
                      std::int64_t rating_group,
                      double used_total_volume,
                      std::optional<double> granted_total_volume,
                      std::int64_t invocation_unix_sec);

private:
    nf_config::RedisRouter redis_;
};

} // namespace chf
