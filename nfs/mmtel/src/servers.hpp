#pragma once

// The application servers that may use the MMTel enabler server, as the operator has set them.

#include <nlohmann/json.hpp>

#include <map>
#include <set>
#include <string>
#include <tl/expected.hpp>

namespace mmtel {

struct Server {
    std::string caller; // the NF instance ID in its token or a name in its certificate
    bool calls = false;
    bool applications = false;
    std::string identity;  // ImsPublicId that its own calls come from; may be empty
    std::string event_uri; // sessionEventNotificationUri, TS 29.392 V19.4.0 5.4.2.2.2; may be empty
    nlohmann::json endpoint; // MdcEndpoint where its data channels end; null: it has none
};

using Servers = std::map<std::string, Server>; // by ID: afId, and reqId of TS 29.392

// The setting `application_servers`.
tl::expected<Servers, std::string> parse_servers(const nlohmann::json& setting);

// `names`: those of the caller.
bool is_caller(const Server& server, const std::set<std::string>& names);

} // namespace mmtel
