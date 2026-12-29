#pragma once

// NWDAF's read side of the CHF feature store (ADR-0350) -- TS 23.288 6.2 data collection, for the
// one source this project already has: chf_features.subscriber_features in Doris.
//
// A small MySQL-protocol reader of NWDAF's own, not a reuse of CHF's CdrWriter: CLAUDE.md forbids
// one NF including another's private headers, and the two need different things anyway (CHF
// writes rows; this reads a day). Since ADR-0885 it also fills the feature tables from the charging
// records, with the queries of nfs/chf/*_extract.sql. Connection parameters come from
// config/nwdaf.json, never from literals (user mandate).

#include <atomic>
#include <cstdint>
#include <expected>
#include <mutex>
#include <string>
#include <vector>

#include "analytics.hpp"
#include "usage_model.hpp"

typedef struct st_mysql MYSQL;

namespace nwdaf {

struct FeatureStoreOptions {
    std::string host;
    std::uint16_t port = 0; // from config; a literal default here would be a hardcoded port
    std::string user;
    std::string password;
    std::string database;
    std::int64_t max_rows = 0; // upper bound per read, from config
};

class FeatureStore {
public:
    explicit FeatureStore(const FeatureStoreOptions& options);
    ~FeatureStore();
    FeatureStore(const FeatureStore&) = delete;
    FeatureStore& operator=(const FeatureStore&) = delete;

    // Connects again if the connection was lost (ADR-0829). Not thread-safe, like the reads.
    bool connected();

    // ADR-0948: ends the query under way, and all later ones fail at once. For the stop of the
    // process; the only member that another thread may call.
    void interrupt();

    // Every subscriber-day row for `date` (YYYY-MM-DD), bounded by max_rows; empty for a day with
    // no rows, which is a real state. A query error is returned, not thrown (REVIEW-5ae0ef1
    // RULE-02): the database's reason.
    std::expected<std::vector<FeatureRow>, std::string> read_day(const std::string& date);

    // The most recent feature_date present ("" when none), so an analytics request with no window
    // still has a real day to compute over. A query error as for read_day.
    std::expected<std::string, std::string> latest_date();

    // ADR-0885. Times are seconds since the epoch, on the database's clock.
    std::expected<std::int64_t, std::string> now();
    // Whether the last failed query was too much at once for the database's memory.
    bool short_of_memory() const { return short_of_memory_; }
    // One of `count` equal parts of the subscribers.
    struct Part {
        int number = 0;
        int count = 1;
    };
    // Charging records -> subscriber_usage, for the windows from `from` on. `cumulative`: the
    // volume of an Update record is a running total (the SMF's usage_reporting_mode).
    std::expected<void, std::string>
    refresh_usage(std::int64_t from, std::int64_t window_seconds, bool cumulative, Part part);
    // Charging records -> subscriber_features, for the days from that of `from` to today, or until
    // `running` clears.
    std::expected<void, std::string>
    refresh_days(std::int64_t from, bool cumulative, Part part, const std::atomic<bool>& running);
    // The start of the last window there is; 0: none.
    std::expected<std::int64_t, std::string> last_usage_window(std::int64_t window_seconds);
    // How many windows of use the series from `from` on have, of those that last `min_span` seconds
    // (see UsageQuery).
    std::expected<std::int64_t, std::string>
    count_usage(std::int64_t from, std::int64_t window_seconds, std::int64_t min_span);
    // Series with at least `min_octets` in a window from `active_from` on, with their windows from
    // `from` on. `first_start` looks back to `history_from`. The same `limit` series each time.
    struct UsageQuery {
        std::int64_t window_seconds = 0;
        std::int64_t history_from = 0;
        std::int64_t from = 0;
        std::int64_t active_from = 0;
        double min_octets = 1;
        std::int64_t limit = 0;
        // Only series whose first and last window are at least so many seconds apart. For training:
        // a subscriber with a single window gives nothing to learn from, and would take a place.
        std::int64_t min_span = 0;
    };
    std::expected<std::vector<UsageSeries>, std::string> read_usage(const UsageQuery& wanted);

private:
    void connect();
    // Runs a read; once more on a new connection if the old one was lost.
    bool query(const std::string& sql);
    std::expected<std::int64_t, std::string> read_number(const std::string& sql);
    void close();
    void close_if_lost();

    FeatureStoreOptions options_;
    MYSQL* conn_ = nullptr;
    std::int64_t max_rows_;
    bool short_of_memory_ = false;
    std::mutex socket_mutex_; // the socket is not closed while interrupt() uses it
    int socket_ = -1;         // of conn_; -1: none
    std::atomic<bool> interrupted_{false};
};

} // namespace nwdaf
