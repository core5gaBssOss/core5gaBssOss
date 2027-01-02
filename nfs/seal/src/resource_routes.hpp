#pragma once

#include <string>

#include "place_routes.hpp"
#include "quality.hpp"

namespace seal {

constexpr const char* kUnicast = "/ss-nra/v1/unicast-subscriptions";

// The network resource management APIs, TS 29.549 7.4. `quality` lives as long as the server.
void add_resource_routes(const Route& route, const std::string& self_base, NetworkQuality& quality);

} // namespace seal
