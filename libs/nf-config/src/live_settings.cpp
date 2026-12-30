#include "nf_config/live_settings.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <set>
#include <utility>

namespace nf_config {

using nlohmann::json;

namespace {

const json* find(const json& settings, const std::string& key) {
    const auto it = settings.find(key);
    return it == settings.end() ? nullptr : &*it;
}

bool same(const json& a, const json& b, const std::string& key) {
    const auto* const x = find(a, key);
    const auto* const y = find(b, key);
    return x == nullptr || y == nullptr ? x == y : *x == *y;
}

} // namespace

LiveSettings::Registration& LiveSettings::Registration::operator=(Registration&& other) noexcept {
    std::swap(of_, other.of_);
    std::swap(id_, other.id_);
    return *this;
}

LiveSettings::Registration::~Registration() {
    if (of_ != nullptr) {
        of_->remove(id_);
    }
}

LiveSettings& LiveSettings::instance() {
    static LiveSettings* const settings = new LiveSettings; // outlives every thread
    return *settings;
}

void LiveSettings::start(json settings, int version) {
    const std::scoped_lock lock(mutex_);
    wanted_ = settings;
    running_ = std::move(settings);
    version_ = seen_ = version;
}

LiveSettings::Registration LiveSettings::on_change(std::vector<std::string> settings, Taker take) {
    const std::scoped_lock lock(mutex_);
    const bool waits = std::ranges::any_of(settings, [this](const auto& key) {
        return std::ranges::find(waiting_, key) != waiting_.end();
    });
    takers_.emplace(++last_, Entry{std::move(settings), std::move(take)});
    if (waits) {
        take_changes();
    }
    return {*this, last_};
}

void LiveSettings::remove(std::uint64_t id) {
    const std::scoped_lock lock(mutex_);
    takers_.erase(id);
}

void LiveSettings::change_to(const json& wanted, int version) {
    const std::scoped_lock lock(mutex_);
    wanted_ = wanted;
    seen_ = version;
    take_changes();
}

void LiveSettings::take_changes() {
    std::set<std::string> changed;
    for (const auto* side : {&running_, &wanted_}) {
        for (const auto& [key, value] : side->items()) {
            if (!same(running_, wanted_, key)) {
                changed.insert(key);
            }
        }
    }
    refused_.clear();
    // What a taker sees is what runs, with the settings that can be taken: never one that waits.
    json next = running_;
    for (const auto& [id, entry] : takers_) {
        for (const auto& key : entry.settings) {
            if (const auto* const value = find(wanted_, key)) {
                next[key] = *value;
            } else {
                next.erase(key);
            }
        }
    }
    for (const auto& [id, entry] : takers_) {
        if (std::ranges::none_of(entry.settings,
                                 [&](const auto& key) { return changed.contains(key); })) {
            continue;
        }
        std::string why;
        bool later = false;
        try {
            entry.take(next);
        } catch (const NeedsRestart& e) {
            spdlog::warn("settings: {}", e.what());
            later = true;
        } catch (const std::exception& e) {
            why = e.what();
        }
        for (const auto& key : entry.settings) {
            if (later || !changed.contains(key)) {
                continue;
            }
            if (!why.empty()) {
                spdlog::error("settings: {} of version {} not taken: {}", key, seen_, why);
                refused_[key] = why;
                continue;
            }
            spdlog::info("settings: {} of version {} is in effect", key, seen_);
            if (const auto* const value = find(wanted_, key)) {
                running_[key] = *value;
            } else {
                running_.erase(key);
            }
            changed.erase(key);
        }
    }
    waiting_.assign(changed.begin(), changed.end());
    if (waiting_.empty()) {
        version_ = seen_;
    } else {
        spdlog::warn("settings: version {} needs a restart for {}", seen_, json(waiting_).dump());
    }
}

json LiveSettings::report() const {
    const std::scoped_lock lock(mutex_);
    std::set<std::string> live;
    for (const auto& [id, entry] : takers_) {
        live.insert(entry.settings.begin(), entry.settings.end());
    }
    return {{"version", version_},
            {"seen", seen_},
            {"live", live},
            {"waiting", waiting_},
            {"refused", refused_}};
}

} // namespace nf_config
