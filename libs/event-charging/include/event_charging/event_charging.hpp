#pragma once

// Charging of one event at a time, Nchf_ConvergedCharging towards the CHF, for the NFs whose
// service is over in a moment: an SMS (ADR-0848), a multimedia message (ADR-0926).
//
//   ECUR  Charging Data Request [Initial] before the service is given, [Termination] with its
//         outcome: what was not delivered costs nothing.
//   IEC   Charging Data Request [Event] before the service is given: charged whatever becomes of
//         it.
//   PEC   Charging Data Request [Event] with the outcome: never refused.
//
// ADR-0862, what happens when the CHF or the NF fails:
//   - An outcome is repeated until the CHF takes it, with the same idempotency key.
//   - An Initial whose answer was lost is repeated with its key; the CHF answers as the first time,
//     and the session is ended with the event's `unknown` outcome: the user was told that it
//     failed.
//   - With `spool_dir` all of this is on disk first and a restarted NF goes on with it. An event
//     whose outcome the NF did not live to see is ended the same way, so it is not charged.
//   - IEC: a lost answer may have been charged. There is no refund.
//
// Simplification, disclosed: the CHF is the configured one ("locally provisioned"), not one chosen
// by charging characteristics.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

namespace event_charging {

enum class Mode { Ecur, Iec, Pec };
std::optional<Mode> parse_mode(std::string_view value);

// Who asks, in every request: nfConsumerIdentification.
struct Consumer {
    std::string node_functionality; // NodeFunctionality of TS32291_Nchf_ConvergedCharging.yaml
    std::string instance_id;
    nlohmann::json plmn_id; // null: left out
};

struct Policy {
    std::string log_name; // "smsf"
    std::string what;     // "SMS", in the log
    std::string chf_base_url;
    // The CHF gave no verdict (no answer, 5xx, ...): true gives the service uncharged.
    bool continue_on_chf_failure = false;
    std::chrono::milliseconds timeout{3000};
    // After report_attempts, retry_interval apart, the outcome is repeated every retry_later.
    std::size_t report_attempts = 5;
    std::chrono::milliseconds retry_interval{2000};
    std::chrono::milliseconds retry_later{30000};
    std::string spool_dir; // empty: in memory only
    std::size_t workers = 2;
    std::size_t max_queued = 1000; // in memory; past that an outcome waits in spool_dir only
};

// The parts of the Charging Data Requests of one event that are its service's own, e.g.
// {"sMSChargingInformation": {...}}.
struct Event {
    Mode mode = Mode::Ecur;
    std::string subscriber; // SUPI
    nlohmann::json asked;   // before the service is given
    nlohmann::json unknown; // ECUR: the outcome is not known, so nothing was delivered
    // The idempotency key of the first request, so that a service asked for twice is charged once.
    // "": a new one.
    std::string key;
};

enum class Refusal { NotCovered, ChfFailure };

// What the outcome report of an event needs. Empty (nothing to report) by default.
struct Ticket {
    std::optional<Mode> mode;
    std::string subscriber;
    std::string resource; // ECUR: the charging data resource; empty for PEC
    std::string id;       // ECUR: of its spool entry
    std::string release_key;
};

class Client {
public:
    // Throws when spool_dir cannot be used.
    Client(Policy policy, Consumer consumer, sbi_core::http2::TlsConfig tls);
    // Sends what is queued and was not tried yet, one attempt each, then stops.
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // Before the service is given. Blocks for at most the policy's timeout. PEC: asks nobody.
    tl::expected<Ticket, Refusal> authorize(const Event& event);
    // Once the outcome is known; never blocks on the CHF.
    void report(const Ticket& ticket, const nlohmann::json& outcome);

private:
    // One event the CHF has to hear about, as it is in the spool.
    struct Entry {
        enum class State {
            Asking,  // the Initial was sent and not answered
            Held,    // the CHF holds the money; the service is being given
            Outcome, // the outcome is known and has to be sent
        };
        std::string id;
        State state = State::Outcome;
        std::string url;
        std::string body;
        std::string idempotency_key;
        std::string subscriber;
        // Asking and Held: how to end the session when the outcome is not known.
        std::string release_body;
        std::string release_key;
        std::size_t attempts = 0; // not in the spool
    };
    using Clock = std::chrono::steady_clock;
    std::string request_body(Mode mode,
                             const std::string& subscriber,
                             std::uint32_t sequence,
                             const nlohmann::json& service) const;
    tl::expected<sbi_core::http2::ClientResponse, std::string>
    post(const std::string& url, const std::string& body, const std::string& idempotency_key);
    // True when nothing is left to do for it.
    bool send(Entry& entry);
    void enqueue(Entry entry, std::chrono::milliseconds delay);
    void run();

    void save(const Entry& entry);
    void drop(const std::string& id);
    void load_spool_locked();

    Policy policy_;
    Consumer consumer_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::multimap<Clock::time_point, Entry> queue_;
    std::set<std::string> known_; // in the queue, being sent, or an event on its way
    bool more_in_spool_ = false;  // entries that did not fit in the queue
    bool stopping_ = false;
    int spool_lock_ = -1;
    std::vector<std::thread> workers_;
};

} // namespace event_charging
