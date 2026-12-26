#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "radio_capability.hpp"

// ADR-0909: the NGAP messages for UE radio capabilities, TS 38.413 V19.4.0 8.14.1 (UE Radio
// Capability Info Indication, procedure code 44) and 8.14.3 (UE Radio Capability ID Mapping, 60).
namespace amf::ngap {

// Nothing when it is another message, or has no UE Radio Capability.
std::optional<RadioCapability>
decode_radio_capability_info_indication(const std::vector<std::uint8_t>& pdu);

// The digits of the ID that a gNB asks for; empty when they are not one.
std::optional<std::string>
decode_radio_capability_id_mapping_request(const std::vector<std::uint8_t>& pdu);
std::vector<std::uint8_t>
encode_radio_capability_id_mapping_response(const std::string& id,
                                            const std::vector<std::uint8_t>& capability);

} // namespace amf::ngap
