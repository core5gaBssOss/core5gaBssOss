#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// ADR-0668: runs the SMF's N40 charging work for usage reports in order per ChargingDataRef and in
// parallel across ChargingDataRefs.
//
// Before, every Sx Session Report started its own detached thread. Two reports for one session
// then raced each other:
// - their Nchf_ConvergedCharging_Update requests reached the CHF out of invocationSequenceNumber
//   order (seen on the 10M-CDR E2E run as spurious "CDR sequence gap" alarms);
// - an older Update's response could re-arm the URR after a newer one, putting back a threshold
//   that the session's volume had already passed, so the UPF reported again almost at once.
//
// A ChargingDataRef always hashes to the same worker, and a worker runs its tasks one at a time in
// arrival order. The task itself allocates the invocationSequenceNumber when it runs, so numbers
// follow send order. wait_idle() lets a session's Release go after its queued Updates.
//
// Bounded: each worker holds at most `max_queued_per_worker` tasks; enqueue() refuses beyond that
// and the caller logs it. A resource limit, not a 3GPP value.
namespace smf {

class ChargingUpdateQueue {
public:
    ChargingUpdateQueue(std::size_t workers, std::size_t max_queued_per_worker)
        : max_queued_(max_queued_per_worker), shards_(workers == 0 ? 1 : workers) {
        for (auto& shard : shards_) {
            shard.thread = std::thread([this, &shard] { run(shard); });
        }
    }

    ~ChargingUpdateQueue() { close(); }

    // Refuses every later enqueue (it returns false), lets the workers drain what is queued, and
    // joins them. Idempotent; call it from one thread. ADR-0789: main() closes the queues while
    // their producer (the PFCP receive thread) is still running, then stops that producer, so no
    // enqueue can reach a queue being destroyed (TSan, train 3).
    void close() {
        for (auto& shard : shards_) {
            {
                std::lock_guard<std::mutex> lock(shard.mutex);
                shard.stopping = true;
            }
            shard.cv.notify_all();
        }
        for (auto& shard : shards_) {
            if (shard.thread.joinable()) {
                shard.thread.join();
            }
        }
    }

    ChargingUpdateQueue(const ChargingUpdateQueue&) = delete;
    ChargingUpdateQueue& operator=(const ChargingUpdateQueue&) = delete;

    // False when this key's worker already holds max_queued_per_worker tasks, or after close()
    // (the task is not run).
    bool enqueue(const std::string& key, std::function<void()> task) {
        auto& shard = shards_[std::hash<std::string>{}(key) % shards_.size()];
        {
            std::lock_guard<std::mutex> lock(shard.mutex);
            if (shard.stopping || shard.tasks.size() >= max_queued_) {
                return false;
            }
            {
                std::lock_guard<std::mutex> pending_lock(pending_mutex_);
                ++pending_[key];
            }
            shard.tasks.emplace_back(key, std::move(task));
        }
        shard.cv.notify_one();
        return true;
    }

    // Waits until no task for `key` is queued or running, or `timeout` passes. True if idle.
    bool wait_idle(const std::string& key, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(pending_mutex_);
        return pending_cv_.wait_for(lock, timeout, [&] { return !pending_.contains(key); });
    }

    std::size_t workers() const { return shards_.size(); }

private:
    struct Shard {
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<std::pair<std::string, std::function<void()>>> tasks;
        bool stopping = false;
        std::thread thread;
    };

    void run(Shard& shard) {
        for (;;) {
            std::pair<std::string, std::function<void()>> item;
            {
                std::unique_lock<std::mutex> lock(shard.mutex);
                shard.cv.wait(lock, [&] { return shard.stopping || !shard.tasks.empty(); });
                if (shard.tasks.empty()) {
                    return; // stopping, and nothing left
                }
                item = std::move(shard.tasks.front());
                shard.tasks.pop_front();
            }
            try {
                item.second();
            } catch (...) {
                // A task's own failure must not stop the worker (and with it every session hashed
                // here); the tasks log their own errors.
            }
            {
                std::lock_guard<std::mutex> lock(pending_mutex_);
                if (auto it = pending_.find(item.first);
                    it != pending_.end() && --it->second == 0) {
                    pending_.erase(it);
                }
            }
            pending_cv_.notify_all();
        }
    }

    const std::size_t max_queued_;
    std::vector<Shard> shards_;
    std::mutex pending_mutex_;
    std::condition_variable pending_cv_;
    std::unordered_map<std::string, std::size_t> pending_;
};

} // namespace smf
