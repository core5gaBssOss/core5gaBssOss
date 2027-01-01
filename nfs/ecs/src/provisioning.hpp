#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

// Which edge enabler servers a phone can use, and what it is told of them: TS 23.558 V19.10.0
// 8.3.3.2.2 and 8.8.3.3, TS 24.558 V19.5.0 7.2.2.2.2, TS 29.558 V19.8.0 6.3.2.2.2.
namespace ecs {

using Clock = std::chrono::system_clock;

// What an EESProfile (TS29558_Eecs_EESRegistration.yaml) must fulfil and its generated type does
// not check. The text says what is wrong.
std::optional<std::string> profile_error(const nlohmann::json& profile);

// An edge data network of the operator, for the EDNConInfo of an answer.
struct Edn {
    std::string dnn;
    nlohmann::json snssai;                          // null: none
    nlohmann::json dnais = nlohmann::json::array(); // its EESs are found by them
    nlohmann::json tais = nlohmann::json::array();  // where a phone can reach it; empty: not told
    std::int64_t most_connections = 0; // of applications; more is an overload; 0: no limit
};
tl::expected<std::vector<Edn>, std::string> parse_edns(const nlohmann::json& setting);
// The data network the server says it is in, else the one that has a DNAI of it, else the first.
const Edn* network_of(const nlohmann::json& profile, const std::vector<Edn>& edns);

// Where a phone is, as far as it is known.
struct Place {
    nlohmann::json plmns = nlohmann::json::array();
    nlohmann::json tais = nlohmann::json::array();
    nlohmann::json ncgis = nlohmann::json::array();
    nlohmann::json ecgis = nlohmann::json::array();
    // The network alone says little: it does not count.
    bool known() const { return !tais.empty() || !ncgis.empty() || !ecgis.empty(); }
};
void add_user_location(Place& place, const nlohmann::json& user_location); // UserLocation
void add_area(Place& place, const nlohmann::json& network_area);           // NetworkAreaInfo

// What a server has to have. Empty: it does not matter.
struct Wanted {
    nlohmann::json ac_profiles = nlohmann::json::array(); // ACProfile
    nlohmann::json scenarios = nlohmann::json::array();   // ACRScenario of the phone's client
    nlohmann::json providers = nlohmann::json::array();   // ecspIds
    std::string satellite;
    std::string dnai;
    std::string not_ees;            // the source server, when a target is looked for
    std::set<std::string> not_dnns; // data networks that are overloaded, for the same
    Place place;
    nlohmann::json user_location = nlohmann::json::object(); // UserLocation, for a partner
};
// The part of a request or subscription that does not depend on the place.
Wanted wanted_of(const nlohmann::json& request);
// An attribute that asks for something this server does not have, or nothing.
std::optional<std::string> not_supported(const nlohmann::json& request);

bool serves(const nlohmann::json& profile, const Wanted& wanted);

struct Server {
    nlohmann::json profile; // EESProfile
    std::optional<Clock::time_point> expires;
};
// The EDNConfigInfo of those that serve, one for each data network, those of a provider the
// application prefers first. `valid`: for how long a phone may keep it, 0 for no limit.
nlohmann::json edn_configuration(const std::vector<Server>& servers,
                                 const Wanted& wanted,
                                 const std::vector<Edn>& edns,
                                 Clock::time_point now,
                                 std::chrono::seconds valid);
// The same without the times, to see whether a phone has to be told.
nlohmann::json without_times(nlohmann::json configuration);

// Whether the stored CommonEASBinding is the common server that `wanted` (another one, or what a
// query says) is about: TS 23.558 8.20.2.2 and 8.20.2.3.
bool same_common(const nlohmann::json& stored, const nlohmann::json& wanted);
// Why the commEasBdlInfo in it cannot be used, or nothing.
std::optional<std::string> wrong_bundle(const nlohmann::json& binding);

} // namespace ecs
