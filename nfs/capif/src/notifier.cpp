#include "notifier.hpp"

#include <spdlog/spdlog.h>

#include <optional>
#include <utility>

namespace capif {

Notifier::Notifier(sbi_core::http2::TlsConfig tls,
                   std::size_t max_queued,
                   std::chrono::milliseconds timeout,
                   OutcomeFn on_outcome)
    : client_(std::move(tls)), max_queued_(max_queued), on_outcome_(std::move(on_outcome)) {
    client_.set_timeouts(timeout, timeout);
    // A notification carries no access token (TS 29.222 7.6; TS 33.501 13.4.1.0 exempts
    // notifications): no process-wide token source may attach one.
    client_.set_token_source([](const std::string&) { return std::optional<std::string>{}; });
    worker_ = std::thread([this] { run(); });
}

Notifier::~Notifier() {
    stop();
}

bool Notifier::post(const std::string& uri, nlohmann::json body) {
    {
        const std::lock_guard lock(mu_);
        if (!stopping_ && queue_.size() < max_queued_) {
            queue_.push_back({uri, body.dump()});
            cv_.notify_one();
            return true;
        }
    }
    spdlog::warn("capif: notification to {} dropped: the notification queue is full", uri);
    on_outcome_("dropped");
    return false;
}

void Notifier::stop() {
    {
        const std::lock_guard lock(mu_);
        stopping_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void Notifier::run() {
    while (true) {
        Item item;
        {
            std::unique_lock lock(mu_);
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (queue_.empty()) {
                return;
            }
            item = std::move(queue_.front());
            queue_.pop_front();
        }
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = item.uri;
        req.headers.emplace("content-type", "application/json");
        req.body = std::move(item.body);
        const auto resp = client_.send(req);
        if (!resp) {
            spdlog::warn("capif: notification to {} failed: {}", item.uri, resp.error());
            on_outcome_("failed");
        } else if (resp->status < 200 || resp->status > 299) {
            spdlog::warn("capif: notification to {} answered {}", item.uri, resp->status);
            on_outcome_("rejected");
        } else {
            on_outcome_("delivered");
        }
    }
}

} // namespace capif
