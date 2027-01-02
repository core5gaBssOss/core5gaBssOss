#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace seal {

// The setting `val_services`: what the configuration management server knows (TS 23.434 V19.8.0
// clause 11). TS 29.549 has no interface that writes profiles, so the operator keeps them.

// A user or a phone of a vertical application (VAL).
struct ValUser {
    std::string user_id; // the VAL user, or empty
    std::string ue_id;   // the VAL UE, or empty; one of the two is there
    std::string gpsi;    // who it is in the 5G system, for 5G LAN groups; or empty
    std::string profile; // the application's own text
    std::string service_information;

    bool is(const nlohmann::json& target) const; // ValTargetUe
    nlohmann::json target() const;               // ValTargetUe: the user, or else the UE
};

// What a 5G LAN group of a service gets (TS 23.434 V19.8.0 10.3.2.2).
struct Lan {
    std::string dnn;
    nlohmann::json snssai;
    std::string os_id; // OsId: the applications below run on it
    std::vector<std::string> app_ids;
};

struct ValService {
    std::string id;
    std::set<std::string> servers; // who may act for it: NF instance IDs, or API invoker IDs
    std::vector<ValUser> users;
    bool follow_places = false; // all its users, for who asks who is near a place
    std::optional<Lan> lan;     // nothing: its groups cannot be 5G LAN groups

    const ValUser* find(const nlohmann::json& target) const;
};

using ValServices = std::vector<ValService>;

tl::expected<ValServices, std::string> parse_val_services(const nlohmann::json& setting);

const ValService* find_service(const ValServices& services, const std::string& id);
// The IDs of the services that `caller` acts for.
std::set<std::string> services_of(const ValServices& services, const std::string& caller);

// array(ProfileDoc) of `target` in the services `of`.
nlohmann::json profiles(const ValServices& services,
                        const std::set<std::string>& of,
                        const nlohmann::json& target);

// array(ValServiceData), TS 29.549 7.3.2.2.2.3.1. An empty set does not select. A user with other
// information in each service is there once for each.
nlohmann::json service_data(const ValServices& services,
                            const std::set<std::string>& ues,
                            const std::set<std::string>& users,
                            const std::set<std::string>& ids);

} // namespace seal
