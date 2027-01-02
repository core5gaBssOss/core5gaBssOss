#include "ue_tracking/mailbox.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <map>
#include <utility>

namespace ue_tracking {

using nlohmann::json;

namespace {

std::int64_t seconds(Clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
}
bool is_over(const json& kept) {
    return kept.at("ends") <= seconds(Clock::now()) || kept.at("left") == 0;
}
Refusal gone() {
    return {.status = 404, .why = "no such subscription", .where = ""};
}

} // namespace

Mailbox::Mailbox(nf_config::StateMap& state, Settings settings, Deliver deliver, Body body)
    : settings_(settings), deliver_(std::move(deliver)), body_(std::move(body)),
      subscriptions_(state, settings.most),
      sender_([this](const std::stop_token& stop) { send(stop); }) {}

Clock::time_point Mailbox::end_of(std::optional<Clock::time_point> wanted) const {
    const auto latest = Clock::now() + settings_.longest;
    return std::min(wanted.value_or(latest), latest);
}

// `waiting` has what it still has to hear, `taken` counts what left.
json Mailbox::stored(const Subscription& subscription) {
    return {{"owner", subscription.owner},
            {"uri", subscription.uri},
            {"content", subscription.content},
            {"ends", seconds(subscription.until)},
            {"left", subscription.most == 0 ? -1 : subscription.most}, // notifications
            {"waiting", json::array()},
            {"taken", 0}};
}

tl::expected<std::string, Refusal> Mailbox::add(const Subscription& subscription) {
    const std::lock_guard lock(changing_);
    auto id = subscriptions_.add(stored(subscription));
    if (!id.has_value()) {
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "too many subscriptions", .where = ""});
    }
    return *std::move(id);
}

tl::expected<json, Refusal> Mailbox::mine(const std::string& caller, const std::string& id) const {
    auto kept = subscriptions_.get(id);
    if (!kept.has_value() || is_over(*kept)) {
        return tl::make_unexpected(gone());
    }
    if (kept->at("owner") != caller) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "it is another server's", .where = ""});
    }
    return *std::move(kept);
}

tl::expected<json, Refusal> Mailbox::content(const std::string& caller,
                                             const std::string& id) const {
    return mine(caller, id).map([](const json& kept) { return kept.at("content"); });
}

tl::expected<void, Refusal> Mailbox::replace(const std::string& id,
                                             const Subscription& subscription) {
    const std::lock_guard lock(changing_);
    const auto before = mine(subscription.owner, id);
    if (!before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    auto kept = stored(subscription);
    kept["waiting"] = before->at("waiting"); // it happened while the old one was in force
    kept["taken"] = before->at("taken");
    if (!subscriptions_.replace(id, std::move(kept))) {
        return tl::make_unexpected(gone());
    }
    return {};
}

tl::expected<void, Refusal> Mailbox::end(const std::string& caller, const std::string& id) {
    const std::lock_guard lock(changing_);
    if (const auto before = mine(caller, id); !before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    subscriptions_.remove(id);
    return {};
}

void Mailbox::tell(const std::function<json(const Reader&)>& news) {
    const std::lock_guard lock(changing_);
    bool some = false;
    for (auto& [id, kept] : subscriptions_.all()) {
        if (is_over(kept)) {
            continue;
        }
        auto more = news({.id = id,
                          .owner = kept.at("owner").get<std::string>(),
                          .content = kept.at("content"),
                          .nothing_waits = kept.at("waiting").empty()});
        if (more.empty()) {
            continue;
        }
        auto changed = kept;
        auto& waiting = changed["waiting"];
        for (auto& one : more) {
            waiting.push_back(std::move(one));
        }
        while (waiting.size() > settings_.most_waiting) {
            waiting.erase(waiting.begin());
            changed["taken"] = changed.at("taken").get<std::int64_t>() + 1;
            spdlog::warn("news of subscription {} is lost, too much waits", id);
        }
        subscriptions_.replace(id, std::move(changed));
        some = true;
    }
    if (some) {
        {
            const std::lock_guard waking(waking_);
            news_ = true;
        }
        wake_.notify_one();
    }
}

// True: nothing is left to send to it.
bool Mailbox::send_one(const std::string& id, const json& subscription) {
    const auto& waiting = subscription.at("waiting");
    const bool over = is_over(subscription);
    if (!over) {
        if (waiting.empty()) {
            return true;
        }
        if (!deliver_(subscription.at("owner").get<std::string>(),
                      subscription.at("uri").get<std::string>(),
                      body_(id, waiting))) {
            return false;
        }
    }
    const std::lock_guard lock(changing_);
    auto latest = subscriptions_.get(id); // it may have been changed or ended meanwhile
    if (!latest.has_value()) {
        return true;
    }
    if (over) {
        if (is_over(*latest)) { // not renewed
            subscriptions_.remove(id);
        }
        return true;
    }
    const auto sent =
        subscription.at("taken").get<std::int64_t>() + static_cast<std::int64_t>(waiting.size());
    auto& rest = (*latest)["waiting"];
    for (auto at = latest->at("taken").get<std::int64_t>(); at < sent && !rest.empty(); ++at) {
        rest.erase(rest.begin());
    }
    (*latest)["taken"] = std::max(sent, latest->at("taken").get<std::int64_t>());
    if (const auto left = latest->at("left").get<std::int64_t>(); left > 0) {
        (*latest)["left"] = left - 1;
    }
    const bool done = latest->at("left") == 0;
    const bool all = rest.empty();
    if (done) {
        subscriptions_.remove(id); // it has heard all that it asked for
    } else {
        subscriptions_.replace(id, *std::move(latest));
    }
    return done || all;
}

void Mailbox::send(const std::stop_token& stop) {
    std::map<std::string, Clock::time_point> later; // who did not take a notification
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(waking_);
            wake_.wait_for(lock, stop, settings_.again, [this] { return news_; });
            news_ = false;
        }
        const auto all = subscriptions_.all();
        std::erase_if(later, [&](const auto& one) { return !all.contains(one.first); });
        for (const auto& [id, subscription] : all) {
            if (stop.stop_requested()) {
                return;
            }
            if (const auto known = later.find(id);
                known != later.end() && known->second > Clock::now()) {
                continue;
            }
            if (send_one(id, subscription)) {
                later.erase(id);
            } else {
                later[id] = Clock::now() + settings_.again;
            }
        }
    }
}

} // namespace ue_tracking
