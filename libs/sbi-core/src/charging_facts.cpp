#include "sbi_core/charging_facts.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <stdexcept>

namespace sbi_core {

using nlohmann::json;

namespace {
constexpr std::size_t kMostTold = 100000;
}

tl::expected<ChargingFactsSettings, std::string> parse_charging_facts(const json& setting) {
    ChargingFactsSettings out;
    try {
        out.enabled = setting.value("enabled", false);
        out.chf_base_url = setting.value("chf_base_url", std::string{});
        out.timeout = std::chrono::milliseconds(setting.value("timeout_ms", 3000));
        out.retry_interval = std::chrono::milliseconds(setting.value("retry_interval_ms", 2000));
        out.max_queued = setting.value("max_queued", std::size_t{10000});
    } catch (const json::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    if (out.enabled && out.chf_base_url.empty()) {
        return tl::unexpected("chf_base_url is missing");
    }
    if (out.timeout.count() <= 0 || out.retry_interval.count() <= 0 || out.max_queued == 0) {
        return tl::unexpected("timeout_ms, retry_interval_ms and max_queued must be above 0");
    }
    return out;
}

ChargingFacts::ChargingFacts(ChargingFactsSettings settings,
                             std::string nf,
                             std::string nf_instance_id,
                             const std::string& nrf_base,
                             http2::TlsConfig tls)
    : settings_(std::move(settings)), nf_(std::move(nf)), client_(std::move(tls)),
      oauth_(client_, nrf_base + "/oauth2/token", std::move(nf_instance_id), "chf-admin", "CHF") {
    client_.set_timeouts(settings_.timeout, settings_.timeout);
    worker_ = std::thread([this] { run(); });
}

ChargingFacts::~ChargingFacts() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    worker_.join();
}

void ChargingFacts::tell(const std::string& subject,
                         const std::string& fact,
                         json value,
                         std::optional<std::chrono::system_clock::time_point> until) {
    if (subject.empty()) {
        return;
    }
    const std::lock_guard lock(mutex_);
    if (queue_.size() >= settings_.max_queued) {
        spdlog::error("{}: {} of {} not told: {} facts already wait for the CHF",
                      nf_,
                      fact,
                      subject,
                      queue_.size());
        return;
    }
    if (until.has_value()) {
        told_.erase({subject, fact});
    } else {
        if (told_.size() >= kMostTold) {
            told_.clear(); // then some are told twice
        }
        auto& before = told_[{subject, fact}]; // null when it is new, as "not known"
        if (before == value) {
            return;
        }
        before = value;
    }
    queue_.push_back({subject, fact, std::move(value), std::chrono::system_clock::now(), until});
    ++told_count_;
    cv_.notify_all();
}

bool ChargingFacts::taken(std::chrono::milliseconds at_most) {
    std::unique_lock lock(mutex_);
    const auto mine = told_count_;
    return cv_.wait_for(lock, at_most, [&] { return told_count_ - queue_.size() >= mine; });
}

bool ChargingFacts::send(const Entry& entry) {
    if (entry.until.has_value() && *entry.until <= std::chrono::system_clock::now()) {
        return true; // over before the CHF could be told
    }
    std::string why;
    if (const auto token = oauth_.get_bearer_token(); !token.has_value()) {
        why = "no token: " + token.error();
    } else {
        http2::ClientRequest req;
        req.method = "PUT";
        req.url = settings_.chf_base_url + "/chf-admin/v1/facts/" +
                  uri::encode_path_segment(entry.subject) + "/" +
                  uri::encode_path_segment(entry.fact);
        req.headers.emplace("content-type", "application/json");
        req.headers.emplace("authorization", "Bearer " + *token);
        json body{{"value", entry.value}, {"since", format_rfc3339(entry.since)}};
        if (entry.until.has_value()) {
            body["until"] = format_rfc3339(*entry.until);
        }
        req.body = body.dump();
        const auto resp = client_.send(req);
        if (resp.has_value() && resp->status == 204) {
            return true;
        }
        why = resp ? std::to_string(resp->status) + " " + resp->body : resp.error();
        // Any other 4xx will not change by asking again.
        if (resp.has_value() && resp->status >= 400 && resp->status < 500 && resp->status != 401 &&
            resp->status != 408 && resp->status != 429) {
            spdlog::error("{}: the CHF refused {} of {}: {}", nf_, entry.fact, entry.subject, why);
            return true;
        }
    }
    spdlog::warn("{}: {} of {} not taken by the CHF ({})", nf_, entry.fact, entry.subject, why);
    return false;
}

void ChargingFacts::run() {
    std::unique_lock lock(mutex_);
    for (;;) {
        cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
        if (queue_.empty()) {
            return;
        }
        const Entry entry = queue_.front(); // stays the first until it is taken
        lock.unlock();
        const bool done = send(entry);
        lock.lock();
        if (done) {
            queue_.pop_front();
            cv_.notify_all();
        } else if (stopping_) {
            spdlog::error("{}: {} facts were not told to the CHF", nf_, queue_.size());
            return;
        } else {
            cv_.wait_for(lock, settings_.retry_interval, [this] { return stopping_; });
        }
    }
}

std::unique_ptr<ChargingFacts> make_charging_facts(const json& config,
                                                   const std::string& nf,
                                                   const std::string& nf_instance_id,
                                                   const std::string& nrf_base,
                                                   const http2::TlsConfig& tls) {
    auto settings = parse_charging_facts(config.value("charging_facts", json::object()));
    if (!settings.has_value()) {
        throw std::invalid_argument(nf + ": charging_facts: " + settings.error());
    }
    return settings->enabled ? std::make_unique<ChargingFacts>(
                                   std::move(*settings), nf, nf_instance_id, nrf_base, tls)
                             : nullptr;
}

} // namespace sbi_core
