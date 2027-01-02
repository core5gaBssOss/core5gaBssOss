#pragma once

// ADR-1114: rows that a function writes into a business table of its own (writer "function",
// ADR-1112), for operators to look at. Written on a thread of its own, so nothing waits for
// PostgreSQL; when it is away for long, the oldest rows that wait are lost and counted.

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <pqxx/pqxx>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "nf_config/pg_connection.hpp"

namespace nf_config {

class TableLog {
public:
    // Rows whose column `time_column` is older than `keep` are deleted, once a minute.
    TableLog(std::string conninfo,
             std::string function,
             std::string table,
             std::string time_column,
             std::chrono::hours keep,
             std::size_t most_waiting = 10000)
        : conninfo_(std::move(conninfo)), function_(std::move(function)), table_(std::move(table)),
          time_column_(std::move(time_column)), keep_(keep), most_waiting_(most_waiting),
          writer_([this](const std::stop_token& stop) { run(stop); }) {}

    // The names of the members are those of the columns; a column without one stays empty.
    void add(nlohmann::json row) {
        {
            const std::lock_guard lock(mutex_);
            waiting_.push_back(std::move(row));
            if (waiting_.size() > most_waiting_) {
                waiting_.pop_front();
                ++lost_;
            }
        }
        wake_.notify_one();
    }

    std::size_t lost() const {
        const std::lock_guard lock(mutex_);
        return lost_;
    }

private:
    void run(const std::stop_token& stop) {
        std::optional<PgConnection> connection;
        bool good = true;
        auto clean_at = std::chrono::steady_clock::now();
        while (true) {
            std::deque<nlohmann::json> rows;
            {
                std::unique_lock lock(mutex_);
                wake_.wait_for(lock, stop, std::chrono::seconds(good ? 10 : 2), [this, good] {
                    return good && !waiting_.empty();
                });
                const auto some = std::min<std::size_t>(waiting_.size(), 500);
                rows.assign(waiting_.begin(), waiting_.begin() + static_cast<std::ptrdiff_t>(some));
                waiting_.erase(waiting_.begin(),
                               waiting_.begin() + static_cast<std::ptrdiff_t>(some));
            }
            const bool clean = std::chrono::steady_clock::now() >= clean_at;
            if (!rows.empty() || clean) {
                good = write(connection, rows, clean, good);
                if (good && clean) {
                    clean_at = std::chrono::steady_clock::now() + std::chrono::minutes(1);
                }
                if (!good) { // again, in their order
                    const std::lock_guard lock(mutex_);
                    waiting_.insert(waiting_.begin(), rows.begin(), rows.end());
                }
            }
            if (stop.stop_requested()) {
                const std::lock_guard lock(mutex_);
                if (!good || waiting_.empty()) {
                    return;
                }
            }
        }
    }

    bool write(std::optional<PgConnection>& connection,
               const std::deque<nlohmann::json>& rows,
               bool clean,
               bool good) {
        try {
            if (!connection) {
                connection.emplace(conninfo_);
            }
            pqxx::work txn(connection->live());
            auto schema = function_;
            std::ranges::replace(schema, '-', '_');
            const auto at = txn.quote_name(schema) + "." + txn.quote_name(table_);
            for (const auto& row : rows) {
                std::string columns;
                for (const auto& [name, value] : row.items()) {
                    columns += (columns.empty() ? "" : ", ") + txn.quote_name(name);
                }
                try { // one that does not fit does not take the others with it
                    pqxx::subtransaction one(txn);
                    // A row that was written before the answer got lost is not written twice.
                    one.exec("INSERT INTO " + at + " (" + columns + ") SELECT " + columns +
                                 " FROM jsonb_populate_record(NULL::" + at +
                                 ", $1::jsonb) ON CONFLICT DO NOTHING",
                             pqxx::params{row.dump(
                                 -1, ' ', false, nlohmann::json::error_handler_t::replace)});
                    one.commit();
                } catch (const pqxx::data_exception& e) {
                    spdlog::error("{}: a row does not fit in {}: {}", function_, table_, e.what());
                } catch (const pqxx::integrity_constraint_violation& e) {
                    spdlog::error("{}: a row does not fit in {}: {}", function_, table_, e.what());
                }
            }
            if (clean) {
                txn.exec("DELETE FROM " + at + " WHERE " + txn.quote_name(time_column_) +
                             " < now() - $1::bigint * interval '1 hour'",
                         pqxx::params{static_cast<long long>(keep_.count())});
            }
            txn.commit();
            if (!good) {
                spdlog::info("{}: the table {} can be written again", function_, table_);
            }
            return true;
        } catch (const std::exception& e) {
            if (good) {
                spdlog::error(
                    "{}: the table {} cannot be written: {}", function_, table_, e.what());
            }
            connection.reset();
            return false;
        }
    }

    std::string conninfo_, function_, table_, time_column_;
    std::chrono::hours keep_;
    std::size_t most_waiting_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::deque<nlohmann::json> waiting_;
    std::size_t lost_ = 0;
    std::jthread writer_; // the last one: it uses the others
};

} // namespace nf_config
