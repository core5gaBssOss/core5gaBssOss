#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// ADR-0794 PR 3 (F3). Delivers the CCF's notifications -- Notify_Event (TS 29.222 5.4.2.4) and the
// authorization revoked notification (8.5.3.2) -- off the request path: a bounded queue drained by
// one worker thread, each notification POSTed once (HTTP/2, application/json) with a timeout,
// over TLS with the CCF's own client certificate (destinations are https only). No retry: a
// failure is logged and counted, and delivery never blocks the API call that caused it. A full
// queue drops the notification (counted).
namespace capif {

class Notifier {
public:
    // Outcome of one delivery, for the caller's metrics: "delivered" (2xx), "rejected" (another
    // status), "failed" (no response), "dropped" (queue full, never sent).
    using OutcomeFn = std::function<void(const std::string& outcome)>;

    Notifier(sbi_core::http2::TlsConfig tls,
             std::size_t max_queued,
             std::chrono::milliseconds timeout,
             OutcomeFn on_outcome);
    ~Notifier();

    Notifier(const Notifier&) = delete;
    Notifier& operator=(const Notifier&) = delete;

    // Queues `body` for a POST to `uri`. false when the queue is full or the notifier is stopping.
    bool post(const std::string& uri, nlohmann::json body);

    // Stops taking notifications, sends what is queued, and joins the worker. Idempotent.
    void stop();

private:
    struct Item {
        std::string uri;
        std::string body;
    };
    void run();

    sbi_core::http2::Client client_;
    std::size_t max_queued_;
    OutcomeFn on_outcome_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Item> queue_;
    bool stopping_ = false;
    std::thread worker_;
};

} // namespace capif
