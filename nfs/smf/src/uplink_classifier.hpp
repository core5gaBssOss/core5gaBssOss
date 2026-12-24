#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "pcc_flows.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"

// ADR-0878: a PDU session with an uplink classifier (TS 23.501 5.6.4.2, TS 23.502 4.3.5.4) that is
// also the anchor of the traffic that leaves at it (NOTE 3 there: one UPF may be both). The gNB
// has its N3 tunnel with this UPF. The session's first anchor UPF has the same rules as without
// it, and the classifier as its peer in the place of the gNB.
namespace smf::ulcl {

inline constexpr std::uint16_t kFromAnchorPdrId = 3; // downlink packets from the anchor, on N9
inline constexpr std::uint8_t kN9ChooseId = 2;       // its F-TEID (TS 29.244 8.2.3 CHID)

struct Tunnel {
    std::uint32_t teid = 0;
    std::array<std::uint8_t, 4> ipv4{};
};

struct Session {
    Tunnel anchor; // the anchor UPF's F-TEID for uplink packets
    pfcp_core::UeAddresses ue;
    std::optional<Tunnel> smf;          // ADR-0881: the SMF's end of N4-u, for IPv6
    std::uint8_t qfi = 1;               // the default QoS flow
    std::optional<pfcp_core::Mbr> ambr; // the Session-AMBR is enforced here, for both ways
    std::vector<pcc::SdfFlow> flows;    // those that leave here (SdfFlow::local)
    std::map<std::int64_t, std::uint64_t> granted_octets;
    pcc::TimeGrants time_grants;
    // ADR-0883: the UPF supports Traffic Endpoints, so that a flow can join the session later.
    bool traffic_endpoint = false;
};

// The rules of the N4 Session Establishment Request to the classifier (TS 29.244 Table 7.5.2.1-1),
// after Node ID and CP F-SEID. The downlink FAR discards until the gNB's tunnel is known.
std::vector<std::uint8_t> establishment_rules(const Session& session);

} // namespace smf::ulcl
