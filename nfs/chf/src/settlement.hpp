#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nf_config/redis_router.hpp"
#include "policy_counter.hpp"

namespace chf {

// What a finished session does to the balance: everything held goes back, what was used is debited.
struct Share {
    std::string person; // the name of a balance, or "msisdn-..."
    double amount = 0.0;
};

struct Settlement {
    std::string charging_data_ref;
    std::string supi;
    double reserved = 0.0;
    double debit = 0.0;
    std::string description;
    // The same for every attempt of one session, so the balance moves money once. Not derived from
    // the ChargingDataRef: those start again at 1 with an empty Valkey.
    std::string key;
    // Set: not a session's end but the undoing of one reservation (`reserved`, in this bucket)
    // whose answer was lost, so nobody knows whether the balance holds it.
    std::string undo_in_bucket;
    std::string unit;
    // ADR-1001: who gets a part of the debit, and how much.
    std::vector<Share> shares = {};
    // ADR-0950: what the subscriber's spending counters had for the session. nullopt: `reserved`.
    std::optional<Counted> counted = std::nullopt;
    // ADR-1006: units of an included amount instead of money: which part of the session this is,
    // and the balance of that amount. `up_to`: the reservation took no more than was left.
    std::string part = {};
    std::string bucket = {};
    bool up_to = false;
};

// ADR-0862: a settlement is written to Valkey before it is tried and removed once the balance has
// it, so a balance system that does not answer, or a CHF that dies, leaves no money held. Every CHF
// on the same Valkey repeats what is left; the balance recognises a repetition by the key.
class SettlementOutbox {
public:
    // False: not answered, try again. Called from settle() and from the outbox's thread.
    using Send = std::function<bool(const Settlement&)>;
    SettlementOutbox(nf_config::RedisRouter redis,
                     Send send,
                     std::chrono::milliseconds retry_interval,
                     std::chrono::milliseconds repeat_window);
    ~SettlementOutbox();
    SettlementOutbox(const SettlementOutbox&) = delete;
    SettlementOutbox& operator=(const SettlementOutbox&) = delete;

    // `send`: how to try it now, with the caller's own connection. Throws when Valkey does not take
    // the settlement: then nothing is settled and the caller must not end the session.
    void settle(Settlement settlement, const Send& send);
    // Keeps the undoing of a reservation for the outbox's thread; `key` is the reservation's.
    // ADR-0958: written before the balance is asked, so that a CHF or a Valkey that goes away in
    // between leaves no money held. The thread undoes it only if the session does not count it, and
    // not `before`: until then the request may come again and count it (ADR-0888).
    void undo(const Settlement& settlement,
              std::chrono::milliseconds before = std::chrono::milliseconds(0));
    // How long a request whose CHF died may come again and find its reservation.
    [[nodiscard]] std::chrono::milliseconds repeat_window() const { return repeat_window_; }
    // The session counts the reservation, or the balance refused it. Does not throw: what stays
    // here is dropped by the thread.
    void forget_undo(const std::string& reservation_key) noexcept;

private:
    void write(const std::string& field,
               const Settlement& settlement,
               std::chrono::milliseconds before = std::chrono::milliseconds(0));
    std::string key_of(const std::string& charging_data_ref);
    // From then on the session cannot count the reservation. False: it counts it already.
    bool claim_undo(const Settlement& settlement);
    void run();
    void retry_open();

    nf_config::RedisRouter redis_;
    Send send_;
    std::chrono::milliseconds interval_;
    std::chrono::milliseconds repeat_window_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping_ = false;
    std::thread thread_;
};

} // namespace chf
