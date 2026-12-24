#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// ADR-0881: the SMF as the IPv6 router of a PDU session (TS 23.501 V19.8.0 5.8.2.2.3): it gives the
// UE its /64 in a Router Advertisement and answers Router Solicitations and Neighbor Solicitations.
// Whole IPv6 packets, as they cross N4-u. Messages: RFC 4861.
//
// The link is point to point and has no link-layer addresses, so no such option is sent.
namespace smf::nd {

using Ipv6 = std::array<std::uint8_t, 16>;

// The SMF's address on every such link. The UE's interface identifier, which the SMF chooses, is
// never this one (ue_ip_pool.cpp counts from 1).
inline constexpr Ipv6 kSmfLinkLocal{0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0, 0, 0, 0, 0, 0, 0x01};

struct Advertisement {
    Ipv6 prefix{};         // the /64, the rest zero
    std::uint32_t mtu = 0; // TS 23.501 5.6.10.4
    std::uint16_t router_lifetime_s = 0;
};
// To all nodes of the link. The prefix is for autoconfiguration (A set, never expires) and not
// on-link (L clear): the UE is alone there.
std::vector<std::uint8_t> router_advertisement(const Advertisement& content);

enum class Request { RouterSolicitation, NeighborSolicitation };
struct Received {
    Request request = Request::RouterSolicitation;
    Ipv6 source{};
};
// nullopt for anything else, for a message that fails the checks of RFC 4861 6.1.1 or 7.1.1, and
// for a Neighbor Solicitation of another address than the SMF's.
std::optional<Received> parse(std::span<const std::uint8_t> packet);

// The answer to a Neighbor Solicitation for the SMF's address (RFC 4861 7.2.4).
std::vector<std::uint8_t> neighbor_advertisement(const Ipv6& solicitation_source);

} // namespace smf::nd
