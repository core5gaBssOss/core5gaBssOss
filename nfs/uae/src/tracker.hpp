#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "nf_config/state_map.hpp"

namespace uae {

// What is known of a UAV.
struct UavState {
    nlohmann::json location = nlohmann::json::object(); // LocationInfo, the last one
    std::string status;                                 // MonitoringType, the last event
    std::string status_time;                            // DateTime
};

// A MonitoringNotification of the NEF (TS29122_MonitoringEvent.yaml) as a change of the state.
// False: nothing in it is about a UAV's place or connection.
bool apply_reports(UavState& state, const nlohmann::json& notification, const std::string& now);

// Follows UAVs (TS 23.255 V19.5.0 7.5.2.1) with the 3gpp-monitoring-event API of the NEF, which
// stands in for the SEAL servers of TS 23.434 there: location, loss of connectivity and
// reachability of each.
class Tracker {
public:
    using Clock = std::chrono::system_clock;
    using Changed = std::function<void(const std::string& gpsi)>;

    // Throws when `state` cannot be read. `changed` runs on the thread of the notification.
    Tracker(sbi_core::http2::Client& client,
            std::string nef_base,
            const std::string& nrf_base,
            std::string own_id,
            std::string callback_base,
            nf_config::StateMap& state,
            Changed changed);

    // Subscribes for those that are wanted and not followed, and ends what is not wanted. Called
    // again until true.
    bool follow(const std::set<std::string>& wanted);
    // False: nobody follows this UAV.
    bool notified(const std::string& gpsi, const nlohmann::json& notification);
    std::optional<UavState> state_of(const std::string& gpsi) const;
    std::map<std::string, UavState> all() const;

private:
    struct Followed {
        std::map<std::string, std::string> subscriptions; // MonitoringType: URI at the NEF
        std::optional<Clock::time_point> until;           // the first of them to expire
        UavState state;
    };

    bool subscribe(const std::string& gpsi, const std::string& type);
    bool unsubscribe(const std::string& uri);
    void store(const std::string& gpsi, const Followed& followed);

    // False: no answer. Its YAML names no scope and no NF type for the API, so no default token.
    bool send(sbi_core::http2::ClientRequest req, sbi_core::http2::ClientResponse& out);

    sbi_core::http2::Client& client_;
    sbi_core::OAuth2Client oauth_;
    const std::string nef_base_, own_id_, callback_base_;
    nf_config::StateMap& stored_;
    const Changed changed_;
    std::mutex following_; // one follow() at a time
    mutable std::mutex mutex_;
    std::map<std::string, Followed> uavs_;
};

} // namespace uae
