#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// v0.3.0 item 1, UPF part (ADR-0645): the userspace downlink datapath's pure logic, kept out of
// datapath.cpp so it is unit-testable without CAP_NET_ADMIN, a TUN device or a socket.
//
// Downlink, N6 to N3 (TS 23.501 5.8.2): an IP packet addressed to a UE arrives on the N6-facing
// TUN device; the downlink PDR whose PDI matches its destination address (Source Interface Core,
// UE IP Address with S/D = 1, TS 29.244 V19.6.0 5.2.1A, 8.2.62) selects a FAR that forwards to
// Access with Outer Header Creation GTP-U/UDP/IPv4 (8.2.56); the session QER supplies the QFI
// (8.2.89) and the DL gate (8.2.7). The packet leaves as a G-PDU (TS 29.281 V19.2.0 5.1) carrying
// a PDU Session Container (5.2.2.7) with DL PDU SESSION INFORMATION (TS 38.415 V19.1.0 5.5.2.1).
//
// Scope (disclosed in ADR-0645): one downlink PDR per session, IPv4 only, exact destination match
// (no SDF filters, no precedence between several PDRs); the DL MBR is not enforced; no buffering
// (a session without a downlink target drops). The URR counts downlink octets since ADR-0646
// (usage_meter.hpp).
namespace upf::downlink {

using Ipv4 = std::array<std::uint8_t, 4>;

// TS 29.281 V19.2.0 4.4.2.3: "The UDP Destination Port number shall be 2152."
inline constexpr std::uint16_t kGtpuPort = 2152;

// The destination address of an IPv4 packet (RFC 791 3.1), or std::nullopt when the buffer is not
// an IPv4 packet with a complete 20-octet header.
std::optional<Ipv4> ipv4_destination(std::span<const std::uint8_t> packet);

// A G-PDU (TS 29.281 V19.2.0 Figure 5.1-1, message type 255) with E = 1, S = 0, PN = 0 and one
// extension header: the PDU Session Container (type 0x85, Figure 5.2.2.7-1) holding a DL PDU
// SESSION INFORMATION frame (TS 38.415 V19.1.0 Figure 5.5.2.1-1: PDU Type 0, QMP = SNP = MSNP = 0,
// PPP = 0, RQI = 0, the 6-bit QFI). 16 octets of header precede the T-PDU.
std::vector<std::uint8_t>
encapsulate(std::uint32_t teid, std::uint8_t qfi, std::span<const std::uint8_t> tpdu);

// Where one downlink packet goes: the gNB's N3 GTP-U endpoint and the bytes to send it, and the
// session (its uplink TEID) whose URR counts it (ADR-0646).
struct Forward {
    Ipv4 gnb_ipv4;
    std::vector<std::uint8_t> gtpu;
    std::uint32_t session_teid = 0;
    // ADR-0745: what `gtpu` was built with, so an SDF PDR whose QER has another QFI can rebuild it.
    std::uint32_t gnb_teid = 0;
    std::uint8_t qfi = 0;
};

enum class Outcome {
    Forwarded,
    NotIpv4,    // not an IPv4 packet with a complete header
    NoRule,     // no session has a downlink PDR for the destination address
    NoTarget,   // the session's FAR has no Outer Header Creation yet
    GateClosed, // the session QER's DL gate is closed (TS 29.244 8.2.7)
};

// Downlink state per PFCP session, keyed by the session's uplink TEID (the key every other
// Datapath per-session operation uses). Thread-safe: the PFCP thread writes, the TUN reader reads.
class RuleTable {
public:
    // From the downlink Create PDR / Create FAR: the PDR's UE IP and the FAR's Outer Header
    // Creation. A later call for the same session (e.g. a path switch, ADR-0259) replaces both.
    void
    set_target(std::uint32_t session_teid, Ipv4 ue_ipv4, std::uint32_t gnb_teid, Ipv4 gnb_ipv4);
    // From a Create QER's QFI (Session Establishment or Modification).
    void set_qfi(std::uint32_t session_teid, std::uint8_t qfi);
    // From a Create / Update QER's Gate Status DL bit, and false on Remove QER (no QER, no gate).
    void set_gate_closed(std::uint32_t session_teid, bool closed);
    // Session Deletion: forgets the session.
    void remove(std::uint32_t session_teid);

    // Matches one N6 packet and, when a session forwards it, builds the G-PDU.
    Outcome route(std::span<const std::uint8_t> packet, std::optional<Forward>& out) const;

    std::size_t sessions() const;

private:
    struct Target {
        Ipv4 ue_ipv4;
        std::uint32_t gnb_teid;
        Ipv4 gnb_ipv4;
    };
    struct Session {
        std::optional<Target> target;
        std::uint8_t qfi = 0;
        bool gate_closed = false;
    };
    static std::uint32_t key(const Ipv4& a);

    mutable std::mutex mutex_;
    std::unordered_map<std::uint32_t, Session> sessions_;
    std::unordered_map<std::uint32_t, std::uint32_t> session_by_ue_ip_;
};

} // namespace upf::downlink
