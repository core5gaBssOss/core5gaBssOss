#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "charging_condition.hpp"
#include "nf_config/redis_router.hpp"

// ADR-1003: facts that prices depend on, by whom they are about: a subscriber, a group, a slice
// ("slice-<sst>" or "slice-<sst>-<sd>") or "network". In Valkey, so that every CHF of a set sees
// the same.
namespace chf {

std::int64_t unix_ms();

class Facts {
public:
    explicit Facts(nf_config::RedisRouter redis) : redis_(std::move(redis)) {}

    static bool is_subject(const std::string& name);
    static bool is_fact(const std::string& name);

    // From now on, or from `since`, but never from before the last change; null: no longer known.
    // With `until` (Unix ms) it is forgotten by itself then.
    void set(const std::string& subject,
             const std::string& fact,
             const nlohmann::json& value,
             std::optional<std::int64_t> until = std::nullopt,
             std::optional<std::int64_t> since = std::nullopt);
    // Everything of the last eight days, and the value before that.
    FactHistory history(const std::string& subject, const std::string& fact) const;
    // The first of them who was ever told about.
    FactHistory history(const std::vector<std::string>& subjects, const std::string& fact) const;
    // What is known now, as {fact: value}; of two subjects the first counts.
    nlohmann::json now(const std::vector<std::string>& subjects) const;

private:
    mutable nf_config::RedisRouter redis_;
};

// Whose facts a request can depend on, from the attributes of ADR-0303.
std::vector<std::string> fact_subjects(const std::string& supi, const nlohmann::json& attributes);

} // namespace chf
