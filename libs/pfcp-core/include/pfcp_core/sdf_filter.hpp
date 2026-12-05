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
//   - address: "any", "assigned" (the UE's own address) or an IPv4 address with an optional
//     "/bits" mask. IPv6 addresses, "!" negation and the trailing RFC 6733 options (frag,
//     ipoptions, tcpoptions, established, setup, tcpflags, icmptypes) are refused;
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

// One endpoint of an IPFilterRule.
struct IpFilterEndpoint {
    bool assigned = false;                                      // "assigned": the UE's address
    std::array<std::uint8_t, 4> ipv4{};                         // when !assigned; "any" = 0.0.0.0/0
    std::uint8_t prefix_bits = 0;                               // 0 with ipv4 0.0.0.0 = any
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
    std::array<std::uint8_t, 4> src{};
    std::array<std::uint8_t, 4> dst{};
    std::uint8_t protocol = 0;
    std::uint16_t src_port = 0; // 0 when the protocol has no ports
    std::uint16_t dst_port = 0;
};

// A downlink packet (remote -> UE) matches the rule as written. An uplink packet (UE -> remote)
// matches with source and destination swapped, which is how one downlink-written filter also
// detects the opposite direction (§8.2.5: the bidirectional filter's addresses and ports are "set
// as for downlink IP flows"). `ue_ipv4` resolves "assigned".
bool matches_downlink(const IpFilterRule& rule,
                      const PacketFiveTuple& packet,
                      const std::array<std::uint8_t, 4>& ue_ipv4);
bool matches_uplink(const IpFilterRule& rule,
                    const PacketFiveTuple& packet,
                    const std::array<std::uint8_t, 4>& ue_ipv4);

} // namespace pfcp_core
