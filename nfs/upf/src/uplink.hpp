#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "pfcp_core/gtpu.hpp"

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

using pfcp_core::gtpu::echo_response;
using pfcp_core::gtpu::kEchoRequest;
using pfcp_core::gtpu::kEchoResponse;
using pfcp_core::gtpu::kEndMarker;
using pfcp_core::gtpu::kGpdu;
using pfcp_core::gtpu::Message;
using pfcp_core::gtpu::Parse;
using pfcp_core::gtpu::parse;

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
