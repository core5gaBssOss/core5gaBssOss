#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>

// The service list of an NF profile (TS 29.510 6.1.6.2.3 NFService), written by an NF that
// registers and read by whoever discovered it.
namespace sbi_core::nrf {

// One entry of nfServices. `api_version` as in the URI ("v1"); `full_version`: info.version of the
// API's YAML. The NRF grants a token only for a service that is listed, once any is.
nlohmann::json service_entry(const std::string& name,
                             const std::string& api_version,
                             const std::string& full_version,
                             const std::string& ipv4,
                             std::uint16_t port);

// The apiRoot of `service` of `profile`: its scheme, its host (the service's FQDN or end point,
// else the profile's), its port (absent: the scheme's default) and its apiPrefix.
std::optional<std::string> service_api_root(const nlohmann::json& profile,
                                            const nlohmann::json& service);

} // namespace sbi_core::nrf
