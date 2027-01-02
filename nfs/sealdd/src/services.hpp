#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace sealdd {

using Clock = std::chrono::system_clock;

// A user or a phone of an application service, by the names that the service gives it.
struct User {
    std::string user_id, ue_id; // one of them may be empty
    std::string gpsi;           // who it is in the 5G system

    nlohmann::json target() const; // ValTargetUe: the user, or else the UE
    nlohmann::json names() const;  // all that it has
    bool is(const nlohmann::json& target) const;
};

// The setting `services`: what the operator has agreed with the owners of applications.
struct Service {
    std::string id;
    std::set<std::string> servers; // who acts for it: NF instance IDs or API invoker IDs
    std::set<std::string> hosts;   // where its data may go to
    std::vector<User> users;
    std::string next_server; // base URL of the data delivery server that its phones move to

    const User* find(const nlohmann::json& target) const;
    const User* by_gpsi(const std::string& gpsi) const;
};
using Services = std::map<std::string, Service>;
tl::expected<Services, std::string> parse_services(const nlohmann::json& setting);

// The services of `ids` that `caller` acts for.
std::vector<const Service*>
mine(const Services& services, const std::string& caller, const std::vector<std::string>& ids);

// Other servers of this kind (SEALDD-E): who they are, and where.
using Peers = std::map<std::string, std::string>; // NF instance ID to base URL
tl::expected<Peers, std::string> parse_peers(const nlohmann::json& setting);

// TempPolicy of TS29548_SDD_PolicyConfiguration.yaml. Nothing: it cannot be read.
std::optional<bool> is_time(const nlohmann::json& policy, Clock::time_point now);

} // namespace sealdd
