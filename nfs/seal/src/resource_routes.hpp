#pragma once

#include <string>

#include "place_routes.hpp"
#include "standing.hpp"

namespace seal {

constexpr const char* kUnicast = "/ss-nra/v1/unicast-subscriptions";
constexpr const char* kBackground = "/ss-nra/v1/bdt-policy-configs";

// The network resource management APIs, TS 29.549 7.4. Both objects live as long as the server.
void add_resource_routes(const Route& route,
                         const std::string& self_base,
                         Standing& quality,
                         Standing& background);

} // namespace seal
