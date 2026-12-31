#include "outbox.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <exception>
#include <utility>

namespace capif {

Outbox::Outbox(std::string name, sbi_core::http2::TlsConfig tls, std::size_t limit)
    : name_(std::move(name)), client_(std::move(tls)), limit_(limit),
      thread_([this](const std::stop_token& stop) { run(stop); }) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

Outbox::~Outbox() {
    stop();
}

void Outbox::stop() {
    thread_.request_stop();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void Outbox::add(Work work) {
    {
        const std::lock_guard lock(mutex_);
        if (waiting_.size() >= limit_) {
            spdlog::error("capif: {}: {} wait already, one is dropped", name_, limit_);
            return;
        }
        waiting_.push_back(std::move(work));
    }
    more_.notify_one();
}

bool Outbox::send(const std::string& url, const std::string& body) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = url;
    req.headers.emplace("content-type", "application/json");
    req.body = body;
    std::string why;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto answer = client_.send(req);
        if (answer && answer->status >= 200 && answer->status < 300) {
            return true;
        }
        why = answer ? "status " + std::to_string(answer->status) : answer.error();
        if (answer && answer->status < 500) {
            break; // it will not take the same message a second time either
        }
    }
    spdlog::warn("capif: {}: POST {} failed: {}", name_, url, why);
    return false;
}

void Outbox::run(const std::stop_token& stop) {
    while (true) {
        Work work;
        {
            std::unique_lock lock(mutex_);
            if (!more_.wait(lock, stop, [this] { return !waiting_.empty(); })) {
                return;
            }
            work = std::move(waiting_.front());
            waiting_.pop_front();
        }
        try {
            work(*this);
        } catch (const std::exception& e) {
            spdlog::error("capif: {}: {}", name_, e.what());
        }
    }
}

} // namespace capif
