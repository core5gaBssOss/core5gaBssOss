#include "cdr_journal.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <sys/file.h>
#include <unistd.h>

namespace chf {

namespace {

constexpr const char* kSuffix = ".rows";

// "<length>\n<row>\n": the length and the closing newline show a row cut off by a crash.
std::string framed(const std::string& row) {
    return std::to_string(row.size()) + "\n" + row + "\n";
}

bool write_all(int fd, const std::string& bytes) {
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto n = ::write(fd, bytes.data() + done, bytes.size() - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

// The whole rows of `bytes`; `intact` is false when something follows them.
std::vector<std::string> parse(const std::string& bytes, bool& intact) {
    std::vector<std::string> rows;
    std::size_t at = 0;
    intact = true;
    while (at < bytes.size()) {
        const auto eol = bytes.find('\n', at);
        std::size_t length = 0;
        const auto* const first = bytes.data() + at;
        const auto* const last = bytes.data() + (eol == std::string::npos ? bytes.size() : eol);
        const auto parsed = std::from_chars(first, last, length);
        if (eol == std::string::npos || parsed.ec != std::errc{} || parsed.ptr != last ||
            length >= bytes.size() - eol - 1 || bytes[eol + 1 + length] != '\n') {
            intact = false;
            break;
        }
        rows.push_back(bytes.substr(eol + 1, length));
        at = eol + 1 + length + 1;
    }
    return rows;
}

} // namespace

CdrJournal::CdrJournal(std::filesystem::path dir, std::size_t segment_bytes)
    : dir_(std::move(dir)), segment_bytes_(segment_bytes) {
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    if (ec) {
        throw std::runtime_error("cannot create " + dir_.string() + ": " + ec.message());
    }
    // The rows name subscribers.
    std::filesystem::permissions(dir_, std::filesystem::perms::owner_all, ec);
    lock_fd_ = ::open((dir_ / "lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lock_fd_ < 0) {
        throw std::runtime_error("cannot write in " + dir_.string() + ": " + std::strerror(errno));
    }
    if (::flock(lock_fd_, LOCK_EX | LOCK_NB) != 0) {
        ::close(lock_fd_);
        throw std::runtime_error(dir_.string() + " is used by another CHF; each needs its own");
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir_, ec)) {
        const auto stem = entry.path().stem().string();
        std::uint64_t id = 0;
        const auto parsed = std::from_chars(stem.data(), stem.data() + stem.size(), id);
        if (entry.path().extension() == kSuffix && parsed.ec == std::errc{} &&
            parsed.ptr == stem.data() + stem.size() && id > 0) {
            segments_[id].only_on_disk = true;
            next_id_ = std::max(next_id_, id + 1);
        }
    }
    if (!segments_.empty()) {
        spdlog::warn("chf: {} CDR journal file(s) from before this start in {}, sending them to "
                     "Doris",
                     segments_.size(),
                     dir_.string());
    }
}

CdrJournal::~CdrJournal() {
    const std::lock_guard<std::mutex> lock(mutex_);
    close_segment_locked();
    ::close(lock_fd_);
}

std::filesystem::path CdrJournal::path(std::uint64_t id) const {
    // Zero-padded, so a listing is in order.
    const auto digits = std::to_string(id);
    return dir_ /
           (std::string(digits.size() < 12 ? 12 - digits.size() : 0, '0') + digits + kSuffix);
}

void CdrJournal::open_segment_locked() {
    fd_ = ::open(path(next_id_).c_str(), O_CREAT | O_EXCL | O_WRONLY | O_APPEND | O_CLOEXEC, 0600);
    if (fd_ >= 0) {
        active_ = next_id_++;
        active_bytes_ = 0;
        segments_[active_] = {};
    }
}

void CdrJournal::close_segment_locked() {
    if (fd_ < 0) {
        return;
    }
    ::fdatasync(fd_);
    ::close(fd_);
    fd_ = -1;
    const auto id = std::exchange(active_, 0);
    remove_if_done_locked(id);
}

void CdrJournal::remove_if_done_locked(std::uint64_t id) {
    const auto it = segments_.find(id);
    if (it != segments_.end() && it->second.in_memory == 0 && !it->second.only_on_disk) {
        std::error_code ec;
        std::filesystem::remove(path(id), ec);
        segments_.erase(it);
    }
}

std::uint64_t CdrJournal::append(const std::string& row) {
    const auto bytes = framed(row);
    const std::lock_guard<std::mutex> lock(mutex_);
    if (fd_ >= 0 && active_bytes_ >= segment_bytes_) {
        close_segment_locked();
    }
    if (fd_ < 0) {
        open_segment_locked();
    }
    if (fd_ < 0 || !write_all(fd_, bytes)) {
        if (not_written_++ % 10000 == 0) {
            spdlog::error("chf: cannot write the CDR journal in {}: {} -- {} CDR(s) held in memory "
                          "only so far",
                          dir_.string(),
                          std::strerror(errno),
                          not_written_);
        }
        if (fd_ >= 0) {
            // Part of a row may be in the file: nothing may follow it.
            if (::ftruncate(fd_, static_cast<off_t>(active_bytes_)) != 0) {
                close_segment_locked();
            }
        }
        return 0;
    }
    active_bytes_ += bytes.size();
    dirty_ = true;
    ++segments_[active_].in_memory;
    return active_;
}

void CdrJournal::done(std::uint64_t segment) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto it = segments_.find(segment);
    if (it == segments_.end() || it->second.in_memory == 0) {
        return;
    }
    if (--it->second.in_memory > 0) {
        return;
    }
    if (segment != active_) {
        remove_if_done_locked(segment);
    } else if (active_bytes_ >= segment_bytes_ / 16) {
        close_segment_locked(); // a quiet moment: start again with an empty file
    }
}

void CdrJournal::left_on_disk(std::uint64_t segment) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = segments_.find(segment); it != segments_.end()) {
        it->second.only_on_disk = true;
        if (it->second.in_memory > 0) {
            --it->second.in_memory;
        }
    }
}

void CdrJournal::sync() {
    int fd = -1;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!dirty_ || fd_ < 0) {
            return;
        }
        dirty_ = false;
        fd = ::fcntl(fd_, F_DUPFD_CLOEXEC, 0);
    }
    // Without the lock: a slow disk must not hold up charging requests.
    if (fd >= 0) {
        if (::fdatasync(fd) != 0) {
            spdlog::error("chf: fdatasync of the CDR journal failed: {}", std::strerror(errno));
        }
        ::close(fd);
    }
}

bool CdrJournal::has_rows_only_on_disk() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return std::any_of(segments_.begin(), segments_.end(), [](const auto& segment) {
        return segment.second.only_on_disk;
    });
}

std::optional<CdrJournal::Segment> CdrJournal::next_to_replay() {
    const std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [id, state] : segments_) {
        if (!state.only_on_disk || state.in_memory > 0) {
            continue;
        }
        const auto found = id;
        if (found == active_) {
            close_segment_locked();
        }
        std::ifstream in(path(found), std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(in), {}};
        if (!in.is_open() || in.bad()) {
            spdlog::error("chf: cannot read CDR journal file {}; it is left where it is and tried "
                          "again at the next start",
                          path(found).string());
            segments_.erase(found);
            return std::nullopt;
        }
        bool intact = true;
        Segment segment{found, parse(bytes, intact)};
        if (!intact) {
            // A row cut off by a crash was never answered; anything else needs a look.
            std::error_code ec;
            const auto kept = path(found).string() + ".damaged";
            std::filesystem::copy_file(
                path(found), kept, std::filesystem::copy_options::overwrite_existing, ec);
            spdlog::error("chf: CDR journal file {} ends in an incomplete row; {} whole row(s) are "
                          "sent, a copy is kept as {}",
                          path(found).string(),
                          segment.rows.size(),
                          kept);
        }
        return segment;
    }
    return std::nullopt;
}

void CdrJournal::replayed(std::uint64_t segment) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = segments_.find(segment); it != segments_.end()) {
        it->second.only_on_disk = false;
        remove_if_done_locked(segment);
    }
}

bool CdrJournal::refuse(const std::string& row) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const int fd =
        ::open((dir_ / "refused.sql").c_str(), O_CREAT | O_WRONLY | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    const bool written = write_all(fd, row + "\n") && ::fdatasync(fd) == 0;
    ::close(fd);
    return written;
}

} // namespace chf
