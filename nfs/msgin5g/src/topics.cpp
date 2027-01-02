#include "topics.hpp"

#include "sbi_core/datetime.hpp"

#include <set>

#include "TS29538_MSGS_TopiclistEvent.hpp"

namespace msgin5g {

using nlohmann::json;
using Status = sbi_gen::UpdateStatus;

namespace {

std::string key_of(const json& address) {
    return address.at("addrType").get<std::string>() + " " + address.at("addr").get<std::string>();
}

tl::expected<std::optional<Clock::time_point>, Refusal> wanted_end(const json& body,
                                                                   Clock::time_point now) {
    if (!body.contains("exprTime")) {
        return std::nullopt;
    }
    const auto wanted = sbi_core::parse_rfc3339(body.at("exprTime").get<std::string>());
    if (!wanted || *wanted <= now) {
        return tl::unexpected(Refusal{400, "exprTime must be a time in the future", "/exprTime"});
    }
    return wanted;
}

} // namespace

Topics::Topics(nf_config::StateMap& state, Settings settings, ue_tracking::Mailbox& lists)
    : state_(state), settings_(settings), lists_(lists) {
    for (const auto& [topic, text] : state_.load()) {
        for (const auto& [key, one] : json::parse(text).items()) {
            topics_[topic].emplace(
                key,
                Subscriber{.address = one.at("address"),
                           .until = Clock::from_time_t(one.at("until").get<std::time_t>())});
        }
    }
}

void Topics::keep(const std::string& topic) {
    json out = json::object();
    for (const auto& [key, one] : topics_.at(topic)) {
        out[key] = {{"address", one.address}, {"until", Clock::to_time_t(one.until)}};
    }
    state_.put(topic, out.dump());
}

void Topics::tell(const std::string& topic, const std::string& status) {
    lists_.tell([&](const ue_tracking::Mailbox::Reader&) {
        return json::array({{{"msgTopic", topic}, {"updateStat", status}}});
    });
}

json Topics::notification(const json& news) {
    return {{"msgTopics", news}};
}

tl::expected<Clock::time_point, Refusal> Topics::subscribe(const json& body,
                                                           Clock::time_point now) {
    const auto wanted = wanted_end(body, now);
    if (!wanted) {
        return tl::unexpected(wanted.error());
    }
    sweep(now);
    const auto until = std::min(wanted->value_or(now + settings_.longest), now + settings_.longest);
    const auto& address = body.at("oriAddr");
    const auto key = key_of(address);
    const auto wishes = body.at("msgTopics").get<std::set<std::string>>();
    const std::scoped_lock lock(mutex_);
    // All of them or none.
    std::size_t fresh = 0;
    for (const auto& topic : wishes) {
        if (topic.empty() || topic.size() > 1000) {
            return tl::unexpected(Refusal{400, "a topic has 1 to 1000 characters", "/msgTopics"});
        }
        const auto it = topics_.find(topic);
        fresh += it == topics_.end() ? 1 : 0;
        if (it != topics_.end() && !it->second.contains(key) &&
            it->second.size() >= settings_.most_subscribers) {
            return tl::unexpected(Refusal{503, "too many want " + topic, ""});
        }
    }
    if (topics_.size() + fresh > settings_.most) {
        return tl::unexpected(Refusal{503, "there are too many topics", ""});
    }
    for (const auto& topic : wishes) {
        const bool created = !topics_.contains(topic);
        topics_[topic].insert_or_assign(key, Subscriber{.address = address, .until = until});
        keep(topic);
        if (created) {
            tell(topic, Status::CREATED);
        }
    }
    return until;
}

tl::expected<void, Refusal> Topics::unsubscribe(const json& body, Clock::time_point now) {
    sweep(now);
    const auto key = key_of(body.at("oriAddr"));
    const std::scoped_lock lock(mutex_);
    std::size_t ended = 0;
    for (const auto& topic : body.at("msgTopics").get<std::set<std::string>>()) {
        const auto it = topics_.find(topic);
        if (it == topics_.end() || it->second.erase(key) == 0) {
            continue;
        }
        ++ended;
        if (it->second.empty()) {
            topics_.erase(it);
            state_.remove(topic);
            tell(topic, Status::DELETED);
        } else {
            keep(topic);
        }
    }
    if (ended == 0) {
        return tl::unexpected(Refusal{404, "there is no such subscription", ""});
    }
    return {};
}

std::vector<json> Topics::subscribers(const std::string& topic, Clock::time_point now) {
    const std::scoped_lock lock(mutex_);
    std::vector<json> out;
    if (const auto it = topics_.find(topic); it != topics_.end()) {
        for (const auto& [key, one] : it->second) {
            if (one.until > now) {
                out.push_back(one.address);
            }
        }
    }
    return out;
}

void Topics::sweep(Clock::time_point now) {
    const std::scoped_lock lock(mutex_);
    for (auto it = topics_.begin(); it != topics_.end();) {
        const auto ended =
            std::erase_if(it->second, [&](const auto& one) { return one.second.until <= now; });
        if (it->second.empty()) {
            const auto topic = it->first;
            it = topics_.erase(it);
            state_.remove(topic);
            tell(topic, Status::DELETED);
            continue;
        }
        if (ended > 0) {
            keep(it->first);
        }
        ++it;
    }
}

tl::expected<std::string, Refusal>
Topics::subscribe_to_list(const std::string& caller, const json& body, Clock::time_point now) {
    const auto wanted = wanted_end(body, now);
    if (!wanted) {
        return tl::unexpected(wanted.error());
    }
    const auto uri = body.at("notificationURI").get<std::string>();
    if (!uri.starts_with("https://")) {
        return tl::unexpected(
            Refusal{400, "notificationURI must be an https URI", "/notificationURI"});
    }
    // No topic may change between the list and the first news after it.
    const std::scoped_lock lock(mutex_);
    std::string old;
    lists_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        if (reader.owner == caller &&
            reader.content.at("oriAddr").at("addr") == body.at("oriAddr").at("addr")) {
            old = reader.id;
        }
        return json::array();
    });
    const ue_tracking::Mailbox::Subscription subscription{
        .owner = caller, .uri = uri, .content = body, .until = lists_.end_of(*wanted), .most = 0};
    if (!old.empty() && lists_.replace(old, subscription)) {
        return old;
    }
    const auto id = lists_.add(subscription);
    if (!id) {
        return id;
    }
    lists_.tell([&](const ue_tracking::Mailbox::Reader& reader) {
        json all = json::array();
        if (reader.id == *id) { // the first time: all there are
            for (const auto& [topic, subscribers] : topics_) {
                all.push_back({{"msgTopic", topic}, {"updateStat", Status::CREATED}});
            }
        }
        return all;
    });
    return id;
}

} // namespace msgin5g
