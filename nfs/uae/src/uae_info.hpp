#pragma once

// The XML between a drone (its UAE client) and this server on U1-AE, TS 24.257 V19.4.0 7.3.2, as
// far as the registration needs it.

#include <chrono>
#include <optional>
#include <string>

namespace uae {

inline constexpr const char* kUaeInfoType = "application/vnd.3gpp.uae-info+xml"; // 7.5

// <registration-info> (6.4, 6.6) or <de-registration-info> (6.5) of a drone.
struct DroneRequest {
    bool ends = false;
    std::string uav_id;                           // a GPSI or a CAA-level UAV ID
    std::string information;                      // <UAS-UE-information>, a free text
    std::optional<std::chrono::seconds> lifetime; // proposed
};

// Nothing: no message this server knows, or one without <UAV-id>.
std::optional<DroneRequest> parse_uae_info(const std::string& document);

// `lifetime`: <registration-lifetime>, in the answer to a registration only.
std::string
write_result(bool ends, bool success, std::optional<std::chrono::seconds> lifetime = std::nullopt);

} // namespace uae
