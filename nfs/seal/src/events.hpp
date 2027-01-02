#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "groups.hpp"
#include "ue_tracking/report_rules.hpp"
#include "ue_tracking/resources.hpp"
#include "val_services.hpp"

namespace seal {

// SS_Events, TS 29.549 V19.9.0 7.5.1 (TS29549_SS_Events.yaml): an application server hears of new,
// changed and ended groups, and of changed profiles. What a subscriber has to hear is kept with its
// subscription until it took it, so a pause of either side loses nothing.
class Events {
public:
    struct Settings {
        std::size_t most = 0; // subscriptions
        std::chrono::seconds longest{0};
        std::size_t most_waiting = 100;        // events of one subscription; the oldest goes
        std::chrono::milliseconds again{5000}; // after a notification that was not taken
    };
    // Sends a notification to `uri`. True: it was taken. Called on one thread.
    using Deliver = std::function<bool(
        const std::string& owner, const std::string& uri, const nlohmann::json& notification)>;
    struct Subscription {
        std::string id;
        nlohmann::json content; // SEALEventSubscription, with the time of its end
    };

    Events(nf_config::StateMap& state, Settings settings, const Groups& groups, Deliver deliver);

    tl::expected<Subscription, Refusal>
    subscribe(const ValServices& services, const std::string& caller, nlohmann::json content);
    tl::expected<nlohmann::json, Refusal> replace(const ValServices& services,
                                                  const std::string& caller,
                                                  const std::string& id,
                                                  nlohmann::json content);
    // `patch`: SEALEventSubscriptionPatch.
    tl::expected<nlohmann::json, Refusal> change(const ValServices& services,
                                                 const std::string& caller,
                                                 const std::string& id,
                                                 const nlohmann::json& patch);
    tl::expected<void, Refusal> end(const std::string& caller, const std::string& id);

    // `before` and `after`: VALGroupDocument, null for a new or an ended group.
    void
    group(const ValServices& services, const nlohmann::json& before, const nlohmann::json& after);
    void profiles(const ValServices& before, const ValServices& after);

private:
    struct Checked {
        nlohmann::json content;
        nlohmann::json reports; // array(SEALEventDetail) for an answer at once
        ue_tracking::Rules rules;
    };
    tl::expected<Checked, Refusal>
    checked(const ValServices& services, const std::string& caller, nlohmann::json content) const;
    nlohmann::json stored(const std::string& caller, const Checked& wanted) const;
    tl::expected<nlohmann::json, Refusal> put(const ValServices& services,
                                              const std::string& caller,
                                              const std::string& id,
                                              nlohmann::json content);
    tl::expected<nlohmann::json, Refusal> mine(const std::string& caller,
                                               const std::string& id) const;
    // `detail`: SEALEventDetail for a subscriber with this EventSubscription; null: nothing.
    void tell(const std::function<nlohmann::json(const std::string& owner,
                                                 const nlohmann::json& event)>& detail);
    void send(const std::stop_token& stop);
    bool send_one(const std::string& id, nlohmann::json subscription);

    const Settings settings_;
    const Groups& groups_;
    const Deliver deliver_;
    std::mutex changing_; // of a stored subscription
    ue_tracking::Resources subscriptions_;
    std::mutex waking_;
    std::condition_variable_any wake_;
    bool news_ = true;    // some may wait since before the start
    std::jthread sender_; // last: it uses the others
};

} // namespace seal
