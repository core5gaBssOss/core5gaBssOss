#include "n6_config.hpp"

#include <arpa/inet.h>
#include <charconv>

namespace upf {

namespace {

constexpr int kMinMtu = 1280; // the smallest an IPv6 link may have (RFC 8200 5)
constexpr int kMaxMtu = 9000;

bool is_ipv4_prefix(const std::string& text) {
    const auto slash = text.find('/');
    if (slash == std::string::npos) {
        return false;
    }
    in_addr address{};
    if (inet_pton(AF_INET, text.substr(0, slash).c_str(), &address) != 1) {
        return false;
    }
    int length = -1;
    const char* const begin = text.data() + slash + 1;
    const char* const end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(begin, end, length);
    if (error != std::errc{} || stop != end || length < 8 || length > 32) {
        return false;
    }
    const std::uint32_t host_bits = length == 32 ? 0 : 0xFFFFFFFFU >> length;
    return (ntohl(address.s_addr) & host_bits) == 0; // `ip route` refuses anything else
}

} // namespace

tl::expected<N6Config, std::string> parse_n6_config(const nlohmann::json& config) {
    N6Config out;
    const auto it = config.find("n6");
    if (it == config.end()) {
        return out;
    }
    try {
        out.mtu = it->value("mtu", out.mtu);
        out.ue_pools = it->value("ue_pools", out.ue_pools);
    } catch (const nlohmann::json::exception& e) {
        return tl::unexpected(std::string("n6: ") + e.what());
    }
    if (out.mtu < kMinMtu || out.mtu > kMaxMtu) {
        return tl::unexpected("n6.mtu must be " + std::to_string(kMinMtu) + " to " +
                              std::to_string(kMaxMtu));
    }
    for (const auto& pool : out.ue_pools) {
        if (!is_ipv4_prefix(pool)) {
            return tl::unexpected("n6.ue_pools: '" + pool +
                                  "' is not an IPv4 network (a.b.c.d/8-32)");
        }
    }
    return out;
}

} // namespace upf
