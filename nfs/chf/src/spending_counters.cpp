#include "spending_counters.hpp"

#include "sbi_core/sbi_headers.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>

#include "charging_engine.hpp"
#include "stores.hpp"

namespace chf {

namespace {
// A monthly counter is kept a little past its month, then Valkey drops it.
constexpr std::chrono::hours kMonthlyKeyLifetime{24 * 40};
} // namespace

SpendingCounters::SpendingCounters(nf_config::RedisRouter redis,
                                   std::vector<PolicyCounter> counters)
    : redis_(std::move(redis)), counters_(std::move(counters)) {}

bool SpendingCounters::manages(const std::string& policy_counter_id) const {
    return std::any_of(counters_.begin(), counters_.end(), [&](const PolicyCounter& counter) {
        return counter.id == policy_counter_id;
    });
}

std::string SpendingCounters::key(const std::string& supi,
                                  const PolicyCounter& counter,
                                  std::time_t now) const {
    return "chf:spend:" + redis_.tag(supi) + ":" + counter.id + ":" + counter_period(counter, now);
}

bool SpendingCounters::add(const std::string& supi, double amount, double in_use) {
    if (counters_.empty() || supi.empty()) {
        return false;
    }
    const auto now = std::time(nullptr);
    bool changed = false;
    for (const auto& counter : counters_) {
        const auto delta = to_micro(counter.counts_idle_sessions ? amount : in_use);
        if (delta == 0) {
            continue;
        }
        const auto counter_key = key(supi, counter, now);
        const std::int64_t spent = redis_.with([&](auto& r) {
            const std::int64_t value = r.incrby(counter_key, delta);
            if (counter.monthly) {
                r.expire(counter_key,
                         std::chrono::duration_cast<std::chrono::seconds>(kMonthlyKeyLifetime));
            }
            return value;
        });
        changed = changed || counter.status_at(spent - delta) != counter.status_at(spent);
    }
    return changed;
}

std::optional<std::string> SpendingCounters::status(const std::string& supi,
                                                    const std::string& policy_counter_id) {
    for (const auto& counter : counters_) {
        if (counter.id != policy_counter_id) {
            continue;
        }
        const auto counter_key = key(supi, counter, std::time(nullptr));
        const auto value = redis_.with([&](auto& r) { return r.get(counter_key); });
        return counter.status_at(value ? std::stoll(*value) : 0);
    }
    return std::nullopt;
}

void SpendingCounters::forget(const std::string& supi) {
    const auto now = std::time(nullptr);
    for (const auto& counter : counters_) {
        const auto counter_key = key(supi, counter, now);
        redis_.with([&](auto& r) { r.del(counter_key); });
    }
}

SpendingLimitNotifier::SpendingLimitNotifier(sbi_core::http2::TlsConfig tls,
                                             SpendingLimitSubscriptionStore& subscriptions,
                                             PolicyCounterConfigStore& statuses)
    : client_(std::move(tls)), subscriptions_(subscriptions), statuses_(statuses),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}

SpendingLimitNotifier::~SpendingLimitNotifier() = default;

void SpendingLimitNotifier::status_changed(const std::string& supi) {
    {
        const std::lock_guard lock(mutex_);
        if (queued_.contains(supi)) {
            return; // the pending notification will carry the latest status
        }
        if (queue_.size() >= kMaxQueued) {
            spdlog::error("chf: {} spending-limit notifications are waiting; the one for {} is "
                          "lost, its PCF learns the status at the next change",
                          queue_.size(),
                          supi);
            return;
        }
        queue_.push_back(supi);
        queued_.insert(supi);
    }
    wake_.notify_one();
}

void SpendingLimitNotifier::run(const std::stop_token& stop) {
    while (true) {
        std::string supi;
        {
            std::unique_lock lock(mutex_);
            if (!wake_.wait(lock, stop, [this] { return !queue_.empty(); })) {
                return;
            }
            supi = std::move(queue_.front());
            queue_.pop_front();
            queued_.erase(supi); // before reading the status: a later change queues again
        }
        try {
            notify(supi, stop);
        } catch (const std::exception& e) {
            spdlog::error("chf: spending-limit notification for {} failed: {}", supi, e.what());
        }
    }
}

void SpendingLimitNotifier::notify(const std::string& supi, const std::stop_token& stop) {
    for (const auto& [id, context] : subscriptions_.list_for(supi)) {
        if (!context.notifUri.has_value()) {
            continue;
        }
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = *context.notifUri + "/notify";
        req.headers.emplace(sbi_core::headers::kCallback,
                            "Nchf_SpendingLimitControl_statusNotification");
        req.headers.emplace("content-type", "application/json");
        for (int attempt = 1; attempt <= kAttempts && !stop.stop_requested(); ++attempt) {
            req.body = nlohmann::json(build_spending_limit_status(context, statuses_)).dump();
            const auto resp = client_.send(req);
            if (resp.has_value() && resp->status == 204) {
                spdlog::info("chf: told {} that a spending-limit status of {} changed",
                             *context.notifUri,
                             supi);
                break;
            }
            // A 404 is tried again too: the PCF may not have stored the subscription yet.
            if (attempt == kAttempts) {
                spdlog::warn("chf: spending-limit notification to {} failed (status {})",
                             *context.notifUri,
                             resp.has_value() ? resp->status : -1);
                break;
            }
            std::unique_lock lock(mutex_);
            wake_.wait_for(
                lock, stop, std::chrono::milliseconds(200 * attempt), [] { return false; });
        }
    }
}

} // namespace chf
