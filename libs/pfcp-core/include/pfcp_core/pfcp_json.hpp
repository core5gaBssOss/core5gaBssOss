#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pfcp_core/header.hpp"

// Any parameter of a PFCP message by its name in TS 29.244 V19.6.0 (ADR-1048), for a price:
//
//   {"Usage-Report-Session-Report-Request": {"Volume-Measurement": {"total": 1048576, ...},
//                                            "Duration-Measurement": 60, "URR-ID": 1}}
//
// An information element is named as in Table 8.1.2-1 with a hyphen for what is no letter or digit.
// A grouped one has its elements as members; of several with one name the first counts. Volumes are
// {"total", "uplink", "downlink"} in octets, with {"packets_total", "packets_uplink",
// "packets_downlink"} in a measurement; MBR and GBR {"uplink", "downlink"} in kbit/s; addresses
// {"ipv4", "ipv6"}; an F-TEID {"teid", "ipv4"}; an S-NSSAI {"sst", "sd"}; durations, identifiers
// and counts numbers; times the seconds since 1970. Everything else is hexadecimal.
namespace pfcp_core {

std::string message_name(MessageType type); // "Session-Report-Request"; empty: not known
nlohmann::json message_json(const std::vector<std::uint8_t>& ies);

// Why there is no such message or parameter, or nothing. That an element belongs to this message or
// group is not checked.
std::optional<std::string> unknown_parameter(const std::string& message,
                                             const std::string& json_pointer);

// What a rule can name, for the console (ADR-1051): {"messages": {name: type}, "types": {type:
// {member: type, or null for a value}}}. The first entry of a list is the member "0".
nlohmann::json parameters();

} // namespace pfcp_core
