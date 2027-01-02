#pragma once

#include <nlohmann/json.hpp>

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
    std::string profile; // the application's own text
    std::string service_information;

    bool is(const nlohmann::json& target) const; // ValTargetUe
    nlohmann::json target() const;               // ValTargetUe: the user, or else the UE
};

struct ValService {
    std::string id;
    std::set<std::string> servers; // who may act for it: NF instance IDs, or API invoker IDs
    std::vector<ValUser> users;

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
