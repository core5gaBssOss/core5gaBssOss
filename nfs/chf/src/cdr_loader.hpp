#pragma once

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace chf {

struct CdrRecord;

// ADR-0892: a CDR as one line of JSON, with the names of the `cdr` table's columns. This is what
// waits in memory and in the journal.
std::string cdr_row(const CdrRecord& record);
bool is_json_row(std::string_view row); // else it is a VALUES tuple of a CHF before ADR-0892
// The columns, and the row as a VALUES tuple for them.
extern const char* const kCdrColumns;
std::string cdr_tuple(const std::string& row);
std::string sql_escape(const std::string& value);

// ADR-0892: Doris' Stream Load: rows over HTTP to a backend, without the SQL planner. Each request
// names the days of its rows; without them Doris prepares every tablet of every day.
// Thread-safe; loads of several threads run at the same time.
class CdrLoader {
public:
    // `urls`: http(s)://<backend>:<port>, used in turn; one that does not answer is passed over.
    CdrLoader(std::vector<std::string> urls,
              std::string database,
              std::string user,
              std::string password);
    ~CdrLoader();
    CdrLoader(const CdrLoader&) = delete;
    CdrLoader& operator=(const CdrLoader&) = delete;

    // Stored: all rows are in Doris and can be read. BadRow: it took none because of a row or a day
    // that it has no partition for. NoAnswer: unknown, send them again (the table's key replaces a
    // row by itself).
    enum class Result { Stored, BadRow, Refused, NoAnswer };
    Result load(const std::vector<std::string_view>& rows);

private:
    struct Connection;
    std::unique_ptr<Connection> take();
    void give_back(std::unique_ptr<Connection> connection);

    std::vector<std::string> urls_;
    std::string login_;
    std::mutex mutex_; // next_, idle_
    std::size_t next_ = 0;
    std::vector<std::unique_ptr<Connection>> idle_;
};

} // namespace chf
