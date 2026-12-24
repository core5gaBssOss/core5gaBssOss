#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// ADR-0647: the userspace N3 uplink's pure logic, kept out of datapath.cpp so it is unit-testable
// without CAP_NET_ADMIN, a TUN device or a socket.
//
// Uplink, N3 to N6 (TS 23.501 5.8.2): the gNB sends G-PDUs to the address the UPF advertises in
// its F-TEIDs, UDP port 2152 (TS 29.281 V19.2.0 4.4.2.3). The uplink PDR whose PDI matches the
// TEID (Source Interface Access, Local F-TEID, TS 29.244 V19.6.0 5.2.1A) selects the session; its
// QER's UL gate (8.2.7) can drop the packet; the T-PDU, the inner IP packet, goes to N6. The
// header (Figure 5.1-1) can carry Sequence Number, N-PDU Number and a chain of extension headers
// (5.2.1), which a gNB sends: the PDU Session Container with UL PDU SESSION INFORMATION (TS 38.415
// V19.1.0 5.5.2.2).
//
// Scope (disclosed in ADR-0647): one uplink PDR per session (no SDF filters, no QFI match, the
// QFI is only read); no Error Indication for an unknown
// TEID (7.3.1) and no Supported Extension Headers Notification (7.2.3).
namespace upf::uplink {

inline constexpr std::uint8_t kEchoRequest = 1;  // TS 29.281 Table 6.1-1
inline constexpr std::uint8_t kEchoResponse = 2; // TS 29.281 Table 6.1-1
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
};

// TS 29.281 V19.2.0 5.1 and 5.2.1. `datagram` is the UDP payload.
Parse parse(std::span<const std::uint8_t> datagram, Message& out);

// TS 29.281 7.2.2: the Echo Response to an Echo Request: S = 1 and the request's Sequence Number
// copied (5.1, 4.3), TEID 0, and the mandatory Recovery IE (type 14, TV, Table 8.1-1) with the
// restart counter 0 (8.2).
std::vector<std::uint8_t> echo_response(std::uint16_t sequence);

enum class Outcome {
    Forwarded,
    EchoRequest, // answer with echo_response(); `Message::sequence` is set
    NotGtpU,
    Malformed,
    ComprehensionRequired,
    NotGpdu,     // another message type (Error Indication, End Marker, ...): dropped
    UnknownTeid, // no session has an uplink PDR for this TEID
    GateClosed,  // the session QER's UL gate is closed (TS 29.244 8.2.7)
    Empty,       // a G-PDU without a T-PDU
};

// Uplink state per PFCP session, keyed by the TEID the UPF allocated (the session's Local
// F-TEID). Thread-safe: the PFCP thread writes, the N3 reader reads.
class SessionTable {
public:
    void add(std::uint32_t teid);
    void set_gate_closed(std::uint32_t teid, bool closed);
    void remove(std::uint32_t teid);

    // Classifies one datagram from N3. On Forwarded, `msg` locates the T-PDU
    // ([payload_offset, end)) and names the session; on EchoRequest it holds the sequence.
    Outcome route(std::span<const std::uint8_t> datagram, Message& msg) const;

    std::size_t sessions() const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::uint32_t, bool> gate_closed_by_teid_;
};

} // namespace upf::uplink
