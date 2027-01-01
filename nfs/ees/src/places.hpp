#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>

#include "ue_tracking/resources.hpp"

namespace ees {

// Where a phone is, for the application servers: Eees_UELocation, TS 29.558 V19.8.0 5.3
// (TS29558_Eees_UELocation.yaml).

// What a LocationRequest or LocationSubscription asks for that cannot be done. Nothing: it can.
std::optional<std::string> place_error(const nlohmann::json& request);
std::optional<std::string> place_events_error(const nlohmann::json& subscription);
// The same for its `eventReq` (ReportingInformation), which other subscriptions have too.
std::optional<std::string> event_request_error(const nlohmann::json& subscription);

// What is kept of a LocationSubscription.
struct PlaceWatch {
    std::string owner; // the NF instance ID in the access token
    std::optional<std::chrono::system_clock::time_point> expires;
    nlohmann::json content;
    nlohmann::json told = nlohmann::json::object(); // the UserLocation that it knows
    std::int64_t reports = 0;                       // how many it has got
    bool over(std::chrono::system_clock::time_point now) const;
};
nlohmann::json to_json(const PlaceWatch& watch);
PlaceWatch place_watch_of(const nlohmann::json& stored);

class Places {
public:
    using Place = std::function<nlohmann::json(const std::string& gpsi)>;
    using Send = std::function<bool(const std::string& uri, const nlohmann::json& body)>;
    using Told = std::function<void(const PlaceWatch& watch)>;

    explicit Places(ue_tracking::Resources& kept) : kept_(kept) {}

    // The phones that have to be followed.
    std::set<std::string> phones() const;
    // Tells who does not know yet where a phone is now. `place`: its UserLocation, empty: not
    // known.
    void tell(const Place& place, const Send& send, const Told& told);
    // Forgets what is over. True: something was.
    bool expire();

private:
    ue_tracking::Resources& kept_;
};

} // namespace ees
