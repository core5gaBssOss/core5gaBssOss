#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

// ADR-0878: the N9 side of a UPF that is the uplink classifier of a PDU session (TS 23.501
// 5.6.4.2). It stands between the gNB and the session's anchor UPF and is itself the anchor of the
// traffic that leaves here (local breakout, NOTE 3 there). For the anchor it is the peer that the
// gNB is otherwise, so the anchor needs nothing of this.
namespace upf::n9 {

// Where the FAR `far_id` sends uplink packets: its Outer Header Creation (TS 29.244 8.2.56).
struct Anchor {
    std::uint32_t teid = 0;
    std::array<std::uint8_t, 4> ipv4{};
    std::uint32_t far_id = 0;
};

// Per session, by its uplink TEID on N3. Thread-safe. ADR-0881: a second one holds the N4-u tunnels
// (TS 29.244 5.3), with the SMF in the place of the anchor UPF.
class Table {
public:
    void set_anchor(std::uint32_t session_teid, const Anchor& anchor);
    std::optional<Anchor> anchor(std::uint32_t session_teid) const;
    // The TEID at which the anchor's downlink packets for the session arrive.
    void add_tunnel(std::uint32_t n9_teid, std::uint32_t session_teid);
    std::optional<std::uint32_t> session_of(std::uint32_t n9_teid) const;
    void remove(std::uint32_t session_teid);

private:
    mutable std::mutex mutex_;
    struct Session {
        std::optional<Anchor> anchor;
        std::vector<std::uint32_t> tunnels;
    };
    std::unordered_map<std::uint32_t, Session> sessions_;
    std::unordered_map<std::uint32_t, std::uint32_t> session_by_tunnel_;
};

// What a Session Establishment Request asks for on N9; empty for a session without it.
struct Request {
    std::optional<Anchor> anchor;               // the uplink FAR has an Outer Header Creation
    std::optional<std::uint16_t> tunnel_pdr_id; // a PDR from Core that needs an F-TEID here
};
// `uplink_far_id`: the FAR of the session's default uplink PDR.
// ADR-0881: the SMF's end of the N4-u tunnel: the Outer Header Creation of an uplink FAR whose
// Destination Interface is "CP-function".
std::optional<Anchor> smf_tunnel_from(const std::vector<std::uint8_t>& establishment_ies);
Request request_from(const std::vector<std::uint8_t>& establishment_ies,
                     std::optional<std::uint32_t> uplink_far_id);

} // namespace upf::n9
