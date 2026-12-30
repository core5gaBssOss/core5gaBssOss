#pragma once

// The XML between a drone (its UAE client) and this server on U1-AE, TS 24.257 V19.4.0 7: the
// document and the registration. The other messages are in messages.hpp.

#include <chrono>
#include <optional>
#include <string>

#include "ue_tracking/xml_element.hpp"

namespace uae {

inline constexpr const char* kUaeInfoType = "application/vnd.3gpp.uae-info+xml"; // 7.5

using ue_tracking::Element;

// The one message in the document; of several the first. Nothing: it is none of this link.
std::optional<Element> read_message(const std::string& document);
std::string write_message(Element message);

// <registration-info> (6.4, 6.6) or <de-registration-info> (6.5) of a drone.
struct DroneRequest {
    bool ends = false;
    std::string uav_id;                           // a GPSI or a CAA-level UAV ID
    std::string information;                      // <UAS-UE-information>, a free text
    std::optional<std::chrono::seconds> lifetime; // proposed
    // Not in the document: how this server reaches it.
    std::string a_kid{};
    std::string address{};
};

// Nothing: another message, or one without <UAV-id>.
std::optional<DroneRequest> parse_uae_info(const Element& message);

// `lifetime`: <registration-lifetime>, in the answer to a registration only.
std::string
write_result(bool ends, bool success, std::optional<std::chrono::seconds> lifetime = std::nullopt);

} // namespace uae
