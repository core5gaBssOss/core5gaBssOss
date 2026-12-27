#include "store.hpp"

#include <pqxx/pqxx>
#include <span>
#include <stdexcept>

#include "schema_sql.hpp"

namespace mmsc {
namespace {

double epoch_seconds(std::chrono::system_clock::time_point t) {
    return std::chrono::duration<double>(t.time_since_epoch()).count();
}

std::chrono::system_clock::time_point from_epoch(double seconds) {
    return std::chrono::system_clock::time_point(
        std::chrono::duration_cast<std::chrono::system_clock::duration>(
            std::chrono::duration<double>(seconds)));
}

pqxx::bytes to_bytea(const Bytes& octets) {
    const auto view = std::as_bytes(std::span(octets));
    return {view.begin(), view.end()};
}

constexpr const char* kColumns =
    "m.id, m.originator_supi, m.originator_gpsi, m.pdu, extract(epoch FROM m.submitted_at), "
    "extract(epoch FROM m.available_at), extract(epoch FROM m.expires_at), m.state";

// Its recipients are read apart.
template <typename Row> // pqxx::row or its reference, by the version of libpqxx
Stored message_of(const Row& row) {
    Stored out;
    out.message.id = row[0].template as<std::string>();
    out.message.originator = {row[1].template as<std::string>(), row[2].template as<std::string>()};
    const auto octets = row[3].template as<pqxx::bytes>();
    Bytes pdu;
    pdu.reserve(octets.size());
    for (const auto octet : octets) {
        pdu.push_back(std::to_integer<std::uint8_t>(octet));
    }
    auto decoded = Pdu::decode(pdu);
    if (!decoded) {
        throw std::runtime_error("mm_message " + out.message.id + " holds no M-Send.req");
    }
    out.message.submission = std::move(*decoded);
    out.message.submitted_at = from_epoch(row[4].template as<double>());
    out.message.available_at = from_epoch(row[5].template as<double>());
    out.message.expires_at = from_epoch(row[6].template as<double>());
    out.accepted = row[7].template as<std::string>() == "accepted";
    return out;
}

const char* word(RecipientState state) {
    switch (state) {
        case RecipientState::Paid:
            return "paid";
        case RecipientState::Retrieved:
            return "retrieved";
        case RecipientState::Waiting:
            break;
    }
    return "waiting";
}

} // namespace

void Store::ensure_schema() {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    // Replicas starting together: CREATE TABLE IF NOT EXISTS can still collide in the catalogue.
    txn.exec("SELECT pg_advisory_xact_lock(hashtext('mmsc.schema'))");
    txn.exec(kSchemaSql);
    txn.commit();
}

bool Store::add(const Message& message, const std::string& submission_hash, Stored* earlier) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto added =
        txn.exec("INSERT INTO mm_message (id, originator_supi, originator_gpsi, submission, pdu, "
                 "submitted_at, available_at, expires_at) VALUES ($1, $2, $3, $4, $5, "
                 "to_timestamp($6), to_timestamp($7), to_timestamp($8)) "
                 "ON CONFLICT (submission) DO NOTHING",
                 pqxx::params{message.id,
                              message.originator.supi,
                              message.originator.gpsi,
                              submission_hash,
                              to_bytea(message.submission.encode()),
                              epoch_seconds(message.submitted_at),
                              epoch_seconds(message.available_at),
                              epoch_seconds(message.expires_at)});
    if (added.affected_rows() == 0) {
        const auto rows =
            txn.exec(std::string("SELECT ") + kColumns + " FROM mm_message m WHERE submission = $1",
                     pqxx::params{submission_hash});
        if (rows.empty()) { // removed in between
            throw std::runtime_error("the submission was there and is gone");
        }
        *earlier = message_of(rows[0]);
        return false;
    }
    for (const auto& recipient : message.recipients) {
        txn.exec("INSERT INTO mm_recipient (message_id, recipient_supi, recipient_gpsi) "
                 "VALUES ($1, $2, $3)",
                 pqxx::params{message.id, recipient.supi, recipient.gpsi});
    }
    txn.commit();
    return true;
}

void Store::accept(const std::string& id) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("UPDATE mm_message SET state = 'accepted' WHERE id = $1", pqxx::params{id});
    txn.commit();
}

void Store::remove(const std::string& id) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("DELETE FROM mm_message WHERE id = $1", pqxx::params{id});
    txn.commit();
}

std::optional<std::pair<Message, RecipientState>> Store::find(const std::string& id,
                                                              const std::string& supi) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto rows =
        txn.exec(std::string("SELECT ") + kColumns +
                     ", r.state, r.recipient_gpsi FROM mm_message m JOIN mm_recipient r "
                     "ON r.message_id = m.id WHERE m.id = $1 AND r.recipient_supi = $2 "
                     "AND m.state = 'accepted' AND m.expires_at > now()",
                 pqxx::params{id, supi});
    txn.commit();
    if (rows.empty()) {
        return std::nullopt;
    }
    auto found = message_of(rows[0]).message;
    found.recipients = {{supi, rows[0][9].as<std::string>()}};
    const auto state = rows[0][8].as<std::string>();
    return std::pair{std::move(found),
                     state == "paid"        ? RecipientState::Paid
                     : state == "retrieved" ? RecipientState::Retrieved
                                            : RecipientState::Waiting};
}

void Store::set_state(const std::string& id, const std::string& supi, RecipientState state) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    txn.exec("UPDATE mm_recipient SET state = $3 WHERE message_id = $1 AND recipient_supi = $2 "
             "AND state <> 'retrieved'",
             pqxx::params{id, supi, word(state)});
    txn.commit();
}

std::size_t Store::purge(std::chrono::seconds asking) {
    auto lease = pool_.acquire();
    pqxx::work txn(lease.conn());
    const auto gone =
        txn.exec("DELETE FROM mm_message WHERE expires_at < now() OR (state = 'asking' AND "
                 "submitted_at < now() - $1 * interval '1 second')",
                 pqxx::params{static_cast<long long>(asking.count())});
    txn.commit();
    return static_cast<std::size_t>(gone.affected_rows());
}

} // namespace mmsc
