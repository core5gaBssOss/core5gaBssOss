#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>

#include "ue_tracking/report_rules.hpp"
#include "ue_tracking/resources.hpp"

namespace ue_tracking {

// Why something is not done, as an HTTP status.
struct Refusal {
    int status = 400;
    std::string why;
    std::string where; // JSON pointer of the attribute, for 400
};

// Subscriptions, each with what its subscriber still has to hear. That is stored until the
// subscriber took it, so a pause of either side loses nothing.
class Mailbox {
public:
    struct Settings {
        std::size_t most = 0; // subscriptions
        std::chrono::seconds longest{0};
        std::size_t most_waiting = 100;        // news of one subscription; the oldest goes
        std::chrono::milliseconds again{5000}; // after a notification that was not taken
    };
    // Sends a notification to `uri`. True: it was taken. Called on one thread.
    using Deliver = std::function<bool(
        const std::string& owner, const std::string& uri, const nlohmann::json& notification)>;
    // The notification with `news`, an array.
    using Body = std::function<nlohmann::json(const std::string& id, const nlohmann::json& news)>;
    struct Subscription {
        std::string owner;
        std::string uri;
        nlohmann::json content;
        Clock::time_point until;
        int most = 0; // notifications; 0: no limit
    };

    // Throws when `state` cannot be read.
    Mailbox(nf_config::StateMap& state, Settings settings, Deliver deliver, Body body);

    // When a subscription ends that wants to live until `wanted`.
    Clock::time_point end_of(std::optional<Clock::time_point> wanted) const;
    tl::expected<std::string, Refusal> add(const Subscription& subscription); // its ID
    // The content of a subscription of `caller`.
    tl::expected<nlohmann::json, Refusal> content(const std::string& caller,
                                                  const std::string& id) const;
    // What waits is still sent.
    tl::expected<void, Refusal> replace(const std::string& id, const Subscription& subscription);
    tl::expected<void, Refusal> end(const std::string& caller, const std::string& id);

    struct Reader {
        std::string id;
        std::string owner;
        nlohmann::json content;
        bool nothing_waits = true;
    };
    // `news`: array with what this subscriber has to hear. It must not call the mailbox.
    void tell(const std::function<nlohmann::json(const Reader&)>& news);

private:
    static nlohmann::json stored(const Subscription& subscription);
    tl::expected<nlohmann::json, Refusal> mine(const std::string& caller,
                                               const std::string& id) const;
    void send(const std::stop_token& stop);
    bool send_one(const std::string& id, const nlohmann::json& subscription);

    const Settings settings_;
    const Deliver deliver_;
    const Body body_;
    std::mutex changing_; // of a stored subscription
    Resources subscriptions_;
    std::mutex waking_;
    std::condition_variable_any wake_;
    bool news_ = true;    // some may wait since before the start
    std::jthread sender_; // last: it uses the others
};

} // namespace ue_tracking
