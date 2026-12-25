#include "pfcp_core/sdf_filter.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <charconv>
#include <sstream>

namespace pfcp_core {

namespace {

constexpr std::uint8_t kFd = 0x01;    // bit 1
constexpr std::uint8_t kTtc = 0x02;   // bit 2
constexpr std::uint8_t kSpi = 0x04;   // bit 3
constexpr std::uint8_t kFl = 0x08;    // bit 4
constexpr std::uint8_t kBid = 0x10;   // bit 5
constexpr std::uint8_t kSmmii = 0x20; // bit 6

void put_u16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
}

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFF));
    }
}

template <typename T> std::optional<T> parse_number(const std::string& s) {
    T value{};
    const auto* end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, value);
    if (s.empty() || ec != std::errc() || ptr != end) {
        return std::nullopt;
    }
    return value;
}

std::optional<IpAddress> parse_ip(const std::string& s) {
    if (std::array<std::uint8_t, 4> v4{}; inet_pton(AF_INET, s.c_str(), v4.data()) == 1) {
        return IpAddress(v4);
    }
    if (std::array<std::uint8_t, 16> v6{}; inet_pton(AF_INET6, s.c_str(), v6.data()) == 1) {
        return IpAddress(v6);
    }
    return std::nullopt;
}

std::optional<std::vector<std::pair<std::uint16_t, std::uint16_t>>>
parse_ports(const std::string& s) {
    std::vector<std::pair<std::uint16_t, std::uint16_t>> out;
    std::stringstream list(s);
    std::string item;
    while (std::getline(list, item, ',')) {
        const auto dash = item.find('-');
        const auto lo = parse_number<std::uint16_t>(item.substr(0, dash));
        const auto hi =
            dash == std::string::npos ? lo : parse_number<std::uint16_t>(item.substr(dash + 1));
        if (!lo.has_value() || !hi.has_value() || *hi < *lo) {
            return std::nullopt;
        }
        out.emplace_back(*lo, *hi);
    }
    if (out.empty()) {
        return std::nullopt;
    }
    return out;
}

// Address token: "any", "assigned", or an IPv4 or IPv6 address with or without "/bits".
std::optional<IpFilterEndpoint> parse_address(const std::string& s) {
    IpFilterEndpoint ep;
    if (s == "any") {
        return ep;
    }
    if (s == "assigned") {
        ep.assigned = true;
        return ep;
    }
    const auto slash = s.find('/');
    const auto addr = parse_ip(s.substr(0, slash));
    if (!addr.has_value()) {
        return std::nullopt;
    }
    const unsigned width = addr->v6 ? 128 : 32;
    ep.address = *addr;
    ep.prefix_bits = static_cast<std::uint8_t>(width);
    if (slash != std::string::npos) {
        const auto bits = parse_number<unsigned>(s.substr(slash + 1));
        if (!bits.has_value() || *bits > width) {
            return std::nullopt;
        }
        ep.prefix_bits = static_cast<std::uint8_t>(*bits);
    }
    return ep;
}

bool same_prefix(const IpAddress& a, const IpAddress& b, unsigned bits) {
    if (a.v6 != b.v6) {
        return false;
    }
    const std::size_t whole = bits / 8;
    if (!std::equal(a.octets.begin(),
                    a.octets.begin() + static_cast<std::ptrdiff_t>(whole),
                    b.octets.begin())) {
        return false;
    }
    const unsigned rest = bits % 8;
    return rest == 0 || ((a.octets[whole] ^ b.octets[whole]) >> (8 - rest)) == 0;
}

bool address_matches(const IpFilterEndpoint& ep, const IpAddress& addr, const UeAddresses& ue) {
    if (ep.assigned) {
        return ue.contains(addr);
    }
    return !ep.address.has_value() || same_prefix(*ep.address, addr, ep.prefix_bits);
}

bool port_matches(const IpFilterEndpoint& ep, std::uint16_t port) {
    if (ep.ports.empty()) {
        return true;
    }
    for (const auto& [lo, hi] : ep.ports) {
        if (port >= lo && port <= hi) {
            return true;
        }
    }
    return false;
}

bool five_tuple_matches(const IpFilterRule& rule,
                        const IpAddress& remote,
                        std::uint16_t remote_port,
                        const IpAddress& ue_side,
                        std::uint16_t ue_side_port,
                        std::uint8_t protocol,
                        const UeAddresses& ue) {
    if (rule.protocol.has_value() && *rule.protocol != protocol) {
        return false;
    }
    return address_matches(rule.source, remote, ue) && port_matches(rule.source, remote_port) &&
           address_matches(rule.destination, ue_side, ue) &&
           port_matches(rule.destination, ue_side_port);
}

} // namespace

IpAddress::IpAddress(const std::array<std::uint8_t, 4>& ipv4) {
    std::copy(ipv4.begin(), ipv4.end(), octets.begin());
}

IpAddress::IpAddress(const std::array<std::uint8_t, 16>& ipv6) : octets(ipv6), v6(true) {}

bool UeAddresses::contains(const IpAddress& address) const {
    constexpr unsigned kIpv6PrefixBits = 64;
    return address.v6 ? ipv6_prefix.has_value() &&
                            same_prefix(IpAddress(*ipv6_prefix), address, kIpv6PrefixBits)
                      : ipv4.has_value() && same_prefix(IpAddress(*ipv4), address, 32);
}

std::string to_string(const UeAddresses& ue) {
    std::array<char, INET6_ADDRSTRLEN> text{};
    std::string out;
    if (ue.ipv4.has_value()) {
        out = inet_ntop(AF_INET, ue.ipv4->data(), text.data(), text.size());
    }
    if (ue.ipv6_prefix.has_value()) {
        auto prefix = *ue.ipv6_prefix;
        std::fill(prefix.begin() + 8, prefix.end(), std::uint8_t{0});
        inet_ntop(AF_INET6, prefix.data(), text.data(), text.size());
        out += (out.empty() ? "" : ", ") + std::string(text.data()) + "/64";
    }
    return out;
}

std::vector<std::uint8_t> encode_sdf_filter(const SdfFilter& filter) {
    std::uint8_t flags = 0;
    flags |= filter.flow_description.has_value() ? kFd : 0;
    flags |= filter.tos_traffic_class.has_value() ? kTtc : 0;
    flags |= filter.security_parameter_index.has_value() ? kSpi : 0;
    flags |= filter.flow_label.has_value() ? kFl : 0;
    flags |= filter.sdf_filter_id.has_value() ? kBid : 0;
    std::vector<std::uint8_t> out{flags, 0x00};
    if (filter.flow_description.has_value()) {
        put_u16(out, static_cast<std::uint16_t>(filter.flow_description->size()));
        out.insert(out.end(), filter.flow_description->begin(), filter.flow_description->end());
    }
    if (filter.tos_traffic_class.has_value()) {
        out.insert(out.end(), filter.tos_traffic_class->begin(), filter.tos_traffic_class->end());
    }
    if (filter.security_parameter_index.has_value()) {
        put_u32(out, *filter.security_parameter_index);
    }
    if (filter.flow_label.has_value()) {
        auto label = *filter.flow_label;
        label[0] &= 0x0F; // bits 8 to 5 of octet v are spare
        out.insert(out.end(), label.begin(), label.end());
    }
    if (filter.sdf_filter_id.has_value()) {
        put_u32(out, *filter.sdf_filter_id);
    }
    return out;
}

std::optional<SdfFilter> decode_sdf_filter(const std::vector<std::uint8_t>& value) {
    if (value.size() < 2 || (value[0] & kSmmii) != 0) {
        return std::nullopt;
    }
    const std::uint8_t flags = value[0];
    std::size_t pos = 2;
    const auto take = [&](std::size_t n) -> const std::uint8_t* {
        if (value.size() - pos < n) {
            return nullptr;
        }
        const auto* p = value.data() + pos;
        pos += n;
        return p;
    };
    SdfFilter f;
    if ((flags & kFd) != 0) {
        const auto* len = take(2);
        if (len == nullptr) {
            return std::nullopt;
        }
        const auto n = static_cast<std::size_t>((len[0] << 8) | len[1]);
        const auto* text = take(n);
        if (text == nullptr) {
            return std::nullopt;
        }
        f.flow_description = std::string(reinterpret_cast<const char*>(text), n);
    }
    if ((flags & kTtc) != 0) {
        const auto* p = take(2);
        if (p == nullptr) {
            return std::nullopt;
        }
        f.tos_traffic_class = std::array<std::uint8_t, 2>{p[0], p[1]};
    }
    const auto read_u32 = [&]() -> std::optional<std::uint32_t> {
        const auto* p = take(4);
        if (p == nullptr) {
            return std::nullopt;
        }
        return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
               (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
    };
    if ((flags & kSpi) != 0) {
        f.security_parameter_index = read_u32();
        if (!f.security_parameter_index.has_value()) {
            return std::nullopt;
        }
    }
    if ((flags & kFl) != 0) {
        const auto* p = take(3);
        if (p == nullptr) {
            return std::nullopt;
        }
        f.flow_label =
            std::array<std::uint8_t, 3>{static_cast<std::uint8_t>(p[0] & 0x0F), p[1], p[2]};
    }
    if ((flags & kBid) != 0) {
        f.sdf_filter_id = read_u32();
        if (!f.sdf_filter_id.has_value()) {
            return std::nullopt;
        }
    }
    return f;
}

std::optional<IpFilterRule> parse_ip_filter_rule(const std::string& flow_description) {
    std::vector<std::string> tok;
    std::stringstream in(flow_description);
    for (std::string t; in >> t;) {
        tok.push_back(t);
    }
    // permit out <proto> from <addr> [ports] to <addr> [ports]
    if (tok.size() < 7 || tok[0] != "permit" || tok[1] != "out" || tok[3] != "from") {
        return std::nullopt;
    }
    IpFilterRule rule;
    if (tok[2] != "ip") {
        const auto proto = parse_number<unsigned>(tok[2]);
        if (!proto.has_value() || *proto > 255) {
            return std::nullopt;
        }
        rule.protocol = static_cast<std::uint8_t>(*proto);
    }
    std::size_t i = 4;
    const auto endpoint = [&](IpFilterEndpoint& ep) -> bool {
        if (i >= tok.size()) {
            return false;
        }
        const auto addr = parse_address(tok[i++]);
        if (!addr.has_value()) {
            return false;
        }
        ep = *addr;
        if (i < tok.size() && tok[i] != "to") {
            const auto ports = parse_ports(tok[i]);
            if (!ports.has_value()) {
                return false;
            }
            ep.ports = *ports;
            ++i;
        }
        return true;
    };
    if (!endpoint(rule.source) || i >= tok.size() || tok[i++] != "to" ||
        !endpoint(rule.destination) || i != tok.size()) {
        return std::nullopt;
    }
    if (rule.source.address.has_value() && rule.destination.address.has_value() &&
        rule.source.address->v6 != rule.destination.address->v6) {
        return std::nullopt; // no packet has one address of each family
    }
    return rule;
}

bool matches_downlink(const IpFilterRule& rule,
                      const PacketFiveTuple& packet,
                      const UeAddresses& ue) {
    return five_tuple_matches(
        rule, packet.src, packet.src_port, packet.dst, packet.dst_port, packet.protocol, ue);
}

bool matches_uplink(const IpFilterRule& rule,
                    const PacketFiveTuple& packet,
                    const UeAddresses& ue) {
    return five_tuple_matches(
        rule, packet.dst, packet.dst_port, packet.src, packet.src_port, packet.protocol, ue);
}

std::vector<std::uint8_t> encode_pdn_type(const UeAddresses& ue) {
    constexpr std::uint8_t kIpv4 = 1;
    constexpr std::uint8_t kIpv6 = 2;
    constexpr std::uint8_t kIpv4v6 = 3;
    if (!ue.ipv6_prefix.has_value()) {
        return {kIpv4};
    }
    return {ue.ipv4.has_value() ? kIpv4v6 : kIpv6};
}

} // namespace pfcp_core
