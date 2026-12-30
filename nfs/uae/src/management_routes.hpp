#pragma once

#include "sbi_core/http2_server.hpp"

#include <functional>
#include <string>

#include "management.hpp"

namespace uae {

// The five APIs of TS 29.257 that end at the drones (ADR-0996).
struct ManagementRoutes {
    using Handler = std::function<sbi_core::http2::Response(const sbi_core::http2::Request&)>;
    // Method, path, the name of the API for the metrics.
    std::function<void(const char*, const std::string&, const std::string&, Handler)> add;
    std::function<void()> follow; // after a change of whom to follow
    std::string self_base;
};
void add_routes(const ManagementRoutes& routes, Management& management);

} // namespace uae
