#include "slice_places.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <cstddef>
#include <exception>

namespace smf {

using nlohmann::json;

namespace {

constexpr std::size_t kPerRequest = 50;
constexpr std::chrono::seconds kAskAgainAfter{5};

std::string key_of(const json& place) {
    const auto& slice = place.at("sNssai");
    return place.at("supi").get<std::string>() + "/" +
           std::to_string(place.at("pduSessionId").get<int>()) + "/" +
           std::to_string(slice.at("sst").get<int>()) + "-" + slice.value("sd", std::string{});
}

} // namespace

SlicePlaces::SlicePlaces(Send give_back, nf_config::StateMap* state)
    : send_(std::move(give_back)), state_(state) {
    if (state_ != nullptr) {
        for (const auto& [key, text] : state_->load()) {
            to_give_back_.emplace(key, json::parse(text));
        }
    }
    worker_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

json SlicePlaces::place_of(const json& session) {
    return {{"supi", session.at("supi")},
            {"pduSessionId", session.at("pduSessionId")},
            {"anType", session.at("anType")},
            {"sNssai", session.at("sNssai")}};
}

void SlicePlaces::take(const json& place) {
    const auto key = key_of(place);
    std::unique_lock lock(mutex_);
    ++holds_[key];
    if (to_give_back_.erase(key) > 0 && state_ != nullptr) {
        state_->remove(key);
    }
    changed_.wait(lock, [&] { return !on_the_way_.contains(key); });
}

void SlicePlaces::give_back(const json& place) noexcept {
    try {
        const auto key = key_of(place);
        const std::lock_guard lock(mutex_);
        const auto held = holds_.find(key);
        if (held == holds_.end() || --held->second > 0) {
            return;
        }
        holds_.erase(held);
        to_give_back_[key] = place;
        changed_.notify_all();
        if (state_ != nullptr) {
            state_->put(key, place.dump());
        }
    } catch (const std::exception& e) {
        spdlog::warn("smf: a place in a slice is not noted: {}", e.what());
    }
}

void SlicePlaces::run(const std::stop_token& stop) {
    bool answered = true;
    while (!stop.stop_requested()) {
        json infos = json::array();
        std::map<std::string, json> sent;
        {
            std::unique_lock lock(mutex_);
            if (!answered) {
                changed_.wait_for(lock, stop, kAskAgainAfter, [] { return false; });
            }
            if (!changed_.wait(lock, stop, [this] { return !to_give_back_.empty(); }) ||
                stop.stop_requested()) {
                return;
            }
            while (!to_give_back_.empty() && sent.size() < kPerRequest) {
                sent.insert(to_give_back_.extract(to_give_back_.begin()));
            }
            for (const auto& [key, place] : sent) {
                on_the_way_.insert(key);
                infos.push_back({{"supi", place.at("supi")},
                                 {"anType", place.at("anType")},
                                 {"pduSessionId", place.at("pduSessionId")},
                                 {"acuOperationList",
                                  json::array({{{"updateFlag", "DECREASE"},
                                                {"snssai", place.at("sNssai")}}})}});
            }
        }
        const bool before = answered;
        try {
            answered = send_({{"pduACRequestInfo", std::move(infos)}});
        } catch (const std::exception& e) {
            spdlog::warn("smf: giving places in a slice back: {}", e.what());
            answered = false;
        }
        if (before && !answered) {
            spdlog::warn("smf: the NSACF does not take places back, it is asked again every {} s",
                         kAskAgainAfter.count());
        }
        const std::lock_guard lock(mutex_);
        for (auto& [key, place] : sent) {
            on_the_way_.erase(key);
            if (!answered && !holds_.contains(key)) { // not taken again meanwhile
                to_give_back_.emplace(key, std::move(place));
            } else if (state_ != nullptr) {
                state_->remove(key);
            }
        }
        changed_.notify_all();
    }
}

} // namespace smf
