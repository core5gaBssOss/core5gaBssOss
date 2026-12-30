#include "uas_core/service_level_aa.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <array>

namespace uas {

namespace {

// TS 24.501 table 9.11.2.10.1.
constexpr std::uint8_t kDeviceId = 0x10, kServerAddress = 0x20, kResponse = 0x30,
                       kPayloadType = 0x40, kPayload = 0x70, kPending = 0xA0;

bool printable(std::span<const std::uint8_t> text) {
    return std::ranges::none_of(text, [](std::uint8_t c) { return c < 0x20 || c == 0x7F; });
}

std::optional<std::string> ip_text(int family, const std::uint8_t* octets) {
    std::array<char, INET6_ADDRSTRLEN> out{};
    if (::inet_ntop(family, octets, out.data(), out.size()) == nullptr) {
        return std::nullopt;
    }
    return std::string(out.data());
}

// TS 23.003 19.4.2.1: labels, each behind its length.
std::optional<std::string> fqdn_text(std::span<const std::uint8_t> value) {
    std::string out;
    while (!value.empty()) {
        const std::size_t size = value.front();
        if (size == 0 && value.size() == 1 && !out.empty()) {
            break; // the root label
        }
        if (size == 0 || size > 63 || size + 1 > value.size()) {
            return std::nullopt;
        }
        const auto label = value.subspan(1, size);
        if (!std::ranges::all_of(label, [](std::uint8_t c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       c == '-' || c == '_';
            })) {
            return std::nullopt;
        }
        out += (out.empty() ? "" : ".") + std::string(label.begin(), label.end());
        value = value.subspan(size + 1);
    }
    if (out.empty()) {
        return std::nullopt;
    }
    return out;
}

// TS 24.501 9.11.2.12. Empty for a spare type, which is ignored.
std::optional<std::string> address_text(std::span<const std::uint8_t> value) {
    constexpr std::uint8_t kIpv4 = 1, kIpv6 = 2, kIpv4v6 = 3, kFqdn = 4;
    if (value.size() < 2) {
        return std::nullopt;
    }
    const auto address = value.subspan(1);
    switch (value.front()) {
        case kIpv4:
            return address.size() == 4 ? ip_text(AF_INET, address.data()) : std::nullopt;
        case kIpv6:
            return address.size() == 16 ? ip_text(AF_INET6, address.data()) : std::nullopt;
        case kIpv4v6: // the IPv4 one stands for both
            return address.size() == 20 ? ip_text(AF_INET, address.data()) : std::nullopt;
        case kFqdn:
            return fqdn_text(address);
        default:
            return std::string{};
    }
}

} // namespace

bool only_for_c2(const std::vector<AaPayload>& payloads) {
    return !payloads.empty() &&
           std::ranges::all_of(payloads, [](const auto& one) { return one.type == kC2Payload; });
}

std::optional<ServiceLevelAa> decode_service_level_aa(std::span<const std::uint8_t> in) {
    ServiceLevelAa out;
    std::optional<std::uint8_t> type;
    while (!in.empty()) {
        const std::uint8_t iei = in.front();
        if (iei >= 0x80) { // type 1: one octet
            if ((iei & 0xF0) == kPending) {
                out.pending = (iei & 0x01) != 0;
            }
            in = in.subspan(1);
            continue;
        }
        const bool wide = (iei & 0xF0) == 0x70; // type 6: two octets of length
        const std::size_t header = wide ? 3 : 2;
        if (in.size() < header) {
            return std::nullopt;
        }
        const std::size_t size =
            wide ? (static_cast<std::size_t>(in[1]) << 8) | in[2] : static_cast<std::size_t>(in[1]);
        if (in.size() < header + size) {
            return std::nullopt;
        }
        const auto value = in.subspan(header, size);
        in = in.subspan(header + size);
        switch (iei) {
            case kDeviceId:
                if (value.empty() || !printable(value)) {
                    return std::nullopt;
                }
                out.device_id.assign(value.begin(), value.end());
                break;
            case kServerAddress: {
                auto address = address_text(value);
                if (!address.has_value()) {
                    return std::nullopt;
                }
                out.server_address = std::move(*address);
                break;
            }
            case kResponse:
                if (value.size() != 1) {
                    return std::nullopt;
                }
                out.result = static_cast<AaResult>(value[0] & 0x03);
                out.c2_result = static_cast<AaResult>((value[0] >> 2) & 0x03);
                break;
            case kPayloadType:
                if (value.size() != 1) {
                    return std::nullopt;
                }
                type = value[0];
                break;
            case kPayload:
                if (value.empty()) {
                    return std::nullopt;
                }
                out.payloads.push_back({.type = type, .data = {value.begin(), value.end()}});
                type.reset(); // it belongs to the payload behind it
                break;
            default:
                break;
        }
    }
    return out;
}

std::vector<std::uint8_t> encode_service_level_aa(const ServiceLevelAa& aa) {
    std::vector<std::uint8_t> out;
    if (!aa.device_id.empty()) {
        const auto size = std::min<std::size_t>(aa.device_id.size(), 255);
        out.push_back(kDeviceId);
        out.push_back(static_cast<std::uint8_t>(size));
        out.insert(out.end(),
                   aa.device_id.begin(),
                   aa.device_id.begin() + static_cast<std::ptrdiff_t>(size));
    }
    if (aa.result != AaResult::NoInformation || aa.c2_result != AaResult::NoInformation) {
        out.push_back(kResponse);
        out.push_back(1);
        out.push_back(static_cast<std::uint8_t>(static_cast<std::uint8_t>(aa.result) |
                                                (static_cast<std::uint8_t>(aa.c2_result) << 2)));
    }
    for (const auto& payload : aa.payloads) {
        if (payload.data.empty() || payload.data.size() > 0xFFFF) {
            continue;
        }
        if (payload.type.has_value()) {
            out.push_back(kPayloadType);
            out.push_back(1);
            out.push_back(*payload.type);
        }
        out.push_back(kPayload);
        out.push_back(static_cast<std::uint8_t>(payload.data.size() >> 8));
        out.push_back(static_cast<std::uint8_t>(payload.data.size()));
        out.insert(out.end(), payload.data.begin(), payload.data.end());
    }
    if (aa.pending) {
        out.push_back(kPending | 0x01);
    }
    return out;
}

} // namespace uas
