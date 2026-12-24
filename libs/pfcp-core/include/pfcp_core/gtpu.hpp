#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// GTP-U messages (TS 29.281 V19.2.0) as the UPF receives them on N3 and N9 (ADR-0647, ADR-0878) and
// the SMF on N4-u (TS 29.244 5.3, ADR-0881).
namespace pfcp_core::gtpu {

inline constexpr std::uint16_t kPort = 2152;     // 4.4.2.3
inline constexpr std::uint8_t kEchoRequest = 1;  // TS 29.281 Table 6.1-1
inline constexpr std::uint8_t kEchoResponse = 2; // TS 29.281 Table 6.1-1
inline constexpr std::uint8_t kEndMarker = 254;  // TS 29.281 Table 6.1-1
inline constexpr std::uint8_t kGpdu = 255;       // TS 29.281 Table 6.1-1

enum class Parse {
    Ok,
    NotGtpU,   // shorter than 8 octets, not version 1, or PT = 0 (GTP')
    Malformed, // Length beyond the datagram, a zero-length or truncated extension header
    ComprehensionRequired, // an extension header the UPF does not know, marked comprehension
                           // required for the endpoint receiver (5.2.1, bit 8 set)
};

// One GTP-U message received on N3.
struct Message {
    std::uint8_t type = 0;
    std::uint32_t teid = 0;
    std::optional<std::uint16_t> sequence; // when S = 1
    std::size_t payload_offset = 0;        // after the optional fields and extension headers
    std::size_t end = 0;                   // 8 + Length: octets after it are not GTP-U
    std::optional<std::uint8_t> qfi;       // from a PDU Session Container with PDU Type 1
    std::optional<std::uint8_t> dl_qfi;    // the same with PDU Type 0: from an anchor UPF on N9
    bool rqi = false;                      // of PDU Type 0: Reflective QoS Indicator
};

// TS 29.281 V19.2.0 5.1 and 5.2.1. `datagram` is the UDP payload.
Parse parse(std::span<const std::uint8_t> datagram, Message& out);

// TS 29.281 7.2.2: the Echo Response to an Echo Request: S = 1 and the request's Sequence Number
// copied (5.1, 4.3), TEID 0, and the mandatory Recovery IE (type 14, TV, Table 8.1-1) with the
// restart counter 0 (8.2).
std::vector<std::uint8_t> echo_response(std::uint16_t sequence);

// A G-PDU with the 8-octet header of 5.1 and no extension header.
std::vector<std::uint8_t> g_pdu(std::uint32_t teid, std::span<const std::uint8_t> tpdu);

// 7.3.2: the last message on the tunnel `teid`; no information element.
std::vector<std::uint8_t> end_marker(std::uint32_t teid);

// ADR-0882: the same message for another tunnel, as the forwarding of handover data needs it: the
// octets after 8 + Length are cut off. `datagram` was parsed Ok.
std::vector<std::uint8_t>
with_teid(std::span<const std::uint8_t> datagram, const Message& msg, std::uint32_t teid);

} // namespace pfcp_core::gtpu
