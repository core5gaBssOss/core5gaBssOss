#pragma once

#include <string>

#include "network_resources.hpp"
#include "place_routes.hpp"

namespace seal {

constexpr const char* kUnicast = "/ss-nra/v1/unicast-subscriptions";
constexpr const char* kBackground = "/ss-nra/v1/bdt-policy-configs";
constexpr const char* kMonitoring = "/ss-nrm/v1/subscriptions";

// The network resource management APIs, TS 29.549 7.4. `resources` lives as long as the server.
void add_resource_routes(const Route& route,
                         const std::string& self_base,
                         NetworkResources& resources);

} // namespace seal
