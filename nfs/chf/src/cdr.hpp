#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <mysql.h>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Private to nfs/chf -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule.
//
// P4.4/ADR-0058: CDF (Charging Data Function, TS 32.240/32.296) -- real CDR generation, per
// CHARGING_PROMPT.md's P4.4 real requirements ("duplicate detection, gap detection...mandatory").
// See ../schema.doris.sql's own header for the full, honest disclosure of what this is NOT (a
// conformant TS 32.298 CDR -- that spec isn't vendored) and what it IS (a real, working usage
// record built entirely from TS 32.291 fields already confirmed and flowing through this file).
//
// ADR-0192: CDR storage is Apache Doris (that ADR records the migration, the governance concern
// that drove it, and the full engine comparison). Doris speaks the real MySQL wire protocol, so
// this uses `libmariadb`'s own real, plain C client API (`MYSQL*`,
// `mysql_real_query`/`mysql_real_escape_string`, `mysql_store_result`/`mysql_fetch_row`) --
// deliberately NOT the also-real `mariadb-connector-cpp` package, whose own C++ API mirrors
// JDBC's class shape (`Connection`/`PreparedStatement`/`ResultSet`) -- explicit, user-directed:
// no Java-flavored API surface anywhere in this project's own C/C++ code, even where the
// underlying library has zero actual Java/JVM dependency. Plain `mysql_real_query` with
// `mysql_real_escape_string`-escaped values (not prepared statements) is used deliberately: OLAP
// engines like Doris are not optimized for high-frequency single-row prepared-statement execution
// the way OLTP engines are, and this project's own CDR write is a single-row-at-a-time real-time
// path, not a batch loader -- escaped plain SQL is the real, idiomatic choice here, not a
// shortcut.
//
// Real bug found via live verification, not caught by reasoning alone (this project's own prior
// finding, ADR-0058, still true after the ADR-0192 migration): a database client's own connect
// call can fail at construction/startup, and that failure must never be able to crash or block
// the higher-priority real-time charging/balance-reservation path this same file already treats
// as best-effort at the per-write level (see `write()`'s own comment). `CdrWriter`'s constructor
// catches connection failure and degrades to a real, logged "CDR generation disabled" state --
// `write()`/`detect_gaps()` become safe no-ops (with a warning) rather than every call site
// needing its own null-check.

namespace chf {

struct CdrRecord {
    std::string charging_data_ref;
    std::int64_t invocation_sequence_number = 0;
    std::string service_type; // "ConvergedCharging" | "OfflineOnlyCharging" (project-internal)
    std::string operation;    // "Create" | "Update" | "Release" (project-internal)
    std::string subscriber_identifier;
    std::string nf_consumer_node_functionality;
    // Gap-closure (task #108, ADR-0089): this CHF instance's own UUID -- real TS 32.298 field
    // [1] `recordingNetworkFunctionID` needs it. Not used by the pre-existing Doris columns
    // below (unaffected); read only by cdr_asn1.cpp's own encode_chf_cdr.
    std::string recording_network_function_id;
    std::optional<std::int64_t> rating_group;
    std::optional<std::uint64_t> granted_total_volume;
    std::optional<std::uint64_t> granted_service_specific_units;
    std::optional<std::uint64_t> used_total_volume;
    std::optional<double> reserved_cost;
    std::optional<std::string> reserved_cost_currency;
    // ADR-0344: which of TS 32.291's twenty-five charging-information blocks this record came
    // from, and the block itself. Empty type means the request carried none, which is a real state
    // (a bare charging request) rather than an error.
    std::string charging_information_type;
    std::string service_charging_information; // the block, as JSON
    std::time_t invocation_time_stamp = 0;
    // ADR-0311: who served this usage, and whether that made it roaming. Both come from the
    // attributes ADR-0303/ADR-0305 already collect off the real TS 32.291 request -- this is the
    // first time they are PERSISTED, which is what makes a roaming CDR findable later.
    std::string serving_plmn; // "<mcc>-<mnc>", empty when the request carried none
    bool is_roaming = false;
};

// Real connection parameters for Doris's own FE MySQL-protocol query port (default 9030, real
// port confirmed from apache/doris's own official all-in-one Docker image docs -- ADR-0192).
struct DorisOptions {
    // ADR-0338: rows buffered before a multi-row INSERT is issued. 1 = every write goes to Doris
    // immediately, which is the behaviour every deployment has had until now and remains the
    // DEFAULT. Values > 1 trade durability for throughput and must be chosen deliberately -- see
    // CdrWriter::write's own comment for exactly what is at risk.
    // ADR-0889: 0 = automatic, kBatchWithJournal with a journal and 1 without. The CHF's default.
    int batch_size = 1;
    // Maximum time a buffered row may wait before being flushed regardless of batch fullness, so
    // a quiet period cannot strand a CDR in memory indefinitely.
    int flush_interval_ms = 1000;
    // ADR-0829: rows kept in memory while Doris is away; past this the oldest are lost.
    int outage_buffer_rows = 200000;
    // ADR-0861: where rows are also kept on disk until Doris has them; empty = memory only.
    std::string journal_dir;
    // ADR-0892: Doris backends (http://<host>:8040) that take the CDRs by Stream Load, in turn.
    // Empty: by INSERT over the connection below, which is slower.
    std::vector<std::string> load_urls;
    std::string host;
    std::uint16_t port = 0; // set from config (doris_port); a literal default here would be a
                            // hardcoded port waiting for a caller that forgets to set it
    std::string user;
    std::string password;
    std::string database;

    // ADR-0355: the event bus. `event_bus_brokers` empty keeps today's behaviour exactly. When
    // set, every CDR is also published to Kafka. `direct_insert` false makes the bus the ONLY
    // sink -- Doris then receives rows through its Routine Load from the topic (see
    // routine_load.doris.sql) rather than from this process. Defaults are chosen so that a
    // deployment that has not opted in changes nothing.
    std::string event_bus_brokers;
    std::string event_bus_topic = "chf.cdr";
    int event_bus_flush_timeout_ms = 0;
    bool direct_insert = true;
};

class CdrEventProducer;
class CdrJournal;
class CdrLoader;

class CdrWriter {
public:
    static constexpr int kBatchWithJournal = 500;

    explicit CdrWriter(const DorisOptions& options);
    ~CdrWriter();
    CdrWriter(const CdrWriter&) = delete;
    CdrWriter& operator=(const CdrWriter&) = delete;

    // Real INSERT into Doris's `cdr` table (schema: ../schema.doris.sql). `MYSQL*` is not
    // documented as thread-safe for concurrent use from multiple threads the way
    // `sw::redis::Redis` is (confirmed when nfs/chf's Redis stores were built, ADR-0055). Real
    // concurrency requirement carried over unchanged from the pre-migration version
    // (P4.5/ADR-0060 Stage 3): `mutex_` serializes CHF's HTTP io_context thread and the Diameter
    // Gy CCR path's own dedicated thread, both sharing this one connection.
    void write(const CdrRecord& record);

    // Real gap detection (CHARGING_PROMPT.md's own explicit P4.4 requirement): queries every
    // invocation_sequence_number recorded for charging_data_ref, and returns the list of missing
    // values in the contiguous range [min_seen, max_seen] -- e.g. sequences {1,2,4,5} returns
    // {3}. Returns an empty vector if fewer than 2 distinct sequence numbers exist (no range to
    // have a gap in) or no gap is found.
    std::vector<std::int64_t> detect_gaps(const std::string& charging_data_ref);

    // ADR-0858: the same check for many sessions with one query. Only sessions with a gap are in
    // the result; nullopt when Doris cannot be asked now (away, or rows are held for it).
    using Gaps = std::map<std::string, std::vector<std::int64_t>>;
    std::optional<Gaps> find_gaps(const std::vector<std::string>& charging_data_refs);

    // ADR-0311: the query both billing and roaming settlement were missing.
    //
    // Before this, `CdrWriter` could only INSERT, count sequence gaps, and sweep old rows. Nothing
    // could read a CDR back, which is why `billing::run_bill` had no way to obtain line items and
    // why TAP OUT had no way to select a partner's usage -- both were disclosed as "nothing
    // selects the rows" in ADR-0306 and ADR-0310.
    //
    // Only `Release` rows, and the `Event` rows of one-time events (ADR-0848), are returned. A
    // session writes Create/Update/Release rows and the reserved cost accumulates across them;
    // billing every row would charge a session several times over. Release is the row that closes a
    // session, so it is the one a bill or a TAP batch is built from -- stated here because it is
    // the difference between a correct invoice and a multiplied one.
    struct CdrQuery {
        std::string period_start;                         // "YYYY-MM-DD HH:MM:SS", inclusive
        std::string period_end;                           // exclusive
        std::optional<std::string> subscriber_identifier; // for a bill run
        std::optional<std::string> serving_plmn;          // for a TAP OUT batch
        std::optional<bool> is_roaming;
    };
    std::vector<CdrRecord> query(const CdrQuery& q);

    // ADR-0338: force any buffered rows out now. Called by the destructor and by the retention
    // sweep; exposed because a caller that is about to read its own writes needs them visible.
    // Returns the number of rows flushed.
    // ADR-0829: while Doris is away the rows stay held; `now` tries once more without waiting.
    std::size_t flush(bool now = false);

    // P14 (ADR-0283): retention-driven archival. Archives every `cdr` row older than
    // `retention_days` into `archive_dir` as newline-delimited JSON, then deletes ONLY the rows it
    // successfully archived.
    //
    // Order is the whole design. These are billing records: deleting one that was not archived
    // destroys revenue evidence, so nothing is deleted until its archive file is written and
    // flushed. A failed archive means nothing is deleted this cycle and the sweep is retried next
    // time -- data kept twice is a storage cost, data deleted once is gone.
    //
    // Returns the number of rows archived-and-deleted. 0 with no error means nothing was old
    // enough. retention_days <= 0 disables the sweep entirely (the default).
    struct RetentionResult {
        std::int64_t archived = 0;
        std::int64_t deleted = 0;
        bool failed = false;
    };
    RetentionResult apply_retention(int retention_days, const std::string& archive_dir);

    // True if the constructor connected successfully. False means CDR generation is disabled for
    // this process's lifetime (see this file's own header) -- callers use this only for an
    // accurate startup log line, not as a precondition check before write()/detect_gaps(), which
    // are already safe to call regardless.
    bool is_connected() const { return enabled_; }

    // As in force, which differs from the options when those say "automatic".
    int batch_size() const { return batch_size_; }
    std::chrono::milliseconds flush_interval() const { return flush_interval_; }

    // ADR-0355: how many events the bus has acknowledged / failed, for a status line and tests.
    std::uint64_t events_delivered() const;
    std::uint64_t events_failed() const;

private:
    std::unique_ptr<CdrEventProducer> events_; // ADR-0355; null when the bus is not configured
    bool direct_insert_ = true;
    int events_flush_timeout_ms_ = 0;
    std::mutex mutex_;
    // nullptr if construction failed to connect -- see this file's own header for why that's a
    // real, deliberate degraded state, not an error CdrWriter itself surfaces to its caller.
    // Raw MYSQL* (libmariadb's own C handle type, not RAII-wrappable via unique_ptr without a
    // custom deleter) -- freed explicitly in the destructor via mysql_close(), the real, correct
    // C-API cleanup call, same "own the raw C handle, free it in our own dtor" pattern this
    // project already uses for other C libraries.
    MYSQL* conn_ = nullptr;

    // ADR-0829: surviving a Doris restart. conn_ and next_connect_ are guarded by conn_mutex_.
    bool enabled_ = false; // the constructor reached Doris; never changes after it
    DorisOptions link_;
    std::chrono::steady_clock::time_point next_connect_{};
    bool ensure_connected_locked();
    bool drop_lost_connection_locked();
    // ADR-0861: with the journal segment each row is also in (0 = none).
    struct Row {
        std::string values; // cdr_row()
        std::uint64_t segment = 0;
        explicit operator std::string_view() const { return values; }
    };
    // Partial: Doris said OK but loaded fewer rows than sent.
    enum class Insert { Stored, NoConnection, Refused, Partial };
    Insert insert_rows(const std::vector<Row>& rows);
    // By halves, down to the bad row. False when the connection went away; the rows from `at` on
    // are not done.
    bool insert_in_parts(const std::vector<Row>& rows, std::size_t& at, std::size_t& stored);
    static constexpr std::chrono::seconds kRetryInterval{1};
    static constexpr std::size_t kRowsPerInsert = 500; // at least this many held rows at once
    static constexpr std::size_t kRowsPerLoad = 5000;  // the same with Stream Load
    std::size_t rows_per_request_ = kRowsPerInsert;
    std::unique_ptr<CdrLoader> loader_; // null without load_urls
    // Doris' frontend answers before its backends do after a restart, so a refused batch is tried
    // again for this many retries (about 5 minutes) before its rows are tried in parts.
    static constexpr int kMaxRefusals = 300;
    // Guarded by mutex_.
    std::size_t max_held_rows_ = 1;
    bool holding_ = false; // the last INSERT did not go through
    int refusals_ = 0;
    std::uint64_t dropped_ = 0;
    std::chrono::steady_clock::time_point next_try_{};

    // ADR-0338: batching state. `pending_` holds fully-rendered rows, not CdrRecords --
    // rendering (including BER encoding) happens at write() time so a flush is a string join
    // rather than a second pass over the records, and so a record's escaping uses the connection
    // it was written against.
    int batch_size_ = 1;
    std::chrono::milliseconds flush_interval_{1000};
    std::deque<Row> pending_;
    std::unique_ptr<CdrJournal> journal_; // null without journal_dir
    int replay_refusals_ = 0;             // flusher thread only
    // Sends what is only in the journal: left by an earlier CHF, or past the memory buffer.
    void replay_journal();
    bool stopping();
    // A row Doris refuses for good: into the journal's refused file, or lost and logged.
    void refuse(const std::string& row);
    std::chrono::steady_clock::time_point last_flush_ = std::chrono::steady_clock::now();

    // ADR-0458: the flush interval must hold with NO traffic too. write() only checks it when the
    // next CDR arrives, so on an idle CHF the last partial batch used to sit here indefinitely --
    // billing records lost on a kill. This thread (batching only) flushes an overdue batch.
    std::condition_variable flusher_cv_;
    bool stopping_ = false;
    std::thread flusher_;
    std::jthread syncer_;

    // ADR-0672: takes the pending batch under mutex_ and inserts it under conn_mutex_ only, so
    // writers keep appending while it is in Doris. Caller must hold neither lock.
    // ADR-0961: under traffic there are new rows after each request, so it never goes on until none
    // is left: one request, or all rows that wait at the time of the call.
    enum class Flush { OneRequest, All, AllNow /* also while Doris is away */ };
    std::size_t flush_pending(Flush how);
    // ADR-0672 addendum: past this many batches buffered (Doris not keeping up), a writer flushes
    // itself instead of only waking the flusher. A memory bound, not a 3GPP value.
    static constexpr std::size_t kBackpressureBatches = 10;
    // ADR-0672: serializes every use of conn_ (inserts, gap checks, retention, queries). mutex_
    // guards only the batch (pending_, last_flush_, in_flight_, stopping_). Never take mutex_
    // while holding conn_mutex_.
    std::mutex conn_mutex_;
    std::size_t in_flight_ = 0; // batches taken from pending_ and not yet inserted
    std::condition_variable drained_cv_;
};

// ADR-0858: checks released sessions for missing CDRs on its own thread. The check flushes to Doris
// and queries it, so doing it inside a Release made the consumer wait for Doris.
class CdrGapChecker {
public:
    using OnGap =
        std::function<void(const std::string& charging_data_ref, const std::vector<std::int64_t>&)>;
    // ADR-0965: once per `interval`, sessions released by then. Each check sends the waiting CDRs
    // to Doris first, so an interval below the writer's flush interval makes that one pointless.
    // `on_gap` runs on the checker's thread. `writer` and what `on_gap` uses must outlive this.
    CdrGapChecker(CdrWriter& writer,
                  OnGap on_gap,
                  std::chrono::milliseconds interval = std::chrono::seconds(1));
    // Checks what is still queued, once.
    ~CdrGapChecker();
    CdrGapChecker(const CdrGapChecker&) = delete;
    CdrGapChecker& operator=(const CdrGapChecker&) = delete;

    // Call after the session's last CDR was written. Never waits for Doris.
    void check(std::string charging_data_ref);

private:
    void run();
    // How many of the first `most` were checked; 0: Doris cannot be asked now, they stay queued.
    std::size_t check_queued(std::size_t most);

    static constexpr std::size_t kRefsPerQuery = 500;
    static constexpr std::size_t kMaxQueued = 200000; // a memory bound while Doris is away

    CdrWriter& writer_;
    OnGap on_gap_;
    std::chrono::milliseconds interval_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::string> queued_;
    std::uint64_t unchecked_ = 0;
    bool stopping_ = false;
    std::thread thread_; // last: it uses the members above
};

} // namespace chf
