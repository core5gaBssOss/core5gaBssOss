#pragma once

// Charging of multicast and broadcast sessions, TS 32.279 V19.0.0 5.2.2: the provider of the
// content pays for the data that was sent, counted once however many base stations got it. One
// charging session of Nchf_ConvergedCharging per MBS session: Initial when it starts, Update when
// its grant is nearly used, Termination at its end (ADR-1097).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "nf_config/state_map.hpp"
#include "sessions.hpp"

namespace mbsmf {

class SessionCharging {
public:
    struct Settings {
        bool enabled = false;
        std::string chf_base_url;
        std::int64_t rating_group = 0;
        std::string default_payer;         // of a session without afAppId; empty: not charged
        bool serve_without_answer = false; // the CHF says nothing to an Initial
        int ask_at_percent = 80;           // of what was granted
    };
    using Ask = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& url, const std::string& body, const std::string& idempotency_key)>;
    // What was sent until now of the session, UserPlane::sent().
    using Sent = std::function<std::optional<std::uint64_t>(const std::string& ref)>;
    // The provider has no credit any more.
    using Stop = std::function<void(const std::string& ref)>;

    // Throws when `kept` cannot be read.
    SessionCharging(nf_config::StateMap& kept,
                    Settings settings,
                    std::string instance_id,
                    Ask ask,
                    Sent sent,
                    Stop stop);

    void set(Settings settings);

    // Before the new session `ref` is answered. A refusal: it must not start.
    std::optional<Refusal> open(const std::string& ref, const nlohmann::json& kept, Time now);
    // The data of `ref` is over.
    void ended(const std::string& ref, std::uint64_t octets);
    void step(const std::map<std::string, nlohmann::json>& sessions, Time now);

private:
    enum class Answer { Granted, No_credit, Refused, None };

    Settings settings() const;
    void keep(const std::string& ref, const nlohmann::json& record);
    void forget(const std::string& ref);
    // Sends the request that the record waits with, and takes its answer into the record.
    Answer exchange(const std::string& ref, nlohmann::json& record);
    void report(
        const std::string& ref, nlohmann::json& record, std::uint64_t octets, bool last, Time now);
    nlohmann::json request(const nlohmann::json& record, Time now) const;
    bool starts_now(const nlohmann::json& kept, Time now) const;

    nf_config::StateMap& kept_;
    const std::string instance_id_;
    const Ask ask_;
    const Sent sent_;
    const Stop stop_;
    std::mutex working_; // open() and step()
    mutable std::mutex mutex_;
    Settings settings_;
    std::map<std::string, nlohmann::json> records_;
};

} // namespace mbsmf
