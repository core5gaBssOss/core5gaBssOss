#pragma once

// TS 29.244 V19.6.0 §8.2.5 SDF Filter (IE type 23) and the IP 5-tuple filter its Flow Description
// carries -- the prerequisite of a PDR that detects one service data flow (here: a voice media
// flow) rather than the whole session.
//
// Flow Description: TS 29.244 §8.2.5 encodes it "as specified in clause 5.4.2 of TS 29.212"; on N7
// TS 29.514 (table 5.6.3.1-1, FlowDescription) defines the same string as "an IPFilterRule
// according to clause 4.3 of IETF RFC 6733", encoded per TS 29.214 §5.3.8. TS 29.212 and TS 29.214
// are not in this repository, so the parser below implements the RFC 6733 §4.3 grammar restricted
// to what a 3GPP flow description uses, and REFUSES everything else instead of guessing:
//   - action "permit" and direction "out" only (the filter is written as for downlink: source =
//     the remote end, destination = the UE);
//   - proto: a decimal IP protocol number, or "ip" (any);
//   - address: "any", "assigned" (the UE's own address) or an IPv4 or IPv6 address with an
//     optional "/bits" mask (IPv6: ADR-0881). "!" negation and the trailing RFC 6733 options
//     (frag, ipoptions, tcpoptions, established, setup, tcpflags, icmptypes) are refused;
//   - ports: an optional comma list of "port" or "low-high" after an address.
// Of the IE's optional fields this library encodes and decodes FD, TTC, SPI, FL and BID; SMMII
// ((S)RTP multiplexed media) is refused on decode.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pfcp_core {

struct SdfFilter {
    std::optional<std::string> flow_description;                  // FD
    std::optional<std::array<std::uint8_t, 2>> tos_traffic_class; // TTC
    std::optional<std::uint32_t> security_parameter_index;        // SPI
    std::optional<std::array<std::uint8_t, 3>> flow_label; // FL (bits 8-5 of the first octet zero)
    std::optional<std::uint32_t> sdf_filter_id;            // BID
};

// The IE value (octet 5 onwards): the flags octet, the spare octet, then the present fields in the
// order of Figure 8.2.5-1.
std::vector<std::uint8_t> encode_sdf_filter(const SdfFilter& filter);
// std::nullopt when the value is shorter than its flags announce, or SMMII is set.
std::optional<SdfFilter> decode_sdf_filter(const std::vector<std::uint8_t>& value);

// An IPv4 or IPv6 address, in network order.
struct IpAddress {
    std::array<std::uint8_t, 16> octets{}; // IPv4: the first four
    bool v6 = false;

    IpAddress() = default;
    IpAddress(const std::array<std::uint8_t, 4>& ipv4);  // NOLINT(google-explicit-constructor)
    IpAddress(const std::array<std::uint8_t, 16>& ipv6); // NOLINT(google-explicit-constructor)
    std::size_t size() const { return v6 ? 16 : 4; }
};

// What a PDU session gave the UE: an IPv4 address, an IPv6 prefix (/64, TS 23.501 5.8.2.2.3; the
// rest of the octets does not count) or both.
struct UeAddresses {
    std::optional<std::array<std::uint8_t, 4>> ipv4;
    std::optional<std::array<std::uint8_t, 16>> ipv6_prefix;

    UeAddresses() = default;
    UeAddresses(const std::array<std::uint8_t, 4>& v4) // NOLINT(google-explicit-constructor)
        : ipv4(v4) {}
    UeAddresses(std::optional<std::array<std::uint8_t, 4>> v4,
                std::optional<std::array<std::uint8_t, 16>> v6)
        : ipv4(v4), ipv6_prefix(v6) {}
    bool empty() const { return !ipv4.has_value() && !ipv6_prefix.has_value(); }
    bool contains(const IpAddress& address) const;
};

// PDN Type (TS 29.244 Table 8.2.79-1) of a session with these addresses; not for an empty one.
std::vector<std::uint8_t> encode_pdn_type(const UeAddresses& ue);

// For log lines: "10.45.0.2", "2001:db8:45:1::/64" or both, with a comma.
std::string to_string(const UeAddresses& ue);

// One endpoint of an IPFilterRule.
struct IpFilterEndpoint {
    bool assigned = false;                                      // "assigned": the UE's address
    std::optional<IpAddress> address;                           // absent: "any" or "assigned"
    std::uint8_t prefix_bits = 0;                               // of `address`
    std::vector<std::pair<std::uint16_t, std::uint16_t>> ports; // empty = any port
};

struct IpFilterRule {
    std::optional<std::uint8_t> protocol; // nullopt = "ip" (any protocol)
    IpFilterEndpoint source;              // as for downlink: the remote end
    IpFilterEndpoint destination;         // as for downlink: the UE
};

// Parses a flow description; std::nullopt for anything outside the subset described above.
std::optional<IpFilterRule> parse_ip_filter_rule(const std::string& flow_description);

struct PacketFiveTuple {
    IpAddress src;
    IpAddress dst;
    std::uint8_t protocol = 0;
    std::uint16_t src_port = 0; // 0 when the protocol has no ports
    std::uint16_t dst_port = 0;
};

// A downlink packet (remote -> UE) matches the rule as written. An uplink packet (UE -> remote)
// matches with source and destination swapped, which is how one downlink-written filter also
// detects the opposite direction (§8.2.5: the bidirectional filter's addresses and ports are "set
// as for downlink IP flows"). `ue` resolves "assigned".
bool matches_downlink(const IpFilterRule& rule,
                      const PacketFiveTuple& packet,
                      const UeAddresses& ue);
bool matches_uplink(const IpFilterRule& rule, const PacketFiveTuple& packet, const UeAddresses& ue);

} // namespace pfcp_core
