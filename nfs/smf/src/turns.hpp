#pragma once

#include <condition_variable>
#include <mutex>
#include <set>
#include <string>
#include <utility>

namespace smf {

// One at a time per key; the others wait. A request that is sent again while the first still runs
// then finds what the first one did (ADR-0962).
class Turns {
public:
    class Turn {
    public:
        Turn(Turns& turns, std::string key) : turns_(turns), key_(std::move(key)) {
            std::unique_lock lock(turns_.mutex_);
            turns_.ended_.wait(lock, [this] { return !turns_.running_.contains(key_); });
            turns_.running_.insert(key_);
        }
        ~Turn() {
            {
                const std::lock_guard lock(turns_.mutex_);
                turns_.running_.erase(key_);
            }
            turns_.ended_.notify_all();
        }
        Turn(const Turn&) = delete;
        Turn& operator=(const Turn&) = delete;

    private:
        Turns& turns_;
        std::string key_;
    };

private:
    std::mutex mutex_;
    std::condition_variable ended_;
    std::set<std::string> running_;
};

} // namespace smf
