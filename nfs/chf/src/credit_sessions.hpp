#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <stop_token>
#include <string>
#include <vector>

#include "cdr.hpp"
#include "nf_config/redis_router.hpp"
#include "rating_decision_store.hpp"
#include "rating_evidence.hpp"
#include "stores.hpp"
#include "usage_settlement.hpp"

namespace chf {

// ADR-0955: the supervision of the Diameter (Gy, Ro) and CAP sessions, RFC 8506 clause 7 table 6:
// "Session supervision timer Tcc expired: Release reserved units". A client that gave up, or whose
// connection or CHF went away, never ends its session. The deadlines are in Valkey, so any CHF
// closes the sessions of one that died.
class CreditSessions {
public:
    struct Session {
        std::string node; // nf_consumer_node_functionality of its CDRs
        std::string charging_information_type;
        nlohmann::json attributes = nlohmann::json::object();
        std::int64_t sequence = 0; // of its last request
    };

    // `validity`: how long units are valid at most (Validity-Time); 0 = no supervision.
    CreditSessions(nf_config::RedisRouter redis, std::chrono::seconds validity)
        : redis_(redis), usage_(std::move(redis)), validity_(validity) {}

    std::chrono::seconds validity() const { return validity_; }
    // What each request reported, kept with or without supervision.
    UsageIntervalLedger& usage() { return usage_; }
    // RFC 8506 clause 13: twice the Validity-Time. CAP has none: twice its charging period, when
    // that is longer.
    std::chrono::seconds deadline(std::int64_t valid_seconds) const;

    void open(const std::string& ref, const Session& session);
    // A request of the session came, or was answered with a grant. False: the session was closed.
    bool refresh(const std::string& ref, std::int64_t sequence, std::int64_t valid_seconds = 0);
    // Only one caller gets true and closes the session. One that dies in between is followed by
    // another after a minute. `expired_only`: not when a request came meanwhile.
    bool claim(const std::string& ref, bool expired_only);
    void closed(const std::string& ref);

    std::vector<std::string> expired(int limit);
    Session get(const std::string& ref);

private:
    nf_config::RedisRouter redis_;
    UsageIntervalLedger usage_;
    std::chrono::seconds validity_;
};

// Ends a session: debits what `parts` (settlement_parts) cost, gives the rest back, writes the
// final CDRs (`last` has all but the shares) and only then forgets the session, so that it can be
// done again after a crash. Returns the debit.
double settle_credit_session(sbi_core::http2::Client& balance_client,
                             ChargingDataStore& sessions,
                             CdrWriter& cdr_writer,
                             RatingDecisionStore& decisions,
                             const std::vector<SettlementInputs>& parts,
                             const UsedUnits& used,
                             const std::string& description,
                             CdrRecord last);

// Closes the sessions whose time is over, on the usage they reported; returns how many.
std::size_t close_expired_sessions(CreditSessions& credit_sessions,
                                   sbi_core::http2::Client& balance_client,
                                   ChargingDataStore& sessions,
                                   CdrWriter& cdr_writer,
                                   RatingDecisionStore& decisions,
                                   const std::stop_token& stop);

} // namespace chf
