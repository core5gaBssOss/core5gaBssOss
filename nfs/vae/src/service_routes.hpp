#pragma once

#include "sbi_core/http2_server.hpp"

#include <functional>
#include <string>

#include "services.hpp"

namespace vae {

// The eight APIs of TS 29.486 that end at the vehicles (ADR-0997).
struct ServiceRoutes {
    using Handler = std::function<sbi_core::http2::Response(const sbi_core::http2::Request&)>;
    // Method, path, the name of the API for the metrics.
    std::function<void(const char*, const std::string&, const std::string&, Handler)> add;
    std::string self_base;
};
void add_routes(const ServiceRoutes& routes, Services& services);

} // namespace vae
