#pragma once

#include "sbi_core/http2_client.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "nf_config/redis_router.hpp"
#include "policy_counter.hpp"

// Private to nfs/chf.
//
// ADR-0833: the policy counters of TS 23.503 4.3.3.3 / 6.1.1.4 -- "the CHF shall maintain policy
// counter(s) to track spending for a subscription". One counter per subscriber and configured
// policyCounterId, in money, fed by the charging path every protocol shares (N40, Diameter Gy,
// CAP). Crossing a limit changes that subscriber's status, and SpendingLimitNotifier tells the
// subscribed PCFs (TS 29.594 statusNotification).
//
// A counter holds what is COMMITTED: each successful reservation adds its cost, and the end of the
// session takes back the part that was not used. So a status can change during a session, and can
// change back when the session ends having used less than it reserved. A counter with
// countsIdleSessions false gets the reservations of a session only once that reports use
// (ADR-1067).
namespace chf {

class SpendingLimitSubscriptionStore;
class PolicyCounterConfigStore;

class SpendingCounters {
public:
    SpendingCounters(nf_config::RedisRouter redis, std::vector<PolicyCounter> counters);

    bool enabled() const { return !counters_.empty(); }
    const std::vector<PolicyCounter>& counters() const { return counters_; }
    bool manages(const std::string& policy_counter_id) const;

    // Adds `amount` (negative: gives it back). True when a status changed. Each increment is one
    // atomic Valkey operation in whole micro-units, so of two concurrent ones exactly one sees the
    // limit crossed. `in_use`: the same without what sessions hold that have used nothing yet, for
    // the counters that leave it out (ADR-1067).
    bool add(const std::string& supi, double amount, double in_use);

    // std::nullopt when this counter is not one of the configured ones.
    std::optional<std::string> status(const std::string& supi,
                                      const std::string& policy_counter_id);

    void forget(const std::string& supi);

private:
    std::string key(const std::string& supi, const PolicyCounter& counter, std::time_t now) const;

    nf_config::RedisRouter redis_;
    std::vector<PolicyCounter> counters_;
};

// Sends statusNotification for subscribers whose status changed, on its own thread: a slow PCF
// must not hold up a charging answer. It reads the status when it sends, so the last notification
// always carries the latest one.
class SpendingLimitNotifier {
public:
    SpendingLimitNotifier(sbi_core::http2::TlsConfig tls,
                          SpendingLimitSubscriptionStore& subscriptions,
                          PolicyCounterConfigStore& statuses);
    ~SpendingLimitNotifier();
    SpendingLimitNotifier(const SpendingLimitNotifier&) = delete;
    SpendingLimitNotifier& operator=(const SpendingLimitNotifier&) = delete;

    void status_changed(const std::string& supi);

private:
    void run(const std::stop_token& stop);
    void notify(const std::string& supi, const std::stop_token& stop);

    static constexpr std::size_t kMaxQueued = 100000;
    static constexpr int kAttempts = 3;

    sbi_core::http2::Client client_; // used by the worker thread only
    SpendingLimitSubscriptionStore& subscriptions_;
    PolicyCounterConfigStore& statuses_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::deque<std::string> queue_;
    std::unordered_set<std::string> queued_;
    std::jthread worker_; // last: it uses everything above
};

} // namespace chf
