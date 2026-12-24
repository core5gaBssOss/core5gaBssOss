#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

// ADR-0883: Traffic Endpoints (TS 29.244 5.2.1A.2, feature PDIU): the SMF names the session's N3
// F-TEID once and refers to it from its PDRs, also from one that comes in a later modification.
namespace upf::endpoint {

struct Expanded {
    std::vector<std::uint8_t> ies;
    std::map<std::uint8_t, std::set<std::uint16_t>> pdrs; // PDR IDs by Traffic Endpoint ID
};

// An N4 Session Establishment Request with what its Create Traffic Endpoint IEs (Table 7.5.2.7-1)
// say written into the PDRs that refer to them, so that the rest of the UPF reads one form only.
// nullopt: a PDR names an endpoint that the request does not create, or an IE is not decodable.
std::optional<Expanded> expand(const std::vector<std::uint8_t>& establishment_ies);

// The response for such a request: Created Traffic Endpoint IEs (Table 7.5.3.5-1) in the place of
// the Created PDR IEs of these PDRs.
std::vector<std::uint8_t>
with_created_endpoints(const std::vector<std::uint8_t>& response_ies,
                       const std::map<std::uint8_t, std::set<std::uint16_t>>& pdrs);

} // namespace upf::endpoint
