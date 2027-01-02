#pragma once

// Brings messages and reports to where they belong (TS 23.554 V19.8.0 8.3, 8.7): to applications,
// to the gateways that know the devices, and to other MSGin5G servers. What nobody takes now is
// kept and tried again, when its sender wants that (8.3.6).

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

#include "directory.hpp"
#include "nf_config/state_map.hpp"
#include "registrations.hpp"

namespace msgin5g {

class Exchange {
public:
    struct Settings {
        std::size_t most = 0; // messages that are kept
        std::size_t most_recipients = 0;
        std::chrono::seconds retry{0};
        std::chrono::seconds longest{0}; // that a message is kept
        std::size_t workers = 1;
        std::size_t most_remembered = 100'000; // message IDs
    };
    // The HTTP status of a POST, or why there is none.
    using Post = std::function<tl::expected<int, std::string>(const std::string& url,
                                                              const nlohmann::json&)>;
    struct Peers {
        Post post;
        std::function<std::shared_ptr<const Directory>()> directory;
        std::function<std::optional<Registrations::Registered>(const std::string& as_svc_id)>
            registered;
        // The service IDs in a group or why it cannot be read.
        std::function<tl::expected<std::vector<std::string>, std::string>(const std::string&)>
            group;
        std::function<std::vector<nlohmann::json>(const std::string& topic)> subscribers;
        // By kind of recipient, and "delivered", "stored" or "failed".
        std::function<void(const std::string& kind, const std::string& result)> count;
    };

    Exchange(nf_config::StateMap& state, Settings settings, Peers peers);

    // `message`: ASMessageDelivery or UEMessageDelivery. `from_server`: another MSGin5G server sent
    // it; then it does not go on to a third one. Returns MessageDeliveryAck.
    nlohmann::json take(const nlohmann::json& message, bool from_server);
    // `report`: DeliveryStatusReport. Returns MessageDeliveryAck.
    nlohmann::json take_report(const nlohmann::json& report, bool from_server);
    // An application is back.
    void wake(const std::string& service_id);
    std::size_t kept() const;

private:
    enum class Result { Taken, Later, Never };
    struct Attempt {
        Result result;
        std::string why;
    };
    struct Item {
        nlohmann::json message;
        nlohmann::json to; // Address
        bool report = false;
        bool from_server = false;
        bool repeat = false; // also after the first attempt
        Clock::time_point until;
        Clock::time_point next;
    };

    Attempt attempt(const Item& item) const;
    Attempt to_application(const Item& item) const;
    Attempt post(const std::string& url, const nlohmann::json& body) const;
    void give_up(const Item& item, const std::string& why);
    nlohmann::json take_one(Item item);
    bool keep(Item item);
    void run(const std::stop_token& stop);
    static nlohmann::json stored(const Item& item);

    nf_config::StateMap& state_;
    const Settings settings_;
    const Peers peers_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::map<std::string, Item> items_; // those at work are not in `due_`
    std::set<std::pair<Clock::time_point, std::string>> due_;
    std::map<std::string, Clock::time_point> silent_; // recipients that did not answer
    std::map<std::string, nlohmann::json> answered_;  // by message, for one that comes again
    std::deque<std::string> order_;                   // of `answered_`
    std::vector<std::jthread> workers_;               // last: they use the others
};

} // namespace msgin5g
