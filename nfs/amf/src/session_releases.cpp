#include "session_releases.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <string_view>
#include <utility>

namespace amf {

namespace {

std::int64_t unix_now() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// scheme://host:port of a URI.
std::string_view authority(std::string_view uri) {
    const auto scheme = uri.find("://");
    return uri.substr(0, uri.find('/', scheme == std::string_view::npos ? 0 : scheme + 3));
}

} // namespace

SessionReleases::SessionReleases(Send send, nf_config::StateMap* state, Pauses pauses)
    : send_(std::move(send)), state_(state), pauses_(pauses) {
    if (state_ != nullptr) {
        for (const auto& [uri, text] : state_->load()) {
            const auto saved = nlohmann::json::parse(text);
            releases_.emplace(uri,
                              Release{.i_smf_only = saved.value("iSmfOnly", false),
                                      .since = saved.value("since", unix_now()),
                                      .due = Clock::now(),
                                      .pause = {}});
        }
        if (!releases_.empty()) {
            spdlog::info("amf: {} PDU session(s) still to be released at the SMF",
                         releases_.size());
        }
    }
    worker_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

void SessionReleases::begin_locked(const std::string& uri, bool i_smf_only) {
    if (const auto known = releases_.find(uri);
        known != releases_.end() && known->second.i_smf_only == i_smf_only) {
        known->second.due.reset();
        return;
    }
    const Release release{
        .i_smf_only = i_smf_only, .since = unix_now(), .due = std::nullopt, .pause = {}};
    releases_.insert_or_assign(uri, release);
    if (state_ != nullptr) {
        state_->put(uri, nlohmann::json{{"iSmfOnly", i_smf_only}, {"since", release.since}}.dump());
    }
}

void SessionReleases::begin(const std::string& sm_context_uri, bool i_smf_only) noexcept {
    try {
        const std::lock_guard lock(mutex_);
        begin_locked(sm_context_uri, i_smf_only);
    } catch (const std::exception& e) {
        spdlog::warn(
            "amf: the release of {} would not survive a restart: {}", sm_context_uri, e.what());
    }
}

void SessionReleases::begin(const std::vector<std::string>& sm_context_uris) noexcept {
    for (const auto& uri : sm_context_uris) {
        begin(uri, /*i_smf_only=*/false);
    }
}

void SessionReleases::end(const std::string& sm_context_uri, Answer answer) noexcept {
    try {
        const std::lock_guard lock(mutex_);
        answered_locked(sm_context_uri, answer);
        changed_.notify_all();
    } catch (const std::exception& e) {
        spdlog::warn("amf: the release of {} is not noted: {}", sm_context_uri, e.what());
    }
}

std::size_t SessionReleases::open() const {
    const std::lock_guard lock(mutex_);
    return releases_.size();
}

void SessionReleases::answered_locked(const std::string& uri, Answer answer) {
    const auto it = releases_.find(uri);
    if (it == releases_.end()) {
        return;
    }
    auto& release = it->second;
    const bool give_up = unix_now() - release.since >= pauses_.give_up.count();
    if (answer == Answer::Released || give_up) {
        if (answer != Answer::Released) {
            spdlog::error("amf: the SMF has not released {} for {} s, giving up",
                          uri,
                          pauses_.give_up.count());
        }
        releases_.erase(it);
        if (state_ != nullptr) {
            state_->remove(uri);
        }
        return;
    }
    release.pause = std::clamp(release.pause * 2, pauses_.first, pauses_.longest);
    release.due = Clock::now() + release.pause;
    if (answer == Answer::None) {
        // The others at an SMF that does not answer wait too, or each costs a timeout.
        for (auto& [other, waiting] : releases_) {
            if (waiting.due.has_value() && authority(other) == authority(uri)) {
                waiting.due = std::max(*waiting.due, *release.due);
            }
        }
    }
}

void SessionReleases::run(const std::stop_token& stop) {
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
        auto next = releases_.end();
        for (auto it = releases_.begin(); it != releases_.end(); ++it) {
            if (it->second.due.has_value() &&
                (next == releases_.end() || *it->second.due < *next->second.due)) {
                next = it;
            }
        }
        if (next == releases_.end()) {
            changed_.wait(lock, stop, [this] {
                return std::ranges::any_of(releases_,
                                           [](const auto& r) { return r.second.due.has_value(); });
            });
            continue;
        }
        if (const auto due = *next->second.due; due > Clock::now()) {
            changed_.wait_until(lock, stop, due, [] { return false; });
            continue;
        }
        const auto uri = next->first;
        const bool i_smf_only = next->second.i_smf_only;
        next->second.due.reset();
        lock.unlock();
        auto answer = Answer::None;
        try {
            answer = send_(uri, i_smf_only);
        } catch (const std::exception& e) {
            spdlog::warn("amf: releasing {}: {}", uri, e.what());
        }
        lock.lock();
        try {
            answered_locked(uri, answer);
        } catch (const std::exception& e) {
            spdlog::warn("amf: the release of {} is not noted: {}", uri, e.what());
        }
        if (answer == Answer::Released) {
            spdlog::info(
                "amf: {} is released at the SMF after all, {} to go", uri, releases_.size());
        }
    }
}

} // namespace amf
