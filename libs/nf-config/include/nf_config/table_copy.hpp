#pragma once

// ADR-1112: a function's own copy of one of its business tables, which operators edit on the
// console. It looks every two seconds whether the table changed, and reads it again if so. Without
// PostgreSQL it goes on with the rows that it has.

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <pqxx/pqxx>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "nf_config/pg_connection.hpp"

namespace nf_config {

class TableCopy {
public:
    using Take = std::function<void(const std::vector<nlohmann::json>&)>;

    // `take` runs on a thread of its own, first when the rows were read for the first time. When it
    // throws, the rows before stay in use.
    TableCopy(std::string conninfo,
              std::string function,
              std::string table,
              Take take,
              std::chrono::milliseconds every = std::chrono::seconds(2))
        : conninfo_(std::move(conninfo)), function_(std::move(function)), table_(std::move(table)),
          take_(std::move(take)), every_(every),
          reader_([this](const std::stop_token& stop) { run(stop); }) {}

    // Were the rows read at least once?
    bool ready() const { return ready_; }

private:
    void run(const std::stop_token& stop) {
        bool good = true;
        std::optional<PgConnection> connection;
        std::mutex mutex;
        std::condition_variable_any wake;
        while (!stop.stop_requested()) {
            try {
                if (!connection) {
                    connection.emplace(conninfo_);
                }
                read(connection->live());
                if (!good) {
                    spdlog::info("{}: the table {} answers again", function_, table_);
                }
                good = true;
            } catch (const std::exception& e) {
                if (good) {
                    spdlog::error(
                        "{}: the table {} cannot be read: {}", function_, table_, e.what());
                }
                good = false;
                connection.reset();
            }
            std::unique_lock lock(mutex);
            wake.wait_for(lock, stop, every_, [] { return false; });
        }
    }

    void read(pqxx::connection& connection) {
        // One picture of the version and the rows, also while somebody writes.
        pqxx::transaction<pqxx::isolation_level::repeatable_read, pqxx::write_policy::read_only>
            txn(connection);
        const auto version = txn.exec("SELECT version FROM common.table_version"
                                      " WHERE function = $1 AND table_name = $2",
                                      pqxx::params{function_, table_})
                                 .one_field()
                                 .as<std::int64_t>();
        if (version_ == version) {
            return;
        }
        auto schema = function_;
        std::ranges::replace(schema, '-', '_');
        std::vector<nlohmann::json> rows;
        for (const auto& row : txn.exec("SELECT to_jsonb(t)::text FROM " + txn.quote_name(schema) +
                                        "." + txn.quote_name(table_) + " t")) {
            rows.push_back(nlohmann::json::parse(row[0].as<std::string>()));
        }
        version_ = version; // rows that are refused are not read again and again
        take_(rows);
        ready_ = true;
        spdlog::info("{}: {} rows in the table {}", function_, rows.size(), table_);
    }

    std::string conninfo_, function_, table_;
    Take take_;
    std::chrono::milliseconds every_;
    std::optional<std::int64_t> version_;
    std::atomic<bool> ready_ = false;
    std::jthread reader_; // the last one: it uses the others
};

} // namespace nf_config
