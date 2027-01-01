#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <vector>

// Private to nfs/chf. ADR-0833: a policy counter as the operator configures it, and what status a
// given spending has. Pure logic; spending_counters.hpp keeps the spending.
namespace chf {

struct SpendingLimit {
    std::int64_t spend_micro = 0; // reached when the counter is at or above it
    std::string status;
};

struct PolicyCounter {
    std::string id;
    std::string base_status;           // below the first limit
    bool monthly = false;              // restarts each calendar month (UTC); otherwise never
    std::vector<SpendingLimit> limits; // ascending
    // ADR-1067: false: what a session holds counts only from its first reported use on.
    bool counts_idle_sessions = true;

    const std::string& status_at(std::int64_t spent_micro) const;
};

// What the counters have for one session (ADR-0950); `idle` of it waits for its first reported use
// and is not in the counters that leave idle sessions out (ADR-1067).
struct Counted {
    double all = 0.0;
    double idle = 0.0;
    double in_use() const { return all - idle; }
};

// config/chf.json `policy_counters`. An unusable entry is an error, not something to skip: an
// operator who configured a limit must not run without it. std::nullopt with `error` set.
std::optional<std::vector<PolicyCounter>> parse_policy_counters(const nlohmann::json& config,
                                                                std::string& error);

std::int64_t to_micro(double amount);

// "" for a counter that never restarts, "2026-12" for a monthly one.
std::string counter_period(const PolicyCounter& counter, std::time_t now);

// When that period ends; std::nullopt for a counter that never restarts.
std::optional<std::time_t> counter_period_end(const PolicyCounter& counter, std::time_t now);

} // namespace chf
