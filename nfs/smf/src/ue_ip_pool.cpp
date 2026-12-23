#include "ue_ip_pool.hpp"

#include <arpa/inet.h>
#include <sstream>
#include <stdexcept>

namespace smf {

namespace {

std::uint32_t to_u32(std::array<std::uint8_t, 4> a) {
    return (static_cast<std::uint32_t>(a[0]) << 24) | (static_cast<std::uint32_t>(a[1]) << 16) |
           (static_cast<std::uint32_t>(a[2]) << 8) | static_cast<std::uint32_t>(a[3]);
}

std::array<std::uint8_t, 4> from_u32(std::uint32_t v) {
    return {static_cast<std::uint8_t>(v >> 24),
            static_cast<std::uint8_t>(v >> 16),
            static_cast<std::uint8_t>(v >> 8),
            static_cast<std::uint8_t>(v)};
}

} // namespace

std::optional<std::array<std::uint8_t, 4>> UeIpPool::parse(const std::string& dotted) {
    std::array<std::uint8_t, 4> out{};
    std::istringstream in(dotted);
    for (int i = 0; i < 4; ++i) {
        int octet = -1;
        if (!(in >> octet) || octet < 0 || octet > 255) {
            return std::nullopt;
        }
        out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(octet);
        if (i < 3 && in.get() != '.') {
            return std::nullopt;
        }
    }
    if (in.peek() != std::char_traits<char>::eof()) {
        return std::nullopt;
    }
    return out;
}

std::string UeIpPool::to_string(std::array<std::uint8_t, 4> a) {
    return std::to_string(a[0]) + "." + std::to_string(a[1]) + "." + std::to_string(a[2]) + "." +
           std::to_string(a[3]);
}

std::optional<std::array<std::uint8_t, 16>> UeIpPool::parse_ipv6_prefix(const std::string& text) {
    const auto slash = text.find('/');
    if (slash == std::string::npos || text.substr(slash + 1) != "64") {
        return std::nullopt;
    }
    std::array<std::uint8_t, 16> out{};
    if (inet_pton(AF_INET6, text.substr(0, slash).c_str(), out.data()) != 1) {
        return std::nullopt;
    }
    return out;
}

std::string UeIpPool::ipv6_prefix_to_string(const std::array<std::uint8_t, 16>& prefix) {
    char buf[INET6_ADDRSTRLEN] = {};
    inet_ntop(AF_INET6, prefix.data(), buf, sizeof(buf));
    return std::string(buf) + "/64";
}

UeIpPool::UeIpPool(const std::map<std::string, std::string>& pools,
                   const std::map<std::string, std::string>& ipv6_prefix_pools) {
    for (const auto& [dnn, text] : ipv6_prefix_pools) {
        const auto slash = text.find('/');
        std::array<std::uint8_t, 16> base{};
        int len = -1;
        if (slash != std::string::npos &&
            inet_pton(AF_INET6, text.substr(0, slash).c_str(), base.data()) == 1) {
            try {
                len = std::stoi(text.substr(slash + 1));
            } catch (const std::exception&) {
                len = -1;
            }
        }
        if (len < 16 || len > 64) {
            throw std::invalid_argument("ue_ipv6_prefix_pools: '" + text + "' for DNN '" + dnn +
                                        "' is not an IPv6 prefix/len with len 16..64");
        }
        std::uint64_t high = 0;
        for (std::size_t i = 0; i < 8; ++i) {
            high = (high << 8) | base[i];
        }
        const std::uint64_t mask = len == 64 ? ~0ULL : ~((1ULL << (64 - len)) - 1);
        Pool6 p;
        p.network = high & mask;
        p.count = len == 64 ? 1 : (1ULL << (64 - len));
        pools6_.emplace(dnn, std::move(p));
    }

    for (const auto& [dnn, cidr] : pools) {
        const auto slash = cidr.find('/');
        const auto base = slash == std::string::npos ? std::nullopt : parse(cidr.substr(0, slash));
        int len = -1;
        try {
            len = slash == std::string::npos ? -1 : std::stoi(cidr.substr(slash + 1));
        } catch (const std::exception&) {
            len = -1;
        }
        if (!base.has_value() || len < 8 || len > 30) {
            throw std::invalid_argument("ue_ipv4_pools: '" + cidr + "' for DNN '" + dnn +
                                        "' is not a.b.c.d/len with len 8..30");
        }
        const std::uint32_t mask = len == 0 ? 0 : (0xFFFFFFFFU << (32 - len));
        const std::uint32_t network = to_u32(*base) & mask;
        Pool p;
        p.first = network + 1;
        p.last = (network | ~mask) - 1;
        pools_.emplace(dnn, std::move(p));
    }
}

bool UeIpPool::has_ipv4(const std::string& dnn) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pools_.count(dnn) != 0;
}

bool UeIpPool::has_ipv6(const std::string& dnn) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pools6_.count(dnn) != 0;
}

std::optional<UeIpPool::Ipv6Lease> UeIpPool::allocate_ipv6(const std::string& dnn) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = pools6_.find(dnn);
    if (it == pools6_.end()) {
        return std::nullopt;
    }
    auto& p = it->second;
    std::uint64_t index = 0;
    for (const auto used : p.in_use) {
        if (used != index) {
            break;
        }
        ++index;
    }
    if (index >= p.count) {
        return std::nullopt;
    }
    p.in_use.insert(index);
    Ipv6Lease lease;
    const std::uint64_t high = p.network + index;
    const std::uint64_t iid = index + 1;
    for (std::size_t i = 0; i < 8; ++i) {
        lease.prefix[i] = static_cast<std::uint8_t>(high >> (8 * (7 - i)));
        lease.interface_id[i] = static_cast<std::uint8_t>(iid >> (8 * (7 - i)));
    }
    return lease;
}

void UeIpPool::release_ipv6(const std::string& dnn, const std::array<std::uint8_t, 16>& prefix) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = pools6_.find(dnn);
    if (it == pools6_.end()) {
        return;
    }
    std::uint64_t high = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        high = (high << 8) | prefix[i];
    }
    if (high >= it->second.network) {
        it->second.in_use.erase(high - it->second.network);
    }
}

std::optional<std::array<std::uint8_t, 4>> UeIpPool::allocate(const std::string& dnn) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = pools_.find(dnn);
    if (it == pools_.end()) {
        return std::nullopt;
    }
    auto& p = it->second;
    // Lowest free address: walk the in-use set, which is ordered, for the first gap.
    std::uint32_t candidate = p.first;
    for (const auto used : p.in_use) {
        if (used != candidate) {
            break;
        }
        ++candidate;
    }
    if (candidate > p.last) {
        return std::nullopt;
    }
    p.in_use.insert(candidate);
    return from_u32(candidate);
}

void UeIpPool::release(const std::string& dnn, std::array<std::uint8_t, 4> address) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = pools_.find(dnn); it != pools_.end()) {
        it->second.in_use.erase(to_u32(address));
    }
}

void UeIpPool::reserve(const std::string& dnn, std::array<std::uint8_t, 4> address) {
    const std::lock_guard lock(mutex_);
    const auto value = to_u32(address);
    if (const auto it = pools_.find(dnn);
        it != pools_.end() && value >= it->second.first && value <= it->second.last) {
        it->second.in_use.insert(value);
    }
}

void UeIpPool::reserve_ipv6(const std::string& dnn, const std::array<std::uint8_t, 16>& prefix) {
    std::uint64_t high = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        high = (high << 8U) | prefix[i];
    }
    const std::lock_guard lock(mutex_);
    if (const auto it = pools6_.find(dnn); it != pools6_.end() && high >= it->second.network &&
                                           high - it->second.network < it->second.count) {
        it->second.in_use.insert(high - it->second.network);
    }
}

} // namespace smf
