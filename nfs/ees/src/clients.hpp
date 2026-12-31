#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "registrations.hpp"

namespace ees {

// The registration of a phone's Edge Enabler Client (EEC), TS 24.558 V19.5.0 5.2.

// Why an EECRegistration of TS24558_Eees_EECRegistration.yaml cannot be used, which its generated
// type does not check. The text says what is wrong.
std::optional<std::string> client_error(const nlohmann::json& registration);

struct Served {
    nlohmann::json unfulfilled = nlohmann::json::array(); // UnfulfilledAcProfile, one for each
    // DiscoveredEas: one for each application client that has a server.
    nlohmann::json chosen = nlohmann::json::array();
    bool any = true; // one application client has a server, or none was named
};
// Which application clients ("acProfs") the registered servers can serve: 5.2.2.2.2 c) 1).
Served serve(const nlohmann::json& registration,
             const std::vector<Registrations::Registration>& servers);

// What the EES keeps of a registration.
struct Client {
    std::string owner; // the NF instance ID in the access token
    std::string context_id;
    std::optional<Registrations::Clock::time_point> expires;
    nlohmann::json content; // EECRegistration as it was asked for
    // What it declared to use: application client -> easId, endPt and, chosen by the phone or the
    // EES, ways (ACRScenario).
    nlohmann::json used = nlohmann::json::object();
    bool over(Registrations::Clock::time_point now) const {
        return expires.has_value() && *expires <= now;
    }
};
nlohmann::json to_json(const Client& client);
Client client_of(const nlohmann::json& stored);

} // namespace ees
