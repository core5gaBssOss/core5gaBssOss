#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "pfcp_core/sdf_filter.hpp"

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
// Scope (disclosed in ADR-0645): one downlink PDR per session, matched on the destination: the
// UE's IPv4 address or, since ADR-0881, its IPv6 /64 (no SDF filters, no precedence between several
// PDRs); a session without a downlink target drops.
// ADR-0863: a FAR with Apply Action BUFF keeps its packets for an idle UE (TS 23.501 5.8.3.2) until
// it forwards again, in order. The URR counts downlink octets since ADR-0646
// (usage_meter.hpp).
namespace upf::downlink {

using Ipv4 = std::array<std::uint8_t, 4>;

// TS 29.281 V19.2.0 4.4.2.3: "The UDP Destination Port number shall be 2152."
inline constexpr std::uint16_t kGtpuPort = 2152;

// The destination address of an IPv4 (RFC 791 3.1) or IPv6 (RFC 8200 3) packet, or std::nullopt
// when the buffer is neither with a complete header.
std::optional<pfcp_core::IpAddress> destination_of(std::span<const std::uint8_t> packet);

// Finds the session of an IPv4 address or of an address in an IPv6 /64. Not thread-safe.
class SessionByAddress {
public:
    void put(const pfcp_core::UeAddresses& ue, std::uint32_t session_teid);
    std::optional<std::uint32_t> find(const pfcp_core::IpAddress& address) const;
    // Only what still belongs to this session.
    void remove(const pfcp_core::UeAddresses& ue, std::uint32_t session_teid);

private:
    std::unordered_map<std::uint32_t, std::uint32_t> by_ipv4_;
    std::unordered_map<std::uint64_t, std::uint32_t> by_prefix_;
};

// A G-PDU (TS 29.281 V19.2.0 Figure 5.1-1, message type 255) with E = 1, S = 0, PN = 0 and one
// extension header: the PDU Session Container (type 0x85, Figure 5.2.2.7-1) holding a DL PDU
// SESSION INFORMATION frame (TS 38.415 V19.1.0 Figure 5.5.2.1-1: PDU Type 0, QMP = SNP = MSNP = 0,
// PPP = 0, RQI = 0, the 6-bit QFI). 16 octets of header precede the T-PDU.
// ADR-0878: with `uplink`, towards an anchor UPF on N9, the frame is UL PDU SESSION INFORMATION
// (PDU Type 1, Figure 5.5.2.2-1).
std::vector<std::uint8_t> encapsulate(std::uint32_t teid,
                                      std::uint8_t qfi,
                                      std::span<const std::uint8_t> tpdu,
                                      bool uplink = false);

// Where one downlink packet goes: the gNB's N3 GTP-U endpoint and the bytes to send it, and the
// session (its uplink TEID) whose URR counts it (ADR-0646).
struct Forward {
    Ipv4 gnb_ipv4;
    std::vector<std::uint8_t> gtpu;
    std::uint32_t session_teid = 0;
    // ADR-0745: what `gtpu` was built with, so an SDF PDR whose QER has another QFI can rebuild it.
    std::uint32_t gnb_teid = 0;
    std::uint8_t qfi = 0;
    // ADR-0878: the packet came from the session's anchor UPF, which chose the QFI and counted it.
    bool from_anchor = false;
    // ADR-0881: the packet came from the SMF over N4-u: signalling, neither limited nor counted.
    bool from_smf = false;
};

enum class Outcome {
    Forwarded,
    NotIp,      // not an IPv4 or IPv6 packet with a complete header
    NoRule,     // no session has a downlink PDR for the destination address
    NoTarget,   // the session's FAR has no Outer Header Creation yet
    GateClosed, // the session QER's DL gate is closed (TS 29.244 8.2.7)
    Buffering,  // Apply Action BUFF, or packets from then are still waiting: call buffer()
    Discarded,  // Apply Action DROP
};

// TS 29.244 8.2.26, the Apply Action values the SMF uses on the downlink FAR.
enum class Action { Forward, Buffer, Drop };

// The operator's limits (config/upf.json `dl_buffering`). The SMF sends no BAR, so they apply to
// every session.
struct BufferLimits {
    std::size_t packets_per_session = 100;
    std::size_t total_octets = 64UL * 1024 * 1024;
    std::uint64_t max_age_ms = 30000;
    // A packet that comes this long after the last Downlink Data Report, with the session still
    // buffering, is reported again: PFCP over UDP may have lost the first, or the AMF refused to
    // page for the moment. 0: report once only.
    std::uint64_t report_again_ms = 10000;
};

// Downlink state per PFCP session, keyed by the session's uplink TEID (the key every other
// Datapath per-session operation uses). Thread-safe: the PFCP thread writes, the TUN reader reads.
class RuleTable {
public:
    // From the downlink Create PDR / Create FAR: the PDR's UE IP and the FAR's Outer Header
    // Creation. A later call for the same session (e.g. a path switch, ADR-0259) replaces both.
    void set_target(std::uint32_t session_teid,
                    const pfcp_core::UeAddresses& ue,
                    std::uint32_t gnb_teid,
                    Ipv4 gnb_ipv4);
    // From a Create QER's QFI (Session Establishment or Modification).
    void set_qfi(std::uint32_t session_teid, std::uint8_t qfi);
    // From a Create / Update QER's Gate Status DL bit, and false on Remove QER (no QER, no gate).
    void set_gate_closed(std::uint32_t session_teid, bool closed);
    // Session Deletion: forgets the session and what it buffered.
    void remove(std::uint32_t session_teid);

    // ADR-0882, Update FAR with an Outer Header Creation: the session's packets go to another gNB
    // tunnel from here on. False when the session has no such downlink FAR. With `end_marker` (TS
    // 29.244 8.2.31 SNDEM) next_end_marker gives the old tunnel once.
    bool retarget(std::uint32_t session_teid,
                  std::uint32_t far_id,
                  std::uint32_t gnb_teid,
                  Ipv4 gnb_ipv4,
                  bool end_marker);
    struct Tunnel {
        std::uint32_t teid = 0;
        Ipv4 ipv4{};
    };
    std::optional<Tunnel> next_end_marker();

    // ADR-0922: a session that is only passed on. It has no UE IP address here and takes nothing
    // from N6; its packets are discarded until retarget() names the gNB and set_action() forwards.
    void set_relay(std::uint32_t session_teid, std::uint16_t pdr_id, std::uint32_t far_id);

    // Set once, before any session exists.
    void set_buffer_limits(const BufferLimits& limits);
    // The PDR and FAR IDs set_target's rule came with.
    void set_rule_ids(std::uint32_t session_teid, std::uint16_t pdr_id, std::uint32_t far_id);
    // Update FAR: false when the session has no such downlink FAR. set_target forwards again too.
    bool set_action(std::uint32_t session_teid, std::uint32_t far_id, Action action, bool notify);

    // Keeps one packet route() answered Buffering for. Returns the PDR ID to send a Downlink Data
    // Report for (TS 29.244 5.2.3.1), or nullopt when there is nothing to report.
    std::optional<std::uint16_t> buffer(std::uint32_t session_teid,
                                        std::span<const std::uint8_t> packet,
                                        std::uint64_t now_ms,
                                        std::optional<std::uint8_t> anchor_qfi = std::nullopt,
                                        bool from_smf = false);
    // The next buffered packet, oldest first, of a session that forwards again; false when none.
    // Too old ones are discarded on the way.
    bool next_released(std::vector<std::uint8_t>& packet, Forward& out, std::uint64_t now_ms);
    // Discards what is older than max_age_ms in the sessions that still buffer.
    void expire(std::uint64_t now_ms);

    struct BufferStats {
        std::size_t octets = 0;      // buffered now
        std::uint64_t buffered = 0;  // packets, since the start
        std::uint64_t discarded = 0; // of those and of those that found the buffer full
    };
    BufferStats buffer_stats() const;

    // Matches one N6 packet and, when a session forwards or buffers it, builds the G-PDU.
    Outcome route(std::span<const std::uint8_t> packet, std::optional<Forward>& out) const;
    // The same for a packet of a known session, whatever its destination (ADR-0881: a Router
    // Advertisement goes to a link-local address).
    Outcome route_session(std::uint32_t session_teid,
                          std::span<const std::uint8_t> packet,
                          std::optional<Forward>& out) const;
    // A packet from the anchor UPF: for a session with a UE IP address only when it is for that UE.
    Outcome route_from_anchor(std::uint32_t session_teid,
                              std::span<const std::uint8_t> packet,
                              std::optional<Forward>& out) const;

    std::size_t sessions() const;

private:
    struct Target {
        pfcp_core::UeAddresses ue;
        std::uint32_t gnb_teid;
        Ipv4 gnb_ipv4;
    };
    struct Waiting {
        std::uint64_t since_ms;
        std::vector<std::uint8_t> packet;
        std::optional<std::uint8_t> anchor_qfi; // set: from the anchor UPF
        bool from_smf = false;
    };
    struct Session {
        std::optional<Target> target;
        bool relay = false;
        std::uint8_t qfi = 0;
        bool gate_closed = false;
        std::uint16_t pdr_id = 0;
        std::optional<std::uint32_t> far_id;
        Action action = Action::Forward;
        bool notify = false;                      // NOCP
        std::optional<std::uint64_t> reported_ms; // the last Downlink Data Report
        std::deque<Waiting> waiting;
    };
    Outcome route_locked(std::uint32_t session_teid,
                         std::span<const std::uint8_t> packet,
                         std::optional<Forward>& out) const;
    void discard_locked(Session& s);
    void discard_old_locked(Session& s, std::uint64_t now_ms);

    mutable std::mutex mutex_;
    std::unordered_map<std::uint32_t, Session> sessions_;
    SessionByAddress session_by_address_;
    BufferLimits limits_;
    BufferStats stats_;
    std::unordered_set<std::uint32_t> with_waiting_; // sessions with packets in `waiting`
    std::deque<Tunnel> end_markers_;
};

} // namespace upf::downlink
