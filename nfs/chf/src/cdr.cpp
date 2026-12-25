#include "cdr.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <errmsg.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

#include "cdr_asn1.hpp"
#include "cdr_event_producer.hpp"
#include "cdr_journal.hpp"

namespace chf {

namespace {

// Real, standard hex encoding -- see this file's own header comment for why (Doris has no native
// BLOB type, ADR-0192).
std::string hex_encode(const std::vector<std::uint8_t>& bytes) {
    static constexpr char kHexDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const auto b : bytes) {
        out.push_back(kHexDigits[(b >> 4) & 0x0F]);
        out.push_back(kHexDigits[b & 0x0F]);
    }
    return out;
}

// mysql_real_escape_string needs a worst-case buffer of 2*len+1 -- the real, documented libmariadb
// contract, not a guessed size.
// ADR-0338: one column list, used by both the single-row and batched INSERT paths so they cannot
// drift into writing different columns.
constexpr const char* kCdrInsertPrefix =
    "INSERT INTO cdr (recorded_date, charging_data_ref, invocation_sequence_number, service_type, "
    "operation, subscriber_identifier, nf_consumer_node_functionality, rating_group, "
    "granted_total_volume, granted_service_specific_units, used_total_volume, "
    "reserved_cost, reserved_cost_currency, invocation_time_stamp, serving_plmn, "
    "is_roaming, charging_information_type, service_charging_information, asn1_cdr) VALUES ";

// ADR-0672: a pure function, not mysql_real_escape_string. That call reads connection state
// (charset, server status) that a query running on another thread updates, and the batch INSERT now
// runs outside the lock writers render under. For a UTF-8 connection with backslash escapes (Doris'
// default) it escapes exactly these bytes; a multi-byte UTF-8 sequence never contains them.
std::string escape(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (const char c : value) {
        switch (c) {
            case '\0':
                out += "\\0";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\'':
                out += "\\'";
                break;
            case '"':
                out += "\\\"";
                break;
            case '\x1a':
                out += "\\Z";
                break;
            default:
                out += c;
                break;
        }
    }
    return out;
}

std::string sql_or_null(const std::optional<std::int64_t>& value) {
    return value.has_value() ? std::to_string(*value) : "NULL";
}

std::string sql_or_null(const std::optional<std::uint64_t>& value) {
    return value.has_value() ? std::to_string(*value) : "NULL";
}

std::string sql_or_null(const std::optional<double>& value) {
    return value.has_value() ? std::to_string(*value) : "NULL";
}

std::string sql_string_or_null(const std::optional<std::string>& value) {
    return value.has_value() ? "'" + escape(*value) + "'" : "NULL";
}

} // namespace

CdrWriter::CdrWriter(const DorisOptions& options) {
    // ADR-0889: without a size it follows the journal. With one, the CDR is on this host's disk
    // when write() returns, and waiting for Doris as well (about 50 ms, one CDR at a time) only
    // held up the charging answers. Without one, Doris is the only place, so: one CDR, one INSERT.
    batch_size_ = options.batch_size > 0        ? options.batch_size
                  : options.journal_dir.empty() ? 1
                                                : kBatchWithJournal;
    direct_insert_ = options.direct_insert;
    events_flush_timeout_ms_ = options.event_bus_flush_timeout_ms;
    // ADR-0355: the bus is built even when Doris is unreachable -- the two sinks are independent,
    // and a deployment running bus-only has no Doris connection here at all.
    try {
        CdrEventBusOptions bus;
        bus.brokers = options.event_bus_brokers;
        bus.topic = options.event_bus_topic;
        bus.flush_timeout_ms = options.event_bus_flush_timeout_ms;
        events_ = std::make_unique<CdrEventProducer>(bus);
    } catch (const std::exception& e) {
        spdlog::error("chf: CDR event bus could not start ({}); continuing with direct insert only",
                      e.what());
    }
    if (!direct_insert_ && !(events_ && events_->enabled())) {
        spdlog::error(
            "chf: cdr_direct_insert is false and the event bus is not running -- CDRs "
            "have NO sink. Refusing to silently drop billing data: direct insert forced on.");
        direct_insert_ = true;
    }
    flush_interval_ =
        std::chrono::milliseconds(options.flush_interval_ms > 0 ? options.flush_interval_ms : 1000);

    max_held_rows_ = static_cast<std::size_t>(std::max(options.outage_buffer_rows, 1));
    link_ = options;
    if (!direct_insert_) {
        return;
    }
    if (!options.journal_dir.empty()) {
        try {
            journal_ = std::make_unique<CdrJournal>(options.journal_dir);
        } catch (const std::exception& e) {
            // Not running without the durability that was asked for.
            spdlog::error("chf: CDR journal: {} -- CDR generation disabled", e.what());
            return;
        }
    }
    const std::lock_guard<std::mutex> conn_lock(conn_mutex_);
    enabled_ = ensure_connected_locked();
    if (!enabled_) {
        spdlog::warn("chf: CDR generation disabled");
        return;
    }
    // ADR-0829: also without batching, for the rows held while Doris is away.
    flusher_ = std::thread([this] {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!stopping_) {
            // ADR-0672 addendum: woken early by write() once a batch is full.
            flusher_cv_.wait_for(lock, flush_interval_, [this] {
                return stopping_ ||
                       (!holding_ && pending_.size() >= static_cast<std::size_t>(batch_size_));
            });
            if (!stopping_ && !pending_.empty() &&
                ((!holding_ && pending_.size() >= static_cast<std::size_t>(batch_size_)) ||
                 std::chrono::steady_clock::now() - last_flush_ >= flush_interval_)) {
                lock.unlock(); // ADR-0672: flush_pending takes the locks it needs
                flush_pending();
                lock.lock();
            }
            if (journal_ && !stopping_) {
                lock.unlock();
                journal_->sync();
                replay_journal();
                lock.lock();
            }
        }
    });
}

// ADR-0829. Caller holds conn_mutex_.
bool CdrWriter::ensure_connected_locked() {
    if (conn_ != nullptr) {
        return true;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < next_connect_) {
        return false;
    }
    next_connect_ = now + kRetryInterval;
    MYSQL* handle = mysql_init(nullptr);
    if (handle == nullptr) {
        spdlog::warn("chf: mysql_init failed, CDRs cannot be stored");
        return false;
    }
    // Real, disclosed simplification found via live verification (root-caused by reading
    // libmariadb's own vendored source, plugins/auth/my_auth.c: MYSQL_OPT_SSL_VERIFY_SERVER_CERT
    // defaults to "verify required", and that alone -- independent of MYSQL_OPT_SSL_ENFORCE --
    // forces use_ssl=1 during the auth handshake). This project's real Doris deployment (the
    // official apache/doris all-in-one image, docker-compose.yml) has no TLS configured on its FE
    // MySQL port, so connecting without disabling both options fails with "SSL is required, but
    // the server does not support it" even though MYSQL_OPT_SSL_ENFORCE alone is off. Both
    // disabled here, consistent with this project's other backend datastore connections
    // (PostgreSQL, Redis/Valkey) which also run over plaintext in this lab -- the real SBI mTLS
    // discipline (TS 33.501) applies to inter-NF traffic, not this backend link. Real, tracked
    // debt alongside ADR-0009's existing TLS gaps, not a new one.
    my_bool ssl_enforce = 0;
    mysql_options(handle, MYSQL_OPT_SSL_ENFORCE, &ssl_enforce);
    my_bool ssl_verify = 0;
    mysql_options(handle, MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &ssl_verify);
    const unsigned int timeout_s = 5; // conn_mutex_ is held meanwhile
    mysql_options(handle, MYSQL_OPT_CONNECT_TIMEOUT, &timeout_s);
    if (mysql_real_connect(handle,
                           link_.host.c_str(),
                           link_.user.c_str(),
                           link_.password.c_str(),
                           link_.database.c_str(),
                           link_.port,
                           nullptr,
                           0) == nullptr) {
        spdlog::warn("chf: could not connect to Doris, CDRs cannot be stored: {}",
                     mysql_error(handle));
        mysql_close(handle);
        return false;
    }
    conn_ = handle;
    return true;
}

// ADR-0829: true if the last statement failed because the connection is gone; it is then closed,
// to be opened again on its next use. libmariadb never does that itself. Caller holds conn_mutex_.
bool CdrWriter::drop_lost_connection_locked() {
    const auto code = mysql_errno(conn_);
    // The client library's own errors (2000-2999) are about the connection; Doris' are not.
    if (code < CR_MIN_ERROR || code > CR_MAX_ERROR) {
        return false;
    }
    mysql_close(conn_);
    conn_ = nullptr;
    return true;
}

CdrWriter::~CdrWriter() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    flusher_cv_.notify_all();
    if (flusher_.joinable()) {
        flusher_.join();
    }
    // ADR-0355: the bus first -- events_ is reset by the unique_ptr destructor after this body,
    // but flushing explicitly here keeps the shutdown log honest about what was delivered.
    if (events_) {
        events_->flush(events_flush_timeout_ms_);
    }
    // ADR-0338: flush BEFORE closing the connection. A clean shutdown that dropped buffered rows
    // would lose billing data on the one path where losing it is entirely avoidable.
    if (const auto flushed = flush(/*now=*/true); flushed > 0) {
        spdlog::info("chf: flushed {} buffered CDR(s) on shutdown", flushed);
    }
    if (!pending_.empty()) {
        if (journal_) {
            spdlog::warn("chf: Doris is away at shutdown -- {} CDR(s) stay in the journal",
                         pending_.size());
        } else {
            spdlog::error("chf: Doris is away at shutdown -- {} CDR(s) lost", pending_.size());
        }
    }
    if (conn_ != nullptr) {
        mysql_close(conn_);
    }
}

std::uint64_t CdrWriter::events_delivered() const {
    return events_ ? events_->delivered() : 0;
}
std::uint64_t CdrWriter::events_failed() const {
    return events_ ? events_->failed() : 0;
}

void CdrWriter::write(const CdrRecord& record) {
    // ADR-0355: the event goes out first. It is the durable path (acks=all), so it must not be
    // gated on the Doris connection being up.
    if (events_) {
        events_->publish(record);
    }
    if (!direct_insert_) {
        return;
    }
    if (!enabled_) {
        spdlog::warn("chf: CDR write skipped for ChargingDataRef={} -- Doris not connected",
                     record.charging_data_ref);
        return;
    }

    // ADR-0672: rendering (BER encoding, escaping) needs no lock any more.

    // Gap-closure (task #108, ADR-0089): real TS 32.298 ChargingRecord, BER-encoded, hex-encoded
    // for storage (ADR-0192, Doris has no BLOB type -- see this file's own header).
    const auto asn1_bytes = encode_chf_cdr(record, record.recording_network_function_id);
    const auto asn1_hex = hex_encode(asn1_bytes);

    // ADR-0311: UTC, not local time.
    //
    // This wrote `std::localtime` until a billing test caught it: the CDR column is an unqualified
    // DATETIME, so a local-time value carries no offset and is ambiguous. TS 32.291's
    // `invocationTimeStamp` is an ABSOLUTE time (RFC 3339 with an offset), and flattening it to
    // whatever timezone the CHF host happens to run in means two CHF instances in different
    // regions write incomparable timestamps into the same table -- and a billing period query
    // silently selects the wrong rows.
    //
    // `std::localtime` was also the non-reentrant variant (shared static buffer); `gmtime_r` is
    // both correct and reentrant.
    //
    // Disclosed migration consequence: rows written BEFORE this change hold local time and rows
    // after hold UTC. In a deployment that has already accumulated CDRs those two are not
    // comparable, and nothing here rewrites the old rows.
    std::tm tm{};
    char ts_buf[32];
    std::strftime(
        ts_buf, sizeof(ts_buf), "%Y-%m-%d %H:%M:%S", gmtime_r(&record.invocation_time_stamp, &tm));

    // ADR-0338: the column list is shared between the single-row and batched paths, so the two
    // cannot drift into writing different columns.
    // ADR-0348: the partition key. Derived from the SAME instant as invocation_time_stamp rather
    // than from wall-clock now(), so a record always lands in the partition its own timestamp says
    // it belongs to -- a late-delivered CDR filed under today would be invisible to a query for the
    // day it actually happened.
    char date_buf[16];
    std::strftime(
        date_buf, sizeof(date_buf), "%Y-%m-%d", gmtime_r(&record.invocation_time_stamp, &tm));

    std::ostringstream values_tuple;
    values_tuple << "('" << date_buf << "', '" << escape(record.charging_data_ref) << "', "
                 << record.invocation_sequence_number << ", '" << escape(record.service_type)
                 << "', '" << escape(record.operation) << "', '"
                 << escape(record.subscriber_identifier) << "', '"
                 << escape(record.nf_consumer_node_functionality) << "', "
                 << sql_or_null(record.rating_group) << ", "
                 << sql_or_null(record.granted_total_volume) << ", "
                 << sql_or_null(record.granted_service_specific_units) << ", "
                 << sql_or_null(record.used_total_volume) << ", "
                 << sql_or_null(record.reserved_cost) << ", "
                 << sql_string_or_null(record.reserved_cost_currency) << ", '" << ts_buf << "', '"
                 << escape(record.serving_plmn) << "', " << (record.is_roaming ? "TRUE" : "FALSE")
                 << ", '" << escape(record.charging_information_type) << "', '"
                 << escape(record.service_charging_information) << "', '" << asn1_hex << "')";

    // ADR-0338: without batching (batch_size 1) the row is in Doris when write() returns, unless
    // Doris is away (ADR-0829).
    //
    // ADR-0338: BATCHED. What is being traded is explicit, because CDRs are revenue evidence:
    // a row buffered here is NOT durable, and a CHF that is SIGKILLed loses every unflushed row.
    // That is billing data, not throughput. It is opt-in for exactly that reason, and the flush
    // interval bounds the exposure in time as the batch size bounds it in rows.
    //
    // Doris is an OLAP store: single-row INSERTs are pathologically slow, which is why the
    // measured ceiling was ~25 CDRs/sec with every write serialized behind one connection.
    //
    // ADR-0672: the INSERT runs outside mutex_, so other writers keep appending while a batch is
    // in Doris. Before, the INSERT held mutex_ and every CHF request writing a CDR waited for
    // Doris (the 500-UE run's ceiling).
    //
    // ADR-0672 addendum: a writer does not run the INSERT either; it wakes the flusher thread. When
    // the writer whose row made a batch due ran it inline, that CHF request waited for Doris and
    // for every INSERT queued ahead of it on the connection. On the mastermind-007 L3 run that was
    // about one request a second (one per flush interval), each answered after the SMF's 30 s
    // timeout. Only when the buffer passes kBackpressureBatches batches -- Doris not keeping up --
    // does a writer flush itself, so memory stays bounded and the slowdown reaches the callers.
    bool wake = false;
    bool must_flush = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        while (holding_ && pending_.size() >= max_held_rows_) { // Doris is away
            const auto segment = pending_.front().segment;
            pending_.pop_front();
            if (segment != 0) {
                journal_->left_on_disk(segment); // ADR-0861: sent from there later
            } else if (dropped_++ % 10000 == 0) {
                spdlog::error("chf: Doris is away and the CDR buffer is full ({} rows) -- {} "
                              "CDR(s) lost so far, oldest first",
                              max_held_rows_,
                              dropped_);
            }
        }
        Row row{values_tuple.str()};
        if (journal_) {
            row.segment = journal_->append(row.values);
        }
        pending_.push_back(std::move(row));
        const auto size = pending_.size();
        const auto batch = static_cast<std::size_t>(batch_size_);
        wake = size >= batch || std::chrono::steady_clock::now() - last_flush_ >= flush_interval_;
        // ADR-0829: while Doris is away only the flusher tries, so no CHF request waits for it.
        must_flush = !holding_ && (batch_size_ <= 1 || size >= batch * kBackpressureBatches ||
                                   size >= max_held_rows_ || !flusher_.joinable());
        wake = wake && !holding_;
    }
    if (must_flush) {
        flush_pending();
    } else if (wake) {
        flusher_cv_.notify_one();
    }
}

std::size_t CdrWriter::flush(bool now) {
    // Everything written before this call is in Doris (or reported lost) when it returns: the
    // batch taken here, and any batch another thread took earlier and is still inserting.
    const auto flushed = flush_pending(now);
    std::unique_lock<std::mutex> lock(mutex_);
    drained_cv_.wait(lock, [this] { return in_flight_ == 0; });
    return flushed;
}

std::size_t CdrWriter::flush_pending(bool now) {
    std::size_t stored = 0;
    for (;;) {
        std::vector<Row> rows;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_flush_ = std::chrono::steady_clock::now();
            if (!enabled_ || pending_.empty() || (holding_ && !now && last_flush_ < next_try_)) {
                return stored;
            }
            const auto count = std::min(
                pending_.size(), std::max(static_cast<std::size_t>(batch_size_), kRowsPerInsert));
            const auto end = pending_.begin() + static_cast<std::ptrdiff_t>(count);
            rows.assign(std::make_move_iterator(pending_.begin()), std::make_move_iterator(end));
            pending_.erase(pending_.begin(), end);
            ++in_flight_;
        }
        const auto outcome = insert_rows(rows);
        bool one_by_one = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (outcome == Insert::Stored) {
                stored += rows.size();
                if (holding_) {
                    spdlog::info("chf: Doris takes CDRs again, {} held row(s) to go",
                                 pending_.size());
                }
                holding_ = false;
                refusals_ = 0;
            } else if (outcome == Insert::Partial ||
                       (outcome == Insert::Refused && ++refusals_ >= kMaxRefusals)) {
                one_by_one = true;
                refusals_ = 0;
            } else {
                // ADR-0829: kept and sent again. A row Doris did store before the connection broke
                // is replaced by itself: the table's UNIQUE KEY.
                if (!holding_) {
                    spdlog::error("chf: Doris does not take CDRs -- holding them in memory (up to "
                                  "{} rows) and trying again every {} s",
                                  max_held_rows_,
                                  kRetryInterval.count());
                }
                holding_ = true;
                next_try_ = std::chrono::steady_clock::now() + kRetryInterval;
                pending_.insert(pending_.begin(),
                                std::make_move_iterator(rows.begin()),
                                std::make_move_iterator(rows.end()));
            }
        }
        bool lost_connection = false;
        if (one_by_one) {
            // One bad row must not cost the others.
            std::size_t at = 0;
            if (!insert_one_by_one(rows, at, stored)) {
                lost_connection = true;
                const std::lock_guard<std::mutex> lock(mutex_);
                holding_ = true;
                next_try_ = std::chrono::steady_clock::now() + kRetryInterval;
                pending_.insert(
                    pending_.begin(),
                    std::make_move_iterator(rows.begin() + static_cast<std::ptrdiff_t>(at)),
                    std::make_move_iterator(rows.end()));
            }
        } else if (outcome == Insert::Stored && journal_) {
            for (const auto& row : rows) {
                journal_->done(row.segment);
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            --in_flight_;
        }
        drained_cv_.notify_all();
        if (lost_connection || (outcome != Insert::Stored && !one_by_one)) {
            return stored;
        }
    }
}

bool CdrWriter::insert_one_by_one(const std::vector<Row>& rows,
                                  std::size_t& at,
                                  std::size_t& stored) {
    for (; at < rows.size(); ++at) {
        const auto outcome = insert_rows({rows[at]});
        if (outcome == Insert::NoConnection) {
            return false;
        }
        if (outcome == Insert::Stored) {
            ++stored;
        } else {
            refuse(rows[at].values);
        }
        if (journal_) {
            journal_->done(rows[at].segment);
        }
    }
    return true;
}

void CdrWriter::refuse(const std::string& row) {
    if (journal_ && journal_->refuse(row)) {
        spdlog::error("chf: CDR row refused by Doris, kept in the journal's refused.sql");
    } else {
        spdlog::error("chf: CDR row refused by Doris, lost: {}", row);
    }
}

bool CdrWriter::stopping() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return stopping_;
}

void CdrWriter::replay_journal() {
    for (;;) {
        {
            // Live rows first: they are what fills the memory.
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_ || holding_ || pending_.size() >= static_cast<std::size_t>(batch_size_)) {
                return;
            }
        }
        const auto segment = journal_->next_to_replay();
        if (!segment.has_value()) {
            return;
        }
        std::size_t stored = 0;
        for (std::size_t from = 0; from < segment->rows.size(); from += kRowsPerInsert) {
            std::vector<Row> rows;
            for (auto i = from; i < std::min(from + kRowsPerInsert, segment->rows.size()); ++i) {
                rows.push_back(Row{segment->rows[i]});
            }
            const auto outcome = insert_rows(rows);
            if (outcome == Insert::Stored) {
                stored += rows.size();
                replay_refusals_ = 0;
                continue;
            }
            std::size_t at = 0;
            const bool singly = outcome == Insert::Partial ||
                                (outcome == Insert::Refused && ++replay_refusals_ >= kMaxRefusals);
            // Otherwise the whole segment is sent again later, which is safe.
            if (!singly || stopping() || !insert_one_by_one(rows, at, stored)) {
                return;
            }
            replay_refusals_ = 0;
        }
        journal_->replayed(segment->id);
        spdlog::info("chf: {} CDR(s) from the journal are in Doris", stored);
    }
}

CdrWriter::Insert CdrWriter::insert_rows(const std::vector<Row>& rows) {
    std::ostringstream batch;
    batch << kCdrInsertPrefix;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (i != 0) {
            batch << ',';
        }
        batch << rows[i].values;
    }
    const auto query = batch.str();
    std::lock_guard<std::mutex> conn_lock(conn_mutex_);
    if (!ensure_connected_locked()) {
        return Insert::NoConnection;
    }
    if (mysql_real_query(conn_, query.c_str(), static_cast<unsigned long>(query.size())) != 0) {
        spdlog::warn("chf: INSERT of {} CDR(s) failed: {}", rows.size(), mysql_error(conn_));
        return drop_lost_connection_locked() ? Insert::NoConnection : Insert::Refused;
    }
    if (const auto loaded = mysql_affected_rows(conn_);
        loaded != static_cast<my_ulonglong>(rows.size())) {
        // ADR-0672: Doris answered OK but loaded fewer rows than sent (e.g. no partition yet
        // for the record's date on a freshly created table, outside strict mode). Silent
        // before; those CDRs are not in the store. ADR-0861: each is sent again by itself.
        spdlog::error("chf: batched CDR write sent {} rows but Doris loaded {}",
                      rows.size(),
                      static_cast<std::int64_t>(loaded));
        return Insert::Partial;
    }
    return Insert::Stored;
}

CdrWriter::RetentionResult CdrWriter::apply_retention(int retention_days,
                                                      const std::string& archive_dir) {
    RetentionResult result;
    if (retention_days <= 0) {
        return result; // disabled -- the default
    }
    std::lock_guard<std::mutex> lock(conn_mutex_);
    if (!enabled_ || !ensure_connected_locked()) {
        spdlog::warn("chf: CDR retention sweep skipped -- Doris not connected");
        return result;
    }

    // Everything older than the window, read in full BEFORE anything is deleted.
    const std::string cutoff =
        "DATE_SUB(NOW(), INTERVAL " + std::to_string(retention_days) + " DAY)";
    const std::string select =
        "SELECT charging_data_ref, invocation_sequence_number, service_type, operation, "
        "subscriber_identifier, nf_consumer_node_functionality, rating_group, "
        "granted_total_volume, granted_service_specific_units, used_total_volume, reserved_cost, "
        "reserved_cost_currency, invocation_time_stamp, recorded_at, asn1_cdr FROM cdr WHERE "
        "recorded_at < " +
        cutoff;
    if (mysql_real_query(conn_, select.c_str(), static_cast<unsigned long>(select.size())) != 0) {
        spdlog::error("chf: CDR retention SELECT failed: {}", mysql_error(conn_));
        drop_lost_connection_locked();
        result.failed = true;
        return result;
    }
    MYSQL_RES* rows = mysql_store_result(conn_);
    if (rows == nullptr) {
        spdlog::error("chf: CDR retention SELECT returned no result set: {}", mysql_error(conn_));
        result.failed = true;
        return result;
    }

    static const char* kColumns[] = {"charging_data_ref",
                                     "invocation_sequence_number",
                                     "service_type",
                                     "operation",
                                     "subscriber_identifier",
                                     "nf_consumer_node_functionality",
                                     "rating_group",
                                     "granted_total_volume",
                                     "granted_service_specific_units",
                                     "used_total_volume",
                                     "reserved_cost",
                                     "reserved_cost_currency",
                                     "invocation_time_stamp",
                                     "recorded_at",
                                     "asn1_cdr"};
    const unsigned int column_count = mysql_num_fields(rows);

    std::vector<nlohmann::json> archived_rows;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(rows)) != nullptr) {
        nlohmann::json entry;
        for (unsigned int i = 0; i < column_count && i < std::size(kColumns); ++i) {
            entry[kColumns[i]] = row[i] != nullptr ? nlohmann::json(row[i]) : nlohmann::json();
        }
        archived_rows.push_back(std::move(entry));
    }
    mysql_free_result(rows);

    if (archived_rows.empty()) {
        return result; // nothing old enough; not an error
    }

    // Write the archive and make sure it is really on disk before deleting anything. A real
    // deployment points archive_dir at object storage (docs/DATA_MODEL.md's E4 assignment); this
    // writes newline-delimited JSON, which is what an object-store loader would ingest.
    std::error_code ec;
    std::filesystem::create_directories(archive_dir, ec);
    if (ec) {
        spdlog::error(
            "chf: CDR retention could not create archive dir {}: {}", archive_dir, ec.message());
        result.failed = true;
        return result;
    }
    const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    const std::string path = archive_dir + "/cdr-archive-" + std::to_string(stamp) + ".jsonl";
    {
        std::ofstream out(path, std::ios::binary);
        if (!out) {
            spdlog::error("chf: CDR retention could not open archive file {}", path);
            result.failed = true;
            return result;
        }
        for (const auto& entry : archived_rows) {
            out << entry.dump() << "\n";
        }
        out.flush();
        if (!out) {
            spdlog::error("chf: CDR retention failed writing archive {} -- deleting nothing", path);
            result.failed = true;
            return result;
        }
    }
    result.archived = static_cast<std::int64_t>(archived_rows.size());

    // Only now, with the archive written and flushed, delete. Same predicate as the SELECT: a row
    // that became old between the two statements is archived on the NEXT sweep rather than being
    // deleted unarchived by this one.
    const std::string del = "DELETE FROM cdr WHERE recorded_at < " + cutoff;
    if (mysql_real_query(conn_, del.c_str(), static_cast<unsigned long>(del.size())) != 0) {
        spdlog::error("chf: CDR retention DELETE failed after archiving {} row(s) to {}: {} -- the "
                      "archive is kept and the rows remain; the next sweep retries",
                      result.archived,
                      path,
                      mysql_error(conn_));
        drop_lost_connection_locked();
        result.failed = true;
        return result;
    }
    result.deleted = static_cast<std::int64_t>(mysql_affected_rows(conn_));
    spdlog::info("chf: CDR retention swept {} row(s) older than {} day(s) into {} and deleted {}",
                 result.archived,
                 retention_days,
                 path,
                 result.deleted);
    return result;
}

std::vector<std::int64_t> CdrWriter::detect_gaps(const std::string& charging_data_ref) {
    auto gaps = find_gaps({charging_data_ref});
    if (!gaps.has_value()) {
        spdlog::warn("chf: CDR gap-detection skipped for ChargingDataRef={} -- Doris cannot be "
                     "asked now",
                     charging_data_ref);
        return {};
    }
    const auto found = gaps->find(charging_data_ref);
    return found == gaps->end() ? std::vector<std::int64_t>{} : std::move(found->second);
}

std::optional<CdrWriter::Gaps>
CdrWriter::find_gaps(const std::vector<std::string>& charging_data_refs) {
    if (!enabled_) {
        return std::nullopt;
    }
    if (charging_data_refs.empty()) {
        return Gaps{};
    }
    // ADR-0668: the rows this writer still holds in its batch (ADR-0338) are not in Doris yet, so
    // without this the query below reported a sequence number that was merely unflushed as
    // missing -- a false "lost revenue" alarm, seen on the 10M-CDR E2E run. Flushing first makes
    // the check see everything this CHF has written.
    // ADR-0672: flush() also waits for batches other threads are still inserting.
    flush();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // ADR-0829, ADR-0861: rows Doris does not have yet would be reported as missing.
        if (holding_ || (journal_ && journal_->has_rows_only_on_disk())) {
            return std::nullopt;
        }
    }
    std::string query = "SELECT DISTINCT charging_data_ref, invocation_sequence_number FROM cdr "
                        "WHERE charging_data_ref IN (";
    for (std::size_t i = 0; i < charging_data_refs.size(); ++i) {
        query += (i == 0 ? "'" : ",'") + escape(charging_data_refs[i]) + "'";
    }
    query += ')';

    std::map<std::string, std::set<std::int64_t>> seen;
    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        if (!ensure_connected_locked()) {
            return std::nullopt;
        }
        if (mysql_real_query(conn_, query.c_str(), static_cast<unsigned long>(query.size())) != 0) {
            spdlog::warn("chf: CDR gap-detection query failed: {}", mysql_error(conn_));
            drop_lost_connection_locked();
            return std::nullopt;
        }
        MYSQL_RES* result = mysql_store_result(conn_);
        if (result == nullptr) {
            return std::nullopt;
        }
        MYSQL_ROW row;
        while ((row = mysql_fetch_row(result)) != nullptr) {
            if (row[0] != nullptr && row[1] != nullptr) {
                seen[row[0]].insert(std::stoll(row[1]));
            }
        }
        mysql_free_result(result);
    }

    Gaps gaps;
    for (const auto& [ref, numbers] : seen) {
        for (auto v = *numbers.begin(); v <= *numbers.rbegin(); ++v) {
            if (!numbers.contains(v)) {
                gaps[ref].push_back(v);
            }
        }
    }
    return gaps;
}

CdrGapChecker::CdrGapChecker(CdrWriter& writer, OnGap on_gap, std::chrono::milliseconds interval)
    : writer_(writer), on_gap_(std::move(on_gap)), interval_(interval), thread_([this] { run(); }) {
}

CdrGapChecker::~CdrGapChecker() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    thread_.join();
    if (!queued_.empty()) {
        spdlog::warn("chf: {} released session(s) not checked for missing CDRs at shutdown",
                     queued_.size());
    }
}

void CdrGapChecker::check(std::string charging_data_ref) {
    if (!writer_.is_connected()) { // this CHF writes no CDRs to Doris: nothing to compare
        return;
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    if (queued_.size() >= kMaxQueued) {
        queued_.pop_front();
        if (unchecked_++ % 10000 == 0) {
            spdlog::error("chf: {} released session(s) not checked for missing CDRs: too many wait "
                          "for Doris",
                          unchecked_);
        }
    }
    queued_.push_back(std::move(charging_data_ref));
}

void CdrGapChecker::run() {
    for (;;) {
        bool last = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, interval_, [this] { return stopping_; });
            last = stopping_;
        }
        while (check_queued()) {
        }
        if (last) {
            return;
        }
    }
}

bool CdrGapChecker::check_queued() {
    std::vector<std::string> refs;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto count = static_cast<std::ptrdiff_t>(std::min(queued_.size(), kRefsPerQuery));
        refs.assign(queued_.begin(), queued_.begin() + count);
        queued_.erase(queued_.begin(), queued_.begin() + count);
    }
    if (refs.empty()) {
        return false;
    }
    try {
        if (const auto gaps = writer_.find_gaps(refs)) {
            for (const auto& [ref, missing] : *gaps) {
                on_gap_(ref, missing);
            }
            return true;
        }
    } catch (const std::exception& e) {
        spdlog::error("chf: CDR gap-detection failed: {}", e.what());
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    queued_.insert(queued_.begin(), refs.begin(), refs.end());
    return false;
}

// ADR-0311: read CDRs back. See cdr.hpp for why only `Release` rows are returned.
std::vector<CdrRecord> CdrWriter::query(const CdrQuery& q) {
    flush(); // a bill must not miss the CDRs that still wait for their batch
    std::lock_guard<std::mutex> lock(conn_mutex_);
    std::vector<CdrRecord> out;
    if (!enabled_ || !ensure_connected_locked()) {
        return out;
    }

    std::ostringstream sql;
    sql << "SELECT charging_data_ref, invocation_sequence_number, service_type, operation, "
           "subscriber_identifier, nf_consumer_node_functionality, rating_group, "
           "granted_total_volume, granted_service_specific_units, used_total_volume, "
           "reserved_cost, reserved_cost_currency, UNIX_TIMESTAMP(invocation_time_stamp), "
           "serving_plmn, is_roaming FROM cdr WHERE operation IN ('Release', 'Event')";
    sql << " AND invocation_time_stamp >= '" << escape(q.period_start) << "'";
    sql << " AND invocation_time_stamp < '" << escape(q.period_end) << "'";
    if (q.subscriber_identifier.has_value()) {
        sql << " AND subscriber_identifier = '" << escape(*q.subscriber_identifier) << "'";
    }
    if (q.serving_plmn.has_value()) {
        sql << " AND serving_plmn = '" << escape(*q.serving_plmn) << "'";
    }
    if (q.is_roaming.has_value()) {
        sql << " AND is_roaming = " << (*q.is_roaming ? "TRUE" : "FALSE");
    }
    sql << " ORDER BY invocation_time_stamp";

    const auto statement = sql.str();
    if (mysql_real_query(conn_, statement.c_str(), statement.size()) != 0) {
        spdlog::warn("chf: CDR query failed: {}", mysql_error(conn_));
        drop_lost_connection_locked();
        return out;
    }
    MYSQL_RES* result = mysql_store_result(conn_);
    if (result == nullptr) {
        return out;
    }
    while (MYSQL_ROW row = mysql_fetch_row(result)) {
        CdrRecord record{};
        record.charging_data_ref = row[0] != nullptr ? row[0] : "";
        record.invocation_sequence_number = row[1] != nullptr ? std::stoll(row[1]) : 0;
        record.service_type = row[2] != nullptr ? row[2] : "";
        record.operation = row[3] != nullptr ? row[3] : "";
        record.subscriber_identifier = row[4] != nullptr ? row[4] : "";
        record.nf_consumer_node_functionality = row[5] != nullptr ? row[5] : "";
        if (row[6] != nullptr) {
            record.rating_group = std::stoll(row[6]);
        }
        if (row[7] != nullptr) {
            record.granted_total_volume = static_cast<std::uint64_t>(std::stoull(row[7]));
        }
        if (row[8] != nullptr) {
            record.granted_service_specific_units = static_cast<std::uint64_t>(std::stoull(row[8]));
        }
        if (row[9] != nullptr) {
            record.used_total_volume = static_cast<std::uint64_t>(std::stoull(row[9]));
        }
        if (row[10] != nullptr) {
            record.reserved_cost = std::stod(row[10]);
        }
        if (row[11] != nullptr) {
            record.reserved_cost_currency = row[11];
        }
        if (row[12] != nullptr) {
            record.invocation_time_stamp = static_cast<std::time_t>(std::stoll(row[12]));
        }
        record.serving_plmn = row[13] != nullptr ? row[13] : "";
        // Doris returns BOOLEAN as "0"/"1" over the MySQL protocol.
        record.is_roaming = row[14] != nullptr && std::string(row[14]) != "0";
        out.push_back(std::move(record));
    }
    mysql_free_result(result);
    return out;
}

} // namespace chf
