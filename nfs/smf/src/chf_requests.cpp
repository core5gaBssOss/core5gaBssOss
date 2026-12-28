#include "chf_requests.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace smf {

using nlohmann::json;

namespace {

std::int64_t unix_now() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

ChfRequests::ChfRequests(Send send, nf_config::StateMap* state, Pauses pauses)
    : send_(std::move(send)), state_(state), pauses_(pauses) {
    if (state_ != nullptr) {
        for (const auto& [key, text] : state_->load()) {
            const auto saved = json::parse(text);
            entries_.emplace(key,
                             Entry{.request = {.network = saved.at("network").get<std::string>(),
                                               .path = saved.at("path").get<std::string>(),
                                               .body = saved.at("body")},
                                   .since = saved.at("since").get<std::int64_t>(),
                                   .due = Clock::now(),
                                   .pause = {}});
        }
        if (!entries_.empty()) {
            spdlog::info("smf: {} charging request(s) of the run before have no answer yet",
                         entries_.size());
        }
    }
    worker_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

ChfRequests::Request ChfRequests::release_of(const Request& create, const std::string& ref) {
    Request release{.network = create.network, .path = "/" + ref + "/release", .body = create.body};
    release.body.erase("multipleUnitUsage");
    release.body.erase("roamingQBCInformation");
    release.body["invocationTimeStamp"] =
        sbi_core::format_rfc3339(std::chrono::system_clock::now());
    release.body["invocationSequenceNumber"] =
        create.body.at("invocationSequenceNumber").get<std::int64_t>() + 1;
    // As in the Release of a session that ended (ADR-0522).
    release.body["triggers"] =
        json::array({{{"triggerType", "FINAL"}, {"triggerCategory", "IMMEDIATE_REPORT"}}});
    return release;
}

void ChfRequests::save_locked(const std::string& key, const Entry& entry) {
    if (state_ != nullptr) {
        state_->put(key,
                    json{{"network", entry.request.network},
                         {"path", entry.request.path},
                         {"body", entry.request.body},
                         {"since", entry.since}}
                        .dump());
    }
}

void ChfRequests::remove_locked(const std::string& key) {
    entries_.erase(key);
    if (state_ != nullptr) {
        state_->remove(key);
    }
}

void ChfRequests::begin(const std::string& key, const Request& request) noexcept {
    try {
        const std::lock_guard lock(mutex_);
        const auto [it, added] = entries_.insert_or_assign(
            key, Entry{.request = request, .since = unix_now(), .due = std::nullopt, .pause = {}});
        save_locked(key, it->second);
    } catch (const std::exception& e) {
        spdlog::warn("smf: a charging request would not survive a restart: {}", e.what());
    }
}

void ChfRequests::answered(const std::string& key) noexcept {
    try {
        const std::lock_guard lock(mutex_);
        remove_locked(key);
    } catch (const std::exception& e) {
        spdlog::warn("smf: the answer to a charging request is not noted: {}", e.what());
    }
}

void ChfRequests::not_answered(const std::string& key) noexcept {
    try {
        const std::lock_guard lock(mutex_);
        later_locked(key, /*chf_answers=*/true);
        changed_.notify_all();
    } catch (const std::exception& e) {
        spdlog::warn("smf: a charging request without an answer is not noted: {}", e.what());
    }
}

std::size_t ChfRequests::open() const {
    const std::lock_guard lock(mutex_);
    return entries_.size();
}

void ChfRequests::later_locked(const std::string& key, bool chf_answers) {
    const auto it = entries_.find(key);
    if (it == entries_.end()) {
        return;
    }
    auto& entry = it->second;
    if (unix_now() - entry.since >= pauses_.give_up.count()) {
        spdlog::error("smf: no CHF has answered this charging request for {} s, giving up: {} {}",
                      pauses_.give_up.count(),
                      entry.request.path.empty() ? "Create" : entry.request.path,
                      entry.request.body.dump());
        remove_locked(key);
        return;
    }
    entry.pause = std::clamp(entry.pause * 2, pauses_.first, pauses_.longest);
    entry.due = Clock::now() + entry.pause;
    if (chf_answers) {
        return;
    }
    // The others at a CHF that does not answer wait too, or each costs a timeout. They go first
    // then, so that one request cannot hold them up for good.
    for (auto& [other, waiting] : entries_) {
        if (waiting.due.has_value() && waiting.request.network == entry.request.network) {
            waiting.due = std::max(*waiting.due, *entry.due);
        }
    }
    *entry.due += std::chrono::milliseconds(1);
}

void ChfRequests::run(const std::stop_token& stop) {
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
        auto next = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.due.has_value() &&
                (next == entries_.end() || *it->second.due < *next->second.due)) {
                next = it;
            }
        }
        if (next == entries_.end()) {
            changed_.wait(lock, stop, [this] {
                return std::ranges::any_of(entries_,
                                           [](const auto& e) { return e.second.due.has_value(); });
            });
            continue;
        }
        if (const auto due = *next->second.due; due > Clock::now()) {
            changed_.wait_until(lock, stop, due, [] { return false; });
            continue;
        }
        const auto key = next->first;
        const auto request = next->second.request;
        next->second.due.reset();
        lock.unlock();
        std::optional<Answer> answer;
        try {
            answer = send_(key, request);
        } catch (const std::exception& e) {
            spdlog::warn("smf: a charging request is sent again: {}", e.what());
        }
        lock.lock();
        try {
            if (!answer.has_value() || !decided(answer->status)) {
                later_locked(key, answer.has_value());
            } else if (request.path.empty() && answer->status == 201 && !answer->ref.empty()) {
                // First the Release is noted, so that a restart here loses neither.
                const auto release_key = key + "-release";
                Entry release{.request = release_of(request, answer->ref),
                              .since = unix_now(),
                              .due = Clock::now(),
                              .pause = {}};
                save_locked(release_key, release);
                entries_.insert_or_assign(release_key, std::move(release));
                remove_locked(key);
                spdlog::info("smf: the CHF had opened {} for a session that was refused, "
                             "releasing it",
                             answer->ref);
            } else {
                remove_locked(key);
                spdlog::info("smf: the CHF has answered a repeated charging request ({} {}), {} "
                             "to go",
                             request.path.empty() ? "Create" : request.path,
                             answer->status,
                             entries_.size());
            }
        } catch (const std::exception& e) {
            spdlog::warn("smf: a repeated charging request: {}", e.what());
            if (const auto it = entries_.find(key); it != entries_.end()) {
                it->second.due = Clock::now() + pauses_.longest;
            }
        }
    }
}

} // namespace smf
