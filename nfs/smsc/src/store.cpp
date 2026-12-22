#include "store.hpp"

#include <pqxx/pqxx>
#include <stdexcept>

namespace smsc {

namespace {

double epoch_seconds(std::chrono::system_clock::time_point t) {
    return std::chrono::duration<double>(t.time_since_epoch()).count();
}

} // namespace

std::string to_hex(const Bytes& b) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(b.size() * 2);
    for (const auto v : b) {
        out.push_back(kDigits[v >> 4]);
        out.push_back(kDigits[v & 0x0F]);
    }
    return out;
}

Bytes from_hex(const std::string& s) {
    const auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        throw std::invalid_argument("not a hex digit");
    };
    if (s.size() % 2 != 0) {
        throw std::invalid_argument("odd hex length");
    }
    Bytes out;
    out.reserve(s.size() / 2);
    for (std::size_t i = 0; i < s.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>((nibble(s[i]) << 4) | nibble(s[i + 1])));
    }
    return out;
}

void SmsStore::ensure_schema() {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec(R"sql(
CREATE TABLE IF NOT EXISTS sms_message (
    id BIGSERIAL PRIMARY KEY,
    originator_supi TEXT NOT NULL,
    originator_gpsi TEXT NOT NULL,
    recipient_gpsi TEXT NOT NULL,
    submit_mr INTEGER NOT NULL,
    deliver_tpdu TEXT NOT NULL,
    state TEXT NOT NULL DEFAULT 'pending',
    attempts INTEGER NOT NULL DEFAULT 0,
    received_at TIMESTAMPTZ NOT NULL,
    expires_at TIMESTAMPTZ NOT NULL,
    next_attempt_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    lease_until TIMESTAMPTZ,
    last_error TEXT,
    finished_at TIMESTAMPTZ,
    CONSTRAINT sms_message_state CHECK (state IN ('pending', 'sending', 'delivered', 'failed', 'expired')));
CREATE INDEX IF NOT EXISTS sms_message_open ON sms_message (recipient_gpsi, id)
    WHERE state IN ('pending', 'sending');
CREATE INDEX IF NOT EXISTS sms_message_finished ON sms_message (finished_at)
    WHERE state IN ('delivered', 'failed', 'expired');
CREATE TABLE IF NOT EXISTS sms_alert (
    recipient_gpsi TEXT NOT NULL,
    event_type TEXT NOT NULL,
    subscription_uri TEXT NOT NULL,
    created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (recipient_gpsi, event_type));
)sql");
    txn.commit();
}

std::int64_t SmsStore::enqueue(const QueuedMessage& m) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto row = txn.exec("INSERT INTO sms_message (originator_supi, originator_gpsi, "
                              "recipient_gpsi, submit_mr, deliver_tpdu, received_at, expires_at) "
                              "VALUES ($1, $2, $3, $4, $5, to_timestamp($6), to_timestamp($7)) "
                              "RETURNING id",
                              pqxx::params{m.originator_supi,
                                           m.originator_gpsi,
                                           m.recipient_gpsi,
                                           static_cast<int>(m.submit_mr),
                                           to_hex(m.deliver_tpdu),
                                           epoch_seconds(m.received_at),
                                           epoch_seconds(m.expires_at)})
                         .one_row();
    txn.commit();
    return row[0].as<std::int64_t>();
}

std::optional<ClaimedMessage> SmsStore::claim(std::chrono::seconds lease_for) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("UPDATE sms_message SET state = 'expired', finished_at = now(), lease_until = NULL, "
             "last_error = 'validity period expired' "
             "WHERE state IN ('pending', 'sending') AND expires_at < now() "
             "AND (state = 'pending' OR lease_until < now())");
    // The oldest open message of each recipient, if it is due: pending and its time has come, or
    // sending under a lease that ran out.
    const auto rows = txn.exec(
        "WITH next AS ("
        "  SELECT m.id FROM sms_message m"
        "  WHERE ((m.state = 'pending' AND m.next_attempt_at <= now())"
        "         OR (m.state = 'sending' AND m.lease_until < now()))"
        "    AND NOT EXISTS (SELECT 1 FROM sms_message o WHERE o.recipient_gpsi = m.recipient_gpsi"
        "                    AND o.id < m.id AND o.state IN ('pending', 'sending'))"
        "  ORDER BY m.next_attempt_at, m.id LIMIT 1 FOR UPDATE SKIP LOCKED) "
        "UPDATE sms_message s SET state = 'sending', attempts = s.attempts + 1,"
        "  lease_until = now() + $1 * interval '1 second' "
        "FROM next WHERE s.id = next.id "
        "RETURNING s.id, s.originator_gpsi, s.recipient_gpsi, s.deliver_tpdu, s.attempts,"
        "  EXISTS (SELECT 1 FROM sms_message w WHERE w.recipient_gpsi = s.recipient_gpsi"
        "          AND w.id > s.id AND w.state = 'pending')",
        pqxx::params{static_cast<long long>(lease_for.count())});
    txn.commit();
    if (rows.empty()) {
        return std::nullopt;
    }
    const auto r = rows[0];
    ClaimedMessage c;
    c.id = r[0].as<std::int64_t>();
    c.originator_gpsi = r[1].as<std::string>();
    c.recipient_gpsi = r[2].as<std::string>();
    c.deliver_tpdu = from_hex(r[3].as<std::string>());
    c.attempts = r[4].as<int>();
    c.more_waiting = r[5].as<bool>();
    return c;
}

void SmsStore::delivered(std::int64_t id) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("UPDATE sms_message SET state = 'delivered', finished_at = now(), lease_until = NULL,"
             " last_error = NULL WHERE id = $1",
             pqxx::params{id});
    txn.commit();
}

void SmsStore::failed(std::int64_t id, const std::string& why) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("UPDATE sms_message SET state = 'failed', finished_at = now(), lease_until = NULL,"
             " last_error = $2 WHERE id = $1",
             pqxx::params{id, why});
    txn.commit();
}

void SmsStore::retry_later(std::int64_t id, std::chrono::seconds delay, const std::string& why) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("UPDATE sms_message SET state = 'pending', lease_until = NULL, last_error = $3,"
             " next_attempt_at = now() + $2 * interval '1 second' WHERE id = $1",
             pqxx::params{id, static_cast<long long>(delay.count()), why});
    txn.commit();
}

std::size_t SmsStore::wake(const std::string& recipient_gpsi) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto r = txn.exec("UPDATE sms_message SET next_attempt_at = now() "
                            "WHERE recipient_gpsi = $1 AND state = 'pending'",
                            pqxx::params{recipient_gpsi});
    txn.commit();
    return static_cast<std::size_t>(r.affected_rows());
}

bool SmsStore::alert_pending(const std::string& recipient_gpsi, const std::string& event_type) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto r = txn.exec("SELECT 1 FROM sms_alert WHERE recipient_gpsi = $1 AND event_type = $2",
                            pqxx::params{recipient_gpsi, event_type});
    txn.commit();
    return !r.empty();
}

void SmsStore::record_alert(const std::string& recipient_gpsi,
                            const std::string& event_type,
                            const std::string& subscription_uri) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("INSERT INTO sms_alert (recipient_gpsi, event_type, subscription_uri) "
             "VALUES ($1, $2, $3) ON CONFLICT (recipient_gpsi, event_type) "
             "DO UPDATE SET subscription_uri = EXCLUDED.subscription_uri, created_at = now()",
             pqxx::params{recipient_gpsi, event_type, subscription_uri});
    txn.commit();
}

void SmsStore::clear_alert(const std::string& recipient_gpsi, const std::string& event_type) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("DELETE FROM sms_alert WHERE recipient_gpsi = $1 AND event_type = $2",
             pqxx::params{recipient_gpsi, event_type});
    txn.commit();
}

std::size_t SmsStore::purge(std::chrono::seconds retention) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto r = txn.exec("DELETE FROM sms_message WHERE state IN ('delivered', 'failed', "
                            "'expired') AND finished_at < now() - $1 * interval '1 second'",
                            pqxx::params{static_cast<long long>(retention.count())});
    txn.commit();
    return static_cast<std::size_t>(r.affected_rows());
}

std::string SmsStore::state_of(std::int64_t id) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto r = txn.exec("SELECT state FROM sms_message WHERE id = $1", pqxx::params{id});
    txn.commit();
    return r.empty() ? std::string{} : r[0][0].as<std::string>();
}

std::int64_t SmsStore::count_in_state(const std::string& state) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto r =
        txn.exec("SELECT count(*) FROM sms_message WHERE state = $1", pqxx::params{state});
    txn.commit();
    return r[0][0].as<std::int64_t>();
}

} // namespace smsc
