#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace chf {

// ADR-0861: CDR rows on disk until Doris has them, so a CHF that is killed during a Doris outage
// loses none. Rows go into segment files; a segment is deleted once all its rows are stored. A row
// may be sent to Doris twice (the CHF died between the INSERT and the deletion): the `cdr` table's
// UNIQUE KEY replaces it by itself.
//
// A row is handed to the kernel before append() returns, so it survives the death of the process.
// sync() makes it survive the death of the host.
//
// Thread-safe.
class CdrJournal {
public:
    // Takes the directory for itself (created if missing, mode 0700) and finds the segments an
    // earlier CHF left. Throws std::runtime_error when it cannot, or when another CHF has it.
    explicit CdrJournal(std::filesystem::path dir, std::size_t segment_bytes = 16U << 20U);
    ~CdrJournal();
    CdrJournal(const CdrJournal&) = delete;
    CdrJournal& operator=(const CdrJournal&) = delete;

    // The segment the row is in; 0 when it could not be written (disk full), logged.
    std::uint64_t append(const std::string& row);
    // The row needs no journal any more: Doris has it, or it is in the refused file.
    void done(std::uint64_t segment);
    // The row was dropped from memory and is only here now.
    void left_on_disk(std::uint64_t segment);
    void sync();

    // The oldest segment with rows that are only on disk, and its rows.
    struct Segment {
        std::uint64_t id = 0;
        std::vector<std::string> rows;
    };
    std::optional<Segment> next_to_replay();
    void replayed(std::uint64_t segment);
    bool has_rows_only_on_disk();

    // Keeps a row Doris refuses for good, in refused.sql, for an operator to repair.
    bool refuse(const std::string& row);

private:
    struct State {
        std::size_t in_memory = 0; // rows the writer still holds and will report as done
        bool only_on_disk = false; // has rows nobody holds in memory
    };
    std::filesystem::path path(std::uint64_t id) const;
    void open_segment_locked();
    void close_segment_locked();
    void remove_if_done_locked(std::uint64_t id);

    std::filesystem::path dir_;
    std::size_t segment_bytes_;
    std::mutex mutex_;
    int lock_fd_ = -1;
    int fd_ = -1; // the segment being written
    std::uint64_t active_ = 0;
    std::uint64_t next_id_ = 1;
    std::size_t active_bytes_ = 0;
    bool dirty_ = false;
    std::uint64_t not_written_ = 0;
    std::map<std::uint64_t, State> segments_;
};

} // namespace chf
