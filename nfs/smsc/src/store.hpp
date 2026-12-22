#pragma once

// The SC's store-and-forward queue in its own PostgreSQL (ADR-0844; the user chose PostgreSQL,
// 2026-12-22): a message taken from the UE is committed here before the SC's RP-ACK goes back,
// so an accepted message survives an SMSC restart. Several SMSC replicas may share one database:
// a message is claimed with a lease (FOR UPDATE SKIP LOCKED), and a lease that runs out (the
// claiming process died) makes it claimable again.
//
// Order per recipient: a recipient's messages are delivered one at a time, oldest first -- a
// message is not claimed while an older one for the same recipient is waiting or in flight.

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include "nf_config/pg_pool.hpp"
#include "sc.hpp"

namespace smsc {

struct ClaimedMessage {
    std::int64_t id = 0;
    std::string originator_gpsi;
    std::string recipient_gpsi;
    Bytes deliver_tpdu;
    int attempts = 0;          // including this one
    bool more_waiting = false; // another message for the recipient is queued behind this one
};

class SmsStore {
public:
    explicit SmsStore(nf_config::PgPool& pool) : pool_(pool) {}

    void ensure_schema();

    std::int64_t enqueue(const QueuedMessage& m);

    // Expires what ran past its validity, then claims the next deliverable message.
    std::optional<ClaimedMessage> claim(std::chrono::seconds lease);

    void delivered(std::int64_t id);
    void failed(std::int64_t id, const std::string& why);
    void retry_later(std::int64_t id, std::chrono::seconds delay, const std::string& why);

    // TS 23.540 5.1.8: the recipient can take SMS again -- its waiting messages become due now.
    std::size_t wake(const std::string& recipient_gpsi);

    // The Nudm_EE subscription made for a recipient (one per event type).
    bool alert_pending(const std::string& recipient_gpsi, const std::string& event_type);
    void record_alert(const std::string& recipient_gpsi,
                      const std::string& event_type,
                      const std::string& subscription_uri);
    void clear_alert(const std::string& recipient_gpsi, const std::string& event_type);

    // Removes finished rows (delivered / failed / expired) older than `retention`.
    std::size_t purge(std::chrono::seconds retention);

    // For tests and the metrics gauge.
    std::string state_of(std::int64_t id);
    std::int64_t count_in_state(const std::string& state);

private:
    nf_config::PgPool& pool_;
};

std::string to_hex(const Bytes& b);
Bytes from_hex(const std::string& s);

} // namespace smsc
