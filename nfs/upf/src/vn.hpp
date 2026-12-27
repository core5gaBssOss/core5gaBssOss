#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "pfcp_core/ie.hpp"

// ADR-0929: 5G VN group communication at this UPF (TS 23.501 5.8.2.13, TS 29.244 5.23), and N19,
// the tunnels between the PDU session anchors of one group.
//
// A packet of a group member goes to the UPF internal interface "5G VN Internal" and is classified
// there a second time, within the Network Instance of its group:
//  - for a member with its PDU session here: to that session (local switching);
//  - for a member at another UPF: into the N19 tunnel to that UPF;
//  - for any other destination: what the group-level N4 session's match-all PDR says, N6 or
//    discard.
// What comes out of an N19 tunnel takes the same way, but never into another N19 tunnel: the UPFs
// of a group are fully meshed, so that would be a loop.
//
// Scope (disclosed in ADR-0929): IPv4 unicast.
namespace upf::vn {

using Ipv4 = std::array<std::uint8_t, 4>;

struct Tunnel {
    std::uint32_t teid = 0;
    Ipv4 ipv4{};
};

// ---- PFCP side ---------------------------------------------------------------------------------

struct ToInternal {
    std::string instance;
};
struct ToN6 {};
struct Discard {};
using Target = std::variant<ToInternal, ToN6, Discard, Tunnel>;

struct Far {
    std::uint32_t id = 0;
    Target target;
};

// A PDR of a group-level N4 session.
struct Pdr {
    std::uint16_t id = 0;
    std::uint32_t precedence = 0;
    std::uint32_t far_id = 0;
    bool n19 = false;                // Source Interface Core with an F-TEID to choose
    std::string instance;            // of Source Interface "5G VN Internal"
    std::optional<Ipv4> destination; // of the same; none: match-all
};

struct Rules {
    std::vector<Pdr> pdrs;
    std::vector<Far> fars;
    std::vector<std::uint16_t> remove_pdrs;
    std::vector<std::uint32_t> remove_fars;
};
// The rules of a Session Establishment or Modification Request for a group-level N4 session.
// nullopt when it does not decode, or has a rule that this UPF cannot do.
std::optional<Rules> rules_from(const std::vector<std::uint8_t>& request_ies);

// Whether a Session Establishment Request is for a group-level N4 session: no PDR takes packets
// from an access network, and a rule is about "5G VN Internal".
bool is_group_session(const std::vector<std::uint8_t>& establishment_ies);

// For a member's own N4 session: the FAR that forwards to "5G VN Internal".
struct MemberUplink {
    std::uint32_t far_id = 0;
    std::string instance;
};
std::optional<MemberUplink> member_uplink_from(const std::vector<std::uint8_t>& establishment_ies);
// The PDRs with Source Interface "5G VN Internal" and the member's address, and whether there is a
// PDR for the packets of N6 too.
struct MemberDownlink {
    std::string instance;
    Ipv4 ipv4{};
    std::uint32_t precedence = 0;
    bool from_n6 = false;
};
std::optional<MemberDownlink>
member_downlink_from(const std::vector<std::uint8_t>& modification_ies);

// ---- Packet side -------------------------------------------------------------------------------

struct ToMember {
    std::uint32_t session_teid = 0;
};
using Decision = std::variant<Discard, ToN6, ToMember, Tunnel>;

// Thread-safe: the PFCP thread writes, the packet threads read.
class Table {
public:
    // Members, by the uplink TEID of their session.
    void set_member_uplink(std::uint32_t session_teid, const MemberUplink& uplink);
    void set_member_downlink(std::uint32_t session_teid, const MemberDownlink& downlink);
    void remove_member(std::uint32_t session_teid);

    // The group that an uplink packet goes to: `far_id` is the FAR of the packet's own PDR, or none
    // for the session's default PDR.
    std::optional<std::string> instance_of(std::uint32_t session_teid,
                                           std::optional<std::uint32_t> far_id) const;
    // A session whose packets come from its group only: one from N6 matches no PDR.
    bool closed_to_n6(std::uint32_t session_teid) const;

    // Group-level N4 sessions, by this UPF's SEID.
    struct Change {
        bool ok = false;
        // By PDR ID, the F-TEIDs given to PDRs that asked for one.
        std::vector<std::pair<std::uint16_t, std::uint32_t>> n19_teids;
    };
    // All of `rules` or nothing. Takes the TEIDs from `next_teid`.
    Change apply(std::uint64_t seid, const Rules& rules, std::uint32_t& next_teid);
    bool has_group(std::uint64_t seid) const;
    bool remove_group(std::uint64_t seid);
    std::vector<std::uint64_t> groups() const;

    // The group whose N19 tunnel ends here with this TEID.
    std::optional<std::string> instance_of_tunnel(std::uint32_t teid) const;

    Decision
    decide(const std::string& instance, std::span<const std::uint8_t> packet, bool from_n19) const;

    // The most remote members in all groups together (config/upf.json `vn_max_remote_members`); a
    // request for more is refused.
    void set_limit(std::size_t remote_members);
    std::size_t remote_members() const;

private:
    struct Member {
        std::optional<MemberUplink> uplink;
        std::optional<MemberDownlink> downlink;
    };
    struct Group {
        std::map<std::uint16_t, Pdr> pdrs;
        std::map<std::uint32_t, Target> fars;
        std::map<std::uint16_t, std::uint32_t> n19_teids; // by PDR ID
    };
    struct Remote {
        std::uint64_t seid = 0;
        std::uint16_t pdr_id = 0;
    };
    // Within one Network Instance.
    struct Instance {
        std::unordered_map<std::uint32_t, std::uint32_t> local; // address to session TEID
        std::unordered_map<std::uint32_t, Remote> remote;       // by address
        std::optional<Remote> match_all;
    };
    void index_locked();
    bool unused_locked() const;

    mutable std::mutex mutex_;
    // False while nothing is in here, so that a UPF without groups takes no lock per packet.
    std::atomic<bool> used_{false};
    std::unordered_map<std::uint32_t, Member> members_;
    std::map<std::uint64_t, Group> groups_;
    std::map<std::string, Instance> instances_;
    std::unordered_map<std::uint32_t, std::string> instance_by_tunnel_;
    std::size_t limit_ = 10000;
};

} // namespace upf::vn
