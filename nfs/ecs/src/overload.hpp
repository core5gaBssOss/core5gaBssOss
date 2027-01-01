#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "provisioning.hpp"
#include "ue_tracking/resources.hpp"

namespace ecs {

// An edge data network (EDN) with too many applications: Eecs_ACREvents, TS 29.558 V19.8.0 6.7
// (TS29558_Eecs_ACREvents.yaml), TS 23.558 V19.10.0 8.8.3.11. The ADAES tells the load of it
// (TS29549_SS_ADAE_EdgeLoadAnalytics.yaml), the operator says how much is too much, and the edge
// enabler servers (EES) in it are told which share of their applications has to move.

struct OverloadSettings {
    std::string adaes_base; // empty: the load is not followed
    std::chrono::seconds report{0};
    std::chrono::seconds pause{0}; // after a notification, so that the moves show in the load
};
tl::expected<OverloadSettings, std::string> parse_overload(const nlohmann::json& setting);

// The percentage of the applications that has to move so that `most` stay; 0: none.
int relocation_ratio(std::int64_t connections, std::int64_t most);

// Why an AcrEventsSubsc for the EES with this EESProfile cannot be used. Nothing: it can.
std::optional<std::string> acr_events_error(const nlohmann::json& subscription,
                                            const nlohmann::json& profile,
                                            const std::vector<Edn>& edns);

class Overload {
public:
    Overload(OverloadSettings settings,
             std::vector<Edn> edns,
             const std::string& nrf_base,
             const std::string& instance_id,
             std::string callback_base,
             ue_tracking::Resources& subscriptions, // Kept with an AcrEventsSubsc
             const sbi_core::http2::TlsConfig& tls);

    bool enabled() const { return !settings_.adaes_base.empty(); }
    const std::vector<Edn>& edns() const { return edns_; }
    // The data networks that somebody asks about are followed at the ADAES, others not any more;
    // ends the subscriptions whose time is over. Soon, on its own thread.
    void keep_up();
    // An EdgeNotif that came to callback_base + "/" + key. False: nothing was asked there.
    bool reported(const std::string& key, const nlohmann::json& notification);
    // The DNNs with too much load by reports that are not old.
    std::set<std::string> overloaded() const;
    void stop() { worker_.stop(); }

private:
    struct Order {
        std::string key;       // in the address for its reports
        std::string at_adaes;  // the URI of the subscription
        Clock::time_point end; // of the subscription
    };
    struct State {
        int ratio = 0;
        Clock::time_point at;
    };
    void follow();
    bool order(const std::string& dnn);
    void cancel(const Order& order);
    void tell(const std::string& dnn, int ratio);

    const OverloadSettings settings_;
    const std::vector<Edn> edns_;
    const std::string callback_base_;
    ue_tracking::Resources& subscriptions_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
    mutable std::mutex mutex_;
    std::map<std::string, Order> orders_; // by DNN
    std::map<std::string, State> states_; // by DNN
    std::atomic<bool> following_ = false;
    sbi_core::BoundedWorker worker_{100}; // last: its thread uses the others
};

} // namespace ecs
