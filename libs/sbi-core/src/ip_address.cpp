#include "sbi_core/ip_address.hpp"

#include <arpa/inet.h>
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>

namespace sbi_core {

namespace {

struct Prefix {
    std::array<std::uint8_t, 16> octets{};
    int bits = 128;
};

std::optional<Prefix> parse_ipv6(const std::string& text) {
    Prefix out;
    const auto slash = text.find('/');
    if (inet_pton(AF_INET6, text.substr(0, slash).c_str(), out.octets.data()) != 1) {
        return std::nullopt;
    }
    if (slash != std::string::npos) {
        const char* end = text.data() + text.size();
        const auto [ptr, ec] = std::from_chars(text.data() + slash + 1, end, out.bits);
        if (ec != std::errc{} || ptr != end || out.bits < 0 || out.bits > 128) {
            return std::nullopt;
        }
    }
    return out;
}

} // namespace

bool same_ip(const std::string& a, const std::string& b) {
    if (a.find('/') != std::string::npos || b.find('/') != std::string::npos) {
        return false;
    }
    const auto x = parse_ipv6(a);
    const auto y = parse_ipv6(b);
    if (x.has_value() || y.has_value()) {
        return x.has_value() && y.has_value() && x->octets == y->octets;
    }
    in_addr v4{};
    return a == b && inet_pton(AF_INET, a.c_str(), &v4) == 1;
}

bool ipv6_prefix_contains(const std::string& prefix, const std::string& address) {
    const auto p = parse_ipv6(prefix);
    const auto a = parse_ipv6(address);
    if (!p.has_value() || !a.has_value() || a->bits < p->bits) {
        return false;
    }
    for (int bit = 0; bit < p->bits; bit += 8) {
        const auto i = static_cast<std::size_t>(bit / 8);
        const int rest = p->bits - bit;
        const int mask = rest >= 8 ? 0xFF : (0xFF << (8 - rest)) & 0xFF;
        if (((p->octets[i] ^ a->octets[i]) & mask) != 0) {
            return false;
        }
    }
    return true;
}

} // namespace sbi_core
