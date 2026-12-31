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

// The apiRoot of someone who has given a name and end points. The name goes first: a certificate
// has the name, and with https TS 29.510 6.1.6.2.2 NOTE 1 lets the target URI be made with nothing
// else. The port is the end point's (6.1.6.2.5 NOTE 4; absent: the scheme's default). Without a
// name it is the end point's address, else `otherwise`.
std::optional<std::string> api_root(const std::string& scheme,
                                    const std::string& fqdn,
                                    const nlohmann::json& end_points,
                                    const std::string& otherwise);

// The apiRoot of `service` of `profile`, with its apiPrefix. The service's own FQDN goes before the
// profile's, and the profile's address is the last choice.
std::optional<std::string> service_api_root(const nlohmann::json& profile,
                                            const nlohmann::json& service);

// The PCF that a PcfBinding or PcfForUeInfo (TS 29.521) names: pcfFqdn, pcfIpEndPoints.
std::optional<std::string> pcf_api_root(const nlohmann::json& binding);

} // namespace sbi_core::nrf
