#include "repeated_requests.hpp"

#include "sbi_core/uuid.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace chf {

namespace {

using nlohmann::json;

// A claim is this and a unique name, an answer is a JSON object.
constexpr const char* kWorking = "working:";

} // namespace

RepeatedRequests::RepeatedRequests(nf_config::RedisRouter redis, Settings settings)
    : redis_(std::move(redis)), settings_(settings) {
    if (enabled()) {
        renewer_ = std::jthread([this] { renew(); });
    }
}

RepeatedRequests::~RepeatedRequests() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    stop_.notify_all();
}

void RepeatedRequests::renew() {
    std::unique_lock lock(mutex_);
    while (!stop_.wait_for(lock, settings_.claim / 4, [this] { return stopping_; })) {
        // Under the lock: an answer that is stored meanwhile must not get the claim's short life.
        for (const auto& key : working_) {
            try {
                redis_.with([&](auto& r) { r.pexpire(key, settings_.claim); });
            } catch (const std::exception& e) {
                spdlog::warn("chf: a request's claim is not renewed: {}", e.what());
                break;
            }
        }
    }
}

void RepeatedRequests::forget(const std::string& key) {
    const std::lock_guard lock(mutex_);
    working_.erase(key);
}

RepeatedRequests::Arrival RepeatedRequests::arrive(const std::string& key) {
    if (!enabled() || key.empty()) {
        return {.claim = std::make_unique<Claim>(*this, "", ""), .answer = std::nullopt};
    }
    const auto redis_key = "chf:request:" + redis_.tag(key);
    const auto mark = kWorking + sbi_core::generate_uuid_v4();
    const auto until = std::chrono::steady_clock::now() + settings_.wait;
    for (;;) {
        redis_.with([&](auto& r) {
            return r.set(redis_key, mark, settings_.claim, sw::redis::UpdateType::NOT_EXIST);
        });
        // Read back, not taken from SET: a SET that was sent twice finds its own mark.
        const auto value = redis_.with([&](auto& r) { return r.get(redis_key); });
        if (value && *value == mark) {
            {
                const std::lock_guard lock(mutex_);
                working_.insert(redis_key);
            }
            return {.claim = std::make_unique<Claim>(*this, redis_key, mark),
                    .answer = std::nullopt};
        }
        if (value && !value->starts_with(kWorking)) {
            const auto j = json::parse(*value);
            return {.claim = nullptr,
                    .answer = IdempotentResponse{.status = j.at("status").get<int>(),
                                                 .location = j.value("location", ""),
                                                 .content_type = j.value("contentType", ""),
                                                 .body = j.value("body", "")}};
        }
        if (std::chrono::steady_clock::now() >= until) {
            return {};
        }
        std::this_thread::sleep_for(settings_.poll);
    }
}

RepeatedRequests::Claim::Claim(RepeatedRequests& owner, std::string key, std::string mark)
    : owner_(&owner), key_(std::move(key)), mark_(std::move(mark)) {}

RepeatedRequests::Claim::~Claim() {
    if (!open_ || key_.empty()) {
        return;
    }
    try {
        owner_->forget(key_);
        owner_->redis_.with([&](auto& r) {
            if (const auto value = r.get(key_); value && *value == mark_) {
                r.del(key_);
            }
        });
    } catch (const std::exception& e) {
        spdlog::warn("chf: a request's claim stays until it runs out: {}", e.what());
    }
}

void RepeatedRequests::Claim::answered(const IdempotentResponse& response) {
    if (key_.empty()) {
        return;
    }
    open_ = false;
    owner_->forget(key_);
    const auto value = json{
        {"status", response.status},
        {"location", response.location},
        {"contentType", response.content_type},
        {"body",
         response.body}}.dump();
    try {
        owner_->redis_.with([&](auto& r) { r.set(key_, value, owner_->settings_.remember); });
    } catch (const std::exception& e) {
        // The work is done, so its client gets the answer all the same.
        spdlog::warn("chf: an answer is not kept for a repeat of its request: {}", e.what());
    }
}

} // namespace chf
