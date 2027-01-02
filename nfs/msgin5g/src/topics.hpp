#pragma once

// Who wants the messages of which topic (TS 23.554 V19.8.0 8.8), and the other servers that hear
// which topics there are (MSGS_TopiclistEvent, TS 29.538 V19.4.0 5.4).

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "registrations.hpp"

namespace msgin5g {

class Topics {
public:
    struct Settings {
        std::size_t most = 0;             // topics
        std::size_t most_subscribers = 0; // of one topic
        std::chrono::seconds longest{0};
    };
    // `lists`: the subscriptions of other servers.
    Topics(nf_config::StateMap& state, Settings settings, ue_tracking::Mailbox& lists);

    // `body`: TopicSubscription. Returns until when.
    tl::expected<Clock::time_point, Refusal> subscribe(const nlohmann::json& body,
                                                       Clock::time_point now);
    // `body`: TopicUnsubscription.
    tl::expected<void, Refusal> unsubscribe(const nlohmann::json& body, Clock::time_point now);
    std::vector<nlohmann::json> subscribers(const std::string& topic, Clock::time_point now);
    void sweep(Clock::time_point now);

    // `body`: TopicListSubscription. A server has one: a new one takes its place.
    tl::expected<std::string, Refusal>
    subscribe_to_list(const std::string& caller, const nlohmann::json& body, Clock::time_point now);

    // TopicListNotification of `news`, for the mailbox.
    static nlohmann::json notification(const nlohmann::json& news);

private:
    struct Subscriber {
        nlohmann::json address;
        Clock::time_point until;
    };
    void keep(const std::string& topic);
    void tell(const std::string& topic, const std::string& status);

    nf_config::StateMap& state_;
    const Settings settings_;
    ue_tracking::Mailbox& lists_;
    std::mutex mutex_;
    std::map<std::string, std::map<std::string, Subscriber>> topics_;
};

} // namespace msgin5g
