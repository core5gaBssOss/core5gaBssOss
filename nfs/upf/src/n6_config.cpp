#include "n6_config.hpp"

#include <arpa/inet.h>
#include <array>
#include <charconv>

namespace upf {

namespace {

constexpr int kMinMtu = 1280; // the smallest an IPv6 link may have (RFC 8200 5)
constexpr int kMaxMtu = 9000;

// `ip route` refuses a network with host bits set, so this does too.
bool is_network(const std::string& text) {
    const auto slash = text.find('/');
    if (slash == std::string::npos) {
        return false;
    }
    const std::string host = text.substr(0, slash);
    std::array<std::uint8_t, 16> address{};
    const bool v6 = inet_pton(AF_INET6, host.c_str(), address.data()) == 1;
    if (!v6 && inet_pton(AF_INET, host.c_str(), address.data()) != 1) {
        return false;
    }
    const int shortest = v6 ? 16 : 8;
    const int longest = v6 ? 64 : 32; // a UE has a /64
    int length = -1;
    const char* const begin = text.data() + slash + 1;
    const char* const end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(begin, end, length);
    if (error != std::errc{} || stop != end || length < shortest || length > longest) {
        return false;
    }
    for (int bit = length; bit < (v6 ? 128 : 32); ++bit) {
        if ((address[static_cast<std::size_t>(bit / 8)] & (0x80 >> (bit % 8))) != 0) {
            return false;
        }
    }
    return true;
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
        if (!is_network(pool)) {
            return tl::unexpected("n6.ue_pools: '" + pool +
                                  "' is not a network (IPv4 /8 to /32, IPv6 /16 to /64)");
        }
    }
    return out;
}

tl::expected<downlink::BufferLimits, std::string>
parse_buffer_limits(const nlohmann::json& config) {
    downlink::BufferLimits out;
    const auto it = config.find("dl_buffering");
    if (it == config.end()) {
        return out;
    }
    std::string wrong;
    const auto read =
        [&](const char* name, std::int64_t fallback, std::int64_t low, std::int64_t high) {
            const auto value = it->value(name, fallback);
            if (value < low || value > high) {
                wrong = std::string("dl_buffering.") + name + " must be " + std::to_string(low) +
                        " to " + std::to_string(high);
            }
            return static_cast<std::uint64_t>(value);
        };
    try {
        out.packets_per_session = read("packets_per_session", 100, 1, 10000);
        out.total_octets = read("total_megabytes", 64, 1, 4096) * 1024 * 1024;
        out.max_age_ms = read("max_age_seconds", 30, 1, 600) * 1000;
        out.report_again_ms = read("report_again_seconds", 10, 0, 600) * 1000;
    } catch (const nlohmann::json::exception& e) {
        return tl::unexpected(std::string("dl_buffering: ") + e.what());
    }
    if (!wrong.empty()) {
        return tl::unexpected(wrong);
    }
    return out;
}

tl::expected<int, std::string> parse_n3_receive_buffer(const nlohmann::json& config) {
    constexpr std::int64_t kLow = 208;
    constexpr std::int64_t kHigh = 1048576;
    try {
        const auto kilobytes = config.value("n3_receive_buffer_kilobytes", std::int64_t{8192});
        if (kilobytes < kLow || kilobytes > kHigh) {
            return tl::unexpected("n3_receive_buffer_kilobytes must be " + std::to_string(kLow) +
                                  " to " + std::to_string(kHigh));
        }
        return static_cast<int>(kilobytes);
    } catch (const nlohmann::json::exception& e) {
        return tl::unexpected(std::string("n3_receive_buffer_kilobytes: ") + e.what());
    }
}

tl::expected<std::array<std::uint8_t, 4>, std::string>
parse_n3_bind_address(const nlohmann::json& config, std::array<std::uint8_t, 4> advertised) {
    try {
        const auto text = config.value("n3_bind_address", std::string());
        if (text.empty()) {
            return advertised;
        }
        std::array<std::uint8_t, 4> out{};
        if (inet_pton(AF_INET, text.c_str(), out.data()) != 1) {
            return tl::unexpected("n3_bind_address must be an IPv4 address or empty, not " + text);
        }
        return out;
    } catch (const nlohmann::json::exception& e) {
        return tl::unexpected(std::string("n3_bind_address: ") + e.what());
    }
}

} // namespace upf
