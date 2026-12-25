#include "deregistration_notice.hpp"

#include "sbi_core/sbi_headers.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <utility>

namespace udm {

using nlohmann::json;

tl::expected<DeregistrationNoticeSettings, std::string>
parse_deregistration_notice(const json& setting) {
    DeregistrationNoticeSettings out;
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    static const std::set<std::string> kKnown{
        "enabled", "timeout_ms", "retry_interval_ms", "attempts", "workers", "max_queued"};
    for (const auto& [key, value] : setting.items()) {
        if (!kKnown.contains(key)) {
            return tl::unexpected("unknown setting " + key);
        }
    }
    try {
        const auto positive = [&](const char* name, std::int64_t fallback) {
            const auto value = setting.value(name, fallback);
            if (value < 1) {
                throw std::invalid_argument(std::string(name) + " must be at least 1");
            }
            return value;
        };
        out.enabled = setting.value("enabled", out.enabled);
        out.timeout = std::chrono::milliseconds(positive("timeout_ms", out.timeout.count()));
        out.retry_interval =
            std::chrono::milliseconds(positive("retry_interval_ms", out.retry_interval.count()));
        const auto count = [&](const char* name, std::size_t fallback) {
            return static_cast<std::size_t>(positive(name, static_cast<std::int64_t>(fallback)));
        };
        out.attempts = count("attempts", out.attempts);
        out.workers = count("workers", out.workers);
        out.max_queued = count("max_queued", out.max_queued);
    } catch (const std::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    return out;
}

std::optional<std::string> replaced_reason(const std::optional<json>& before, const json& now) {
    // TS 29.503 5.3.2.3.2: not sent when "the nfInstanceId of the AMF initiating registration is
    // same as the old AMF".
    if (!before.has_value() || before->value("purgeFlag", false) ||
        before->value("amfInstanceId", "") == now.value("amfInstanceId", "")) {
        return std::nullopt;
    }
    return now.value("initialRegistrationInd", false) ? "UE_INITIAL_REGISTRATION"
                                                      : "UE_REGISTRATION_AREA_CHANGE";
}

DeregistrationNotice::DeregistrationNotice(DeregistrationNoticeSettings settings,
                                           sbi_core::http2::TlsConfig tls)
    : settings_(settings), client_(std::move(tls)) {
    client_.set_timeouts(settings_.timeout, settings_.timeout);
    for (std::size_t i = 0; i < settings_.workers; ++i) {
        workers_.emplace_back([this] { run(); });
    }
}

DeregistrationNotice::~DeregistrationNotice() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    for (auto& worker : workers_) {
        worker.join();
    }
}

void DeregistrationNotice::send(const std::string& supi,
                                const json& registration,
                                const std::string& access_type,
                                const std::string& reason) {
    const auto url = registration.value("deregCallbackUri", "");
    if (!settings_.enabled || url.empty()) {
        return;
    }
    json body{{"deregReason", reason}, {"accessType", access_type}};
    if (registration.contains("guami")) {
        body["oldGuami"] = registration.at("guami");
    }
    const std::lock_guard lock(mutex_);
    if (queue_.size() >= settings_.max_queued) {
        spdlog::error("udm: the AMF of {} is not told of {}: {} notices already wait",
                      supi,
                      reason,
                      queue_.size());
        return;
    }
    queue_.emplace(Clock::now(), Entry{supi, url, body.dump(), 0});
    cv_.notify_one();
}

bool DeregistrationNotice::post(Entry& entry) {
    ++entry.attempts;
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = entry.url;
    req.headers.emplace("content-type", "application/json");
    // TS 29.500 Annex B. A notification carries no token (TS 33.501 13.4.1.0).
    req.headers.emplace(std::string(sbi_core::headers::kCallback),
                        "Nudm_UECM_DeregistrationNotification");
    req.body = entry.body;
    const auto resp = client_.send(req);
    if (resp.has_value() && (resp->status == 204 || resp->status == 200)) {
        spdlog::info("udm: the AMF knows that {} is deregistered: {}", entry.supi, entry.body);
        return true;
    }
    if (resp.has_value() && resp->status == 404) {
        spdlog::info("udm: the AMF had no context of {} any more", entry.supi);
        return true;
    }
    const auto why = resp ? std::to_string(resp->status) + " " + resp->body : resp.error();
    // Any other 4xx will not change by asking again.
    if ((resp.has_value() && resp->status >= 400 && resp->status < 500 && resp->status != 408 &&
         resp->status != 429) ||
        entry.attempts >= settings_.attempts) {
        spdlog::error("udm: the AMF at {} did not take the deregistration of {}: {}",
                      entry.url,
                      entry.supi,
                      why);
        return true;
    }
    spdlog::warn(
        "udm: the AMF at {} did not answer for {} ({}), trying again", entry.url, entry.supi, why);
    return false;
}

void DeregistrationNotice::run() {
    std::unique_lock lock(mutex_);
    for (;;) {
        if (queue_.empty()) {
            if (stopping_) {
                return;
            }
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            continue;
        }
        const auto next = queue_.begin();
        if (stopping_ && next->second.attempts > 0) {
            spdlog::error("udm: the AMF was not told that {} is deregistered", next->second.supi);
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
        const bool done = post(entry);
        lock.lock();
        if (!done) {
            const auto doublings = std::min<std::size_t>(entry.attempts - 1, 10);
            queue_.emplace(Clock::now() + settings_.retry_interval * (1LL << doublings),
                           std::move(entry));
        }
    }
}

} // namespace udm
