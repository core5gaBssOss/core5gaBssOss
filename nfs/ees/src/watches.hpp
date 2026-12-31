#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "nf_config/state_map.hpp"
#include "places.hpp"
#include "registrations.hpp"
#include "ue_tracking/locator.hpp"
#include "ue_tracking/resources.hpp"
#include "ue_tracking/tracker.hpp"

namespace ees {

// Phones that want to hear of changes of the application servers: Eees_EASDiscovery_Subscribe and
// _Notify, TS 24.558 V19.5.0 5.3.2.3 to 5.3.2.6 (TS24558_Eees_EASDiscovery.yaml).

// Why an EasDiscoverySubscription cannot be used. Nothing: it can.
std::optional<std::string> watch_error(const nlohmann::json& subscription);

// What the EES keeps of a subscription.
struct Watch {
    std::string owner; // the NF instance ID in the access token
    std::optional<Registrations::Clock::time_point> expires;
    nlohmann::json content;                          // EasDiscoverySubscription
    nlohmann::json told = nlohmann::json::object();  // what the phone knows, as watched() says it
    nlohmann::json place = nlohmann::json::object(); // UserLocation, until the NEF follows it
    bool over(Registrations::Clock::time_point now) const {
        return expires.has_value() && *expires <= now;
    }
};
nlohmann::json to_json(const Watch& watch);
Watch watch_of(const nlohmann::json& stored);

struct Seen {
    nlohmann::json state = nlohmann::json::object(); // key: what is watched of it
    nlohmann::json found = nlohmann::json::object(); // key: DiscoveredEas
};
// The servers that the subscription is about for a phone at `place` (UserLocation, empty: not
// known). EAS_AVAILABILITY_CHANGE: which there are. EAS_DYNAMIC_INFO_CHANGE: the parts of their
// profiles that easDynInfoFilter names, all of them without it. A server with a service area is
// left out while nobody knows where the phone is: "the EES shall not include this EAS".
Seen watched(const nlohmann::json& subscription,
             const nlohmann::json& place,
             const std::vector<Registrations::Registration>& servers);
// The discoveredEas of a notification; empty: there is nothing to tell.
nlohmann::json news(const nlohmann::json& subscription,
                    const nlohmann::json& told,
                    const Seen& now,
                    std::size_t most);

class Watches {
public:
    struct Settings {
        std::string nef_base; // empty: the place of a phone is not asked for
        std::string nrf_base;
        std::string instance_id;
        std::string callback_base;
        std::size_t most_found = 10;
    };
    // Throws when `phones` cannot be read.
    Watches(Settings settings,
            const Registrations& servers,
            ue_tracking::Resources& subscriptions,
            nf_config::StateMap& phones,
            const sbi_core::http2::TlsConfig& tls);

    // Those who want to know where a phone is, for the same phones and with the same threads.
    // Before the first of them.
    void also(Places& places, Places::Told told);
    // The UserLocation of a phone, asked for if nobody follows it; empty: nobody says it.
    nlohmann::json locate(const std::string& gpsi);
    // Of a new or changed subscription: where the phone is, and what it is taken to know.
    void begin(Watch& watch);
    bool reported(const std::string& gpsi, const nlohmann::json& notification) {
        return tracker_.notified(gpsi, notification);
    }
    // Something changed: whoever has to be told is, soon.
    void changed();
    // The phones that have subscriptions are followed, others not any more.
    void follow_soon();
    // Forgets what was not renewed.
    void expire();
    // Before what it uses ends.
    void stop();

private:
    nlohmann::json place_of(const Watch& watch) const;
    void tell();
    bool send(const std::string& uri, const nlohmann::json& body);

    const Settings settings_;
    Places* places_ = nullptr;
    Places::Told places_told_;
    const Registrations& servers_;
    ue_tracking::Resources& subscriptions_;
    sbi_core::http2::Client nef_client_;
    sbi_core::http2::Client phones_client_;
    ue_tracking::Locator locator_;
    ue_tracking::Tracker tracker_;
    std::atomic<bool> telling_ = false;
    // Last: their threads end before what they use does.
    sbi_core::BoundedWorker notices_{100};
    sbi_core::BoundedWorker follows_{100};
};

} // namespace ees
