#include "sbi_core/charging_events.hpp"

#include "sbi_core/sbi_headers.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace sbi_core {

ChargingEvents::ChargingEvents(ChargingEventSettings settings,
                               std::string nf,
                               std::string nf_instance_id,
                               const std::string& nrf_base,
                               http2::TlsConfig tls)
    : settings_(settings), nf_(std::move(nf)), client_(std::move(tls)),
      oauth_(client_,
             nrf_base + "/oauth2/token",
             std::move(nf_instance_id),
             "nchf-convergedcharging",
             "CHF") {
    client_.set_timeouts(settings_.timeout, settings_.timeout);
    for (std::size_t i = 0; i < settings_.workers; ++i) {
        workers_.emplace_back([this] { run(); });
    }
}

ChargingEvents::~ChargingEvents() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    for (auto& worker : workers_) {
        worker.join();
    }
}

void ChargingEvents::report(ChargingEvent event) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (queue_.size() >= settings_.max_queued) {
        spdlog::error("{}: {} not charged: {} events already wait for the CHF",
                      nf_,
                      event.what,
                      queue_.size());
        return;
    }
    queue_.emplace(Clock::now(), Entry{.event = std::move(event)});
    cv_.notify_one();
}

tl::expected<http2::ClientResponse, std::string> ChargingEvents::ask(const ChargingEvent& event) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        return tl::unexpected("no token for the CHF: " + token.error());
    }
    http2::ClientRequest req;
    req.method = "POST";
    req.url = event.chf_base_url + "/nchf-convergedcharging/v3/chargingdata";
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace("authorization", "Bearer " + *token);
    req.headers.emplace(std::string(headers::kRequestInfo),
                        "idempotency-key=" + event.idempotency_key);
    req.body = event.body;
    return client_.send(req);
}

bool ChargingEvents::send(Entry& entry) {
    ++entry.attempts;
    const auto& event = entry.event;
    const auto resp = ask(event);
    if (resp.has_value() && resp->status == 201) {
        return true;
    }
    const auto why = resp ? std::to_string(resp->status) + " " + resp->body : resp.error();
    // Any other 4xx will not change by asking again.
    if (resp.has_value() && resp->status >= 400 && resp->status < 500 && resp->status != 401 &&
        resp->status != 408 && resp->status != 429) {
        spdlog::error("{}: the CHF {} refused {}: {}", nf_, event.chf_base_url, event.what, why);
        return true;
    }
    spdlog::warn(
        "{}: {} not taken by {} ({}), trying again", nf_, event.what, event.chf_base_url, why);
    return false;
}

void ChargingEvents::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        if (queue_.empty()) {
            if (stopping_) {
                return;
            }
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            continue;
        }
        const auto next = queue_.begin();
        if (stopping_ && (next->second.attempts > 0 || unanswered_)) {
            spdlog::error("{}: the CHF {} did not take {}",
                          nf_,
                          next->second.event.chf_base_url,
                          next->second.event.what);
            queue_.erase(next);
            continue;
        }
        if (!stopping_ && next->first > Clock::now()) {
            const auto due = next->first;
            cv_.wait_until(lock, due);
            continue;
        }
        Entry entry = std::move(next->second);
        queue_.erase(next);
        lock.unlock();
        const bool done = send(entry);
        lock.lock();
        if (done) {
            unanswered_ = false;
        } else {
            unanswered_ = true;
            const auto doublings = std::min<std::size_t>(entry.attempts - 1, 10);
            const auto delay = std::min<std::chrono::milliseconds>(
                settings_.retry_interval * (1LL << doublings), settings_.retry_interval_max);
            queue_.emplace(Clock::now() + delay, std::move(entry));
        }
    }
}

} // namespace sbi_core
