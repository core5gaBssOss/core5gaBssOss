#pragma once

#include <cstdint>
#include <vector>

#include "uplink_classifier.hpp"

// ADR-0922: the N4 rules of a UPF that only passes a PDU session on between the gNB (N3) and the
// UPF of the session's anchor SMF (N9): the V-UPF of home-routed roaming (TS 23.502 4.3.2.2.2) and
// the I-UPF of an I-SMF (TS 23.501 5.34). QoS, charging and the UE's address belong to the anchor,
// so there is no QER, no URR and no UE IP address here: the addresses of two home networks may be
// the same. A QER with a QFI would mark every packet with it, and the QFI has to go along.
namespace smf::relay {

inline constexpr std::uint16_t kFromGnbPdrId = 1;
// The ID that the paging of an idle UE uses for the downlink FAR (dl_data_paging.hpp).
inline constexpr std::uint32_t kToGnbFarId = 2;

// For the N4 Session Establishment Request, after Node ID and CP F-SEID. The UPF chooses the
// F-TEIDs for the gNB (kFromGnbPdrId) and for the anchor UPF (ulcl::kFromAnchorPdrId). Both FARs
// discard: neither end is known yet.
std::vector<std::uint8_t> establishment_rules();

// For an N4 Session Modification Request: the anchor UPF's F-TEID, from hcnTunnelInfo or
// cnTunnelInfo of TS 29.502 PduSessionCreatedData, or a new one.
std::vector<std::uint8_t> uplink_to(const ulcl::Tunnel& anchor);

// The same for the gNB's F-TEID, from the PDU Session Resource Setup Response Transfer.
std::vector<std::uint8_t> downlink_to(const ulcl::Tunnel& gnb);

} // namespace smf::relay
