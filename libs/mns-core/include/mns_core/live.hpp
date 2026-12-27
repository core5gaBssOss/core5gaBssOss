// A setting that a manager can change while requests read it (ADR-0935).
#pragma once

#include <memory>
#include <mutex>
#include <utility>

namespace mns {

template <typename T> class Live {
public:
    explicit Live(T value) : value_(std::make_shared<const T>(std::move(value))) {}

    // What a reader has stays as it is until it lets go of it.
    std::shared_ptr<const T> now() const {
        const std::lock_guard lock(mutex_);
        return value_;
    }
    void set(T value) {
        auto next = std::make_shared<const T>(std::move(value));
        const std::lock_guard lock(mutex_);
        value_.swap(next);
    }

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const T> value_;
};

} // namespace mns
