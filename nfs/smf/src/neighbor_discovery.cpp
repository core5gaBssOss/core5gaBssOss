#include "neighbor_discovery.hpp"

#include <algorithm>

namespace smf::nd {

namespace {

constexpr std::size_t kHeader = 40; // RFC 8200 3
constexpr std::uint8_t kIcmpv6 = 58;
constexpr std::uint8_t kHopLimit = 255; // RFC 4861 4.1-4.4: proof that no router forwarded it
constexpr std::uint8_t kRouterSolicitation = 133;
constexpr std::uint8_t kRouterAdvertisement = 134;
constexpr std::uint8_t kNeighborSolicitation = 135;
constexpr std::uint8_t kNeighborAdvertisement = 136;
constexpr std::uint8_t kPrefixInformation = 3;
constexpr std::uint8_t kMtu = 5;
constexpr Ipv6 kAllNodes{0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01};

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFF));
    }
}

// RFC 4443 2.3 with the pseudo-header of RFC 8200 8.1. Over a message with a correct checksum the
// result is 0.
std::uint16_t checksum(std::span<const std::uint8_t> packet) {
    const auto message = packet.subspan(kHeader);
    std::uint32_t sum = static_cast<std::uint32_t>(message.size()) + kIcmpv6;
    const auto add = [&sum](std::span<const std::uint8_t> octets) {
        for (std::size_t i = 0; i < octets.size(); ++i) {
            sum += i % 2 == 0 ? static_cast<std::uint32_t>(octets[i]) << 8 : octets[i];
        }
    };
    add(packet.subspan(8, 32)); // source and destination
    add(message);
    while ((sum >> 16) != 0) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return static_cast<std::uint16_t>(~sum & 0xFFFF);
}

std::vector<std::uint8_t> packet(const Ipv6& to, const std::vector<std::uint8_t>& message) {
    std::vector<std::uint8_t> out{0x60,
                                  0,
                                  0,
                                  0,
                                  static_cast<std::uint8_t>(message.size() >> 8),
                                  static_cast<std::uint8_t>(message.size() & 0xFF),
                                  kIcmpv6,
                                  kHopLimit};
    out.insert(out.end(), kSmfLinkLocal.begin(), kSmfLinkLocal.end());
    out.insert(out.end(), to.begin(), to.end());
    out.insert(out.end(), message.begin(), message.end());
    const auto sum = checksum(out);
    out[kHeader + 2] = static_cast<std::uint8_t>(sum >> 8);
    out[kHeader + 3] = static_cast<std::uint8_t>(sum & 0xFF);
    return out;
}

// 6.1.1, 7.1.1: "All included options have a length that is greater than zero."
bool options_valid(std::span<const std::uint8_t> options) {
    while (!options.empty()) {
        const std::size_t length = options.size() < 2 ? 0 : options[1] * std::size_t{8};
        if (length == 0 || length > options.size()) {
            return false;
        }
        options = options.subspan(length);
    }
    return true;
}

} // namespace

std::vector<std::uint8_t> router_advertisement(const Advertisement& content) {
    constexpr std::uint32_t kInfinite = 0xFFFFFFFF;
    constexpr std::uint8_t kAutonomous = 0x40;
    std::vector<std::uint8_t> m{kRouterAdvertisement, 0, 0, 0};
    m.push_back(64); // Cur Hop Limit
    m.push_back(0);  // M and O clear: no DHCPv6
    m.push_back(static_cast<std::uint8_t>(content.router_lifetime_s >> 8));
    m.push_back(static_cast<std::uint8_t>(content.router_lifetime_s & 0xFF));
    put32(m, 0); // Reachable Time and Retrans Timer: unspecified
    put32(m, 0);
    m.insert(m.end(), {kPrefixInformation, 4, 64, kAutonomous});
    put32(m, kInfinite);
    put32(m, kInfinite);
    put32(m, 0);
    m.insert(m.end(), content.prefix.begin(), content.prefix.end());
    m.insert(m.end(), {kMtu, 1, 0, 0});
    put32(m, content.mtu);
    return packet(kAllNodes, m);
}

std::optional<Received> parse(std::span<const std::uint8_t> packet) {
    constexpr std::size_t kSolicitation = 8;
    constexpr std::size_t kNeighborMessage = 24;
    if (packet.size() < kHeader + kSolicitation || (packet[0] >> 4) != 6 || packet[6] != kIcmpv6 ||
        packet[7] != kHopLimit) {
        return std::nullopt;
    }
    const std::size_t length = (static_cast<std::size_t>(packet[4]) << 8) | packet[5];
    if (length < kSolicitation || packet.size() < kHeader + length) {
        return std::nullopt;
    }
    packet = packet.first(kHeader + length);
    const auto message = packet.subspan(kHeader);
    if (message[1] != 0 || checksum(packet) != 0) {
        return std::nullopt;
    }
    Received out;
    std::copy_n(packet.begin() + 8, out.source.size(), out.source.begin());
    if (message[0] == kRouterSolicitation && options_valid(message.subspan(kSolicitation))) {
        out.request = Request::RouterSolicitation;
        return out;
    }
    if (message[0] == kNeighborSolicitation && message.size() >= kNeighborMessage &&
        std::equal(kSmfLinkLocal.begin(), kSmfLinkLocal.end(), message.begin() + 8) &&
        options_valid(message.subspan(kNeighborMessage))) {
        out.request = Request::NeighborSolicitation;
        return out;
    }
    return std::nullopt;
}

std::vector<std::uint8_t> neighbor_advertisement(const Ipv6& solicitation_source) {
    constexpr std::uint8_t kRouter = 0x80;
    constexpr std::uint8_t kSolicited = 0x40;
    const bool unspecified = solicitation_source == Ipv6{}; // a UE looking for a duplicate
    std::vector<std::uint8_t> m{kNeighborAdvertisement, 0, 0, 0};
    m.push_back(unspecified ? kRouter : kRouter | kSolicited);
    m.insert(m.end(), 3, 0);
    m.insert(m.end(), kSmfLinkLocal.begin(), kSmfLinkLocal.end());
    return packet(unspecified ? kAllNodes : solicitation_source, m);
}

} // namespace smf::nd
