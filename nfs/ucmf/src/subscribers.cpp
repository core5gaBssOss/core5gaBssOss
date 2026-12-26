#include "subscribers.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <thread>

namespace ucmf {

using nlohmann::json;

namespace {

std::int64_t seconds(Subscribers::Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count();
}

} // namespace

Subscribers::Subscribers(sbi_core::http2::Client& client,
                         nf_config::StateMap& state,
                         std::size_t most)
    : client_(client), state_(state), most_(most) {
    for (const auto& [id, value] : state_.load()) {
        const auto stored = json::parse(value);
        all_[id] = {
            stored.at("uri").get<std::string>(),
            Clock::time_point(std::chrono::seconds(stored.at("expires").get<std::int64_t>()))};
    }
}

std::optional<std::string> Subscribers::add(const std::string& uri, Clock::time_point expires) {
    const std::lock_guard lock(mutex_);
    std::erase_if(all_, [&](const auto& s) {
        const bool over = s.second.expires <= Clock::now();
        if (over) {
            state_.remove(s.first);
        }
        return over;
    });
    if (all_.size() >= most_) {
        return std::nullopt;
    }
    auto id = sbi_core::generate_uuid_v4();
    all_[id] = {uri, expires};
    state_.put(id, json{{"uri", uri}, {"expires", seconds(expires)}}.dump());
    return id;
}

bool Subscribers::remove(const std::string& id) {
    const std::lock_guard lock(mutex_);
    state_.remove(id);
    return all_.erase(id) > 0;
}

void Subscribers::notify(const json& notification, const std::string& id) {
    const auto body = notification.dump();
    const std::lock_guard lock(mutex_);
    for (const auto& [subscription, to] : all_) {
        if ((!id.empty() && subscription != id) || to.expires <= Clock::now()) {
            continue;
        }
        if (!worker_.try_post(
                [this, subscription, uri = to.uri, body] { send(subscription, uri, body); })) {
            spdlog::error("ucmf: too many notifications wait, one to {} is lost", to.uri);
        }
    }
}

void Subscribers::send(const std::string& id, const std::string& uri, const std::string& body) {
    constexpr int kAttempts = 3;
    for (int attempt = 1; attempt <= kAttempts; ++attempt) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = uri;
        req.headers.emplace("content-type", "application/json");
        req.body = body;
        const auto resp = client_.send(req);
        if (resp.has_value() && resp->status >= 200 && resp->status < 300) {
            return;
        }
        if (resp.has_value() && resp->status == 404) { // the consumer does not know it any more
            static_cast<void>(remove(id));
            return;
        }
        spdlog::warn("ucmf: notification to {} (attempt {}): {}",
                     uri,
                     attempt,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        std::this_thread::sleep_for(std::chrono::milliseconds(200 * attempt));
    }
}

} // namespace ucmf
