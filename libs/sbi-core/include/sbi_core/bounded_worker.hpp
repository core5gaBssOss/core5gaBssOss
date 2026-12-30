// One background thread running queued jobs in order, with a bounded queue (REVIEW-5ae0ef1 SUS-02
// class: no unbounded threads or queues), for an NF's outbound calls that must not hold an SBI
// server thread: the PCF's V2X provisioning (ADR-0551) and the UDR's and the PCF's work after a
// change of traffic influence data (ADR-0883).
#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

namespace sbi_core {

class BoundedWorker {
public:
    explicit BoundedWorker(std::size_t capacity)
        : capacity_(capacity), thread_([this](std::stop_token st) { run(st); }) {}

    BoundedWorker(const BoundedWorker&) = delete;
    BoundedWorker& operator=(const BoundedWorker&) = delete;

    // False, with the job dropped, when the queue already holds `capacity` jobs, or after stop().
    bool try_post(std::function<void()> job) {
        if (thread_.get_stop_token().stop_requested()) {
            return false;
        }
        {
            std::lock_guard lock(mutex_);
            if (jobs_.size() >= capacity_) {
                return false;
            }
            jobs_.push_back(std::move(job));
        }
        cv_.notify_one();
        return true;
    }

    // Finishes what is queued and takes no more; for an owner whose jobs use what ends before this
    // does (ADR-0997). Not from a job.
    void stop() {
        thread_.request_stop();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    void run(std::stop_token st) {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex_);
                if (!cv_.wait(lock, st, [this] { return !jobs_.empty(); })) {
                    return; // stop requested; queued jobs are dropped
                }
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            job();
        }
    }

    const std::size_t capacity_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<std::function<void()>> jobs_;
    std::jthread thread_; // last member: started after, and joined before, the others
};

} // namespace sbi_core
