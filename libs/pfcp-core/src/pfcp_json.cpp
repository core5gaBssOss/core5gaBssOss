#include "pfcp_core/pfcp_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>

#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "pfcp_names.hpp"

namespace pfcp_core {

using nlohmann::json;

namespace {

constexpr int kDeepest = 4; // groups in groups; the specification has three

using Bytes = std::span<const std::uint8_t>;

std::uint64_t number(Bytes bytes) {
    std::uint64_t out = 0;
    for (const auto b : bytes) {
        out = (out << 8U) | b;
    }
    return out;
}

std::string hex(Bytes bytes) {
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const auto b : bytes) {
        std::array<char, 3> two{};
        std::snprintf(two.data(), two.size(), "%02x", static_cast<unsigned>(b));
        out += two.data();
    }
    return out;
}

std::string ipv4(Bytes a) {
    return std::to_string(a[0]) + "." + std::to_string(a[1]) + "." + std::to_string(a[2]) + "." +
           std::to_string(a[3]);
}

std::string ipv6(Bytes a) { // all eight groups
    std::string out;
    for (std::size_t i = 0; i < 16; i += 2) {
        out += (i == 0 ? "" : ":") + hex(a.subspan(i, 2));
    }
    return out;
}

// 8.2.13, 8.2.16, 8.2.44, 8.2.50, 8.2.86: a flag for each of the numbers that follow.
json volumes(Bytes value, std::span<const std::string_view> names) {
    json out = json::object();
    const auto flags = value[0];
    auto rest = value.subspan(1);
    for (std::size_t i = 0; i < names.size(); ++i) {
        if ((flags >> i & 1U) != 0) {
            if (rest.size() < 8) {
                return {};
            }
            out[std::string(names[i])] = number(rest.first(8));
            rest = rest.subspan(8);
        }
    }
    return out;
}

constexpr std::array<std::string_view, 6> kVolumes{
    "total", "uplink", "downlink", "packets_total", "packets_uplink", "packets_downlink"};
constexpr std::array<std::string_view, 2> kRates{"uplink", "downlink"};
constexpr std::array<std::string_view, 2> kAddresses{"ipv4", "ipv6"};
constexpr std::array<std::string_view, 2> kTunnel{"teid", "ipv4"};
constexpr std::array<std::string_view, 2> kSlice{"sst", "sd"};

// The members of an element that is not a group but has parts.
std::span<const std::string_view> members(std::uint16_t type) {
    switch (type) {
        case 31:  // Volume Threshold
        case 34:  // Subsequent Volume Threshold
        case 73:  // Volume Quota
        case 121: // Subsequent Volume Quota
            return std::span(kVolumes).first(3);
        case 66: // Volume Measurement
            return kVolumes;
        case 26: // MBR
        case 27: // GBR
            return kRates;
        case 93: // UE IP Address
            return kAddresses;
        case 21: // F-TEID
            return kTunnel;
        case 257: // S-NSSAI
        case 338: // HPLMN S-NSSAI
            return kSlice;
        default:
            return {};
    }
}

json value_of(std::uint16_t type, const std::vector<std::uint8_t>& value) {
    const Bytes bytes(value);
    if (bytes.empty()) {
        return {};
    }
    // Extendable elements may have more octets than are known here (8.1.1).
    const auto integer = [&](std::size_t octets, std::uint8_t mask = 0xff) -> json {
        if (bytes.size() < octets) {
            return {};
        }
        return octets == 1 ? json(bytes[0] & mask) : json(number(bytes.first(octets)));
    };
    switch (type) {
        case 31:
        case 34:
        case 66:
        case 73:
        case 121:
            return volumes(bytes, members(type));
        case 26:
        case 27:
            return bytes.size() < 10 ? json()
                                     : json{{"uplink", number(bytes.first(5))},
                                            {"downlink", number(bytes.subspan(5, 5))}};
        case 257:
        case 338:
            return bytes.size() < 4 ? json()
                                    : json{{"sst", bytes[0]}, {"sd", hex(bytes.subspan(1, 3))}};
        case 93: {
            const auto address = decode_ue_ip_address(value);
            json out = json::object();
            if (address.has_value() && address->ipv4.has_value()) {
                out["ipv4"] = ipv4(*address->ipv4);
            }
            if (address.has_value() && address->ipv6.has_value()) {
                out["ipv6"] = ipv6(*address->ipv6);
            }
            return out;
        }
        case 21: {
            const auto tunnel = decode_f_teid_allocated_ipv4(value);
            return tunnel.has_value() ? json{{"teid", tunnel->teid}, {"ipv4", ipv4(tunnel->ipv4)}}
                                      : json();
        }
        case 33:  // Monitoring Time
        case 96:  // Recovery Time Stamp
        case 163: // Activation Time
        case 164: // Deactivation Time
        {
            const auto time = decode_recovery_time_stamp(value);
            return time.has_value() ? json(static_cast<std::int64_t>(*time)) : json();
        }
        case 19:  // Cause
        case 88:  // BAR ID
        case 275: // RAT Type
            return integer(1);
        case 20: // Source Interface
        case 42: // Destination Interface
            return integer(1, 0x0f);
        case 113: // PDN Type
            return integer(1, 0x07);
        case 123: // RQI
            return integer(1, 0x01);
        case 124: // QFI
            return integer(1, 0x3f);
        case 56:  // PDR ID
        case 170: // MAR ID
        case 182: // Number of Reports
        case 269: // Validity Timer
            return integer(2);
        case 29:  // Precedence
        case 32:  // Time Threshold
        case 35:  // Subsequent Time Threshold
        case 36:  // Inactivity Detection Time
        case 52:  // Sequence Number
        case 67:  // Duration Measurement
        case 74:  // Time Quota
        case 81:  // URR ID
        case 104: // UR-SEQN
        case 108: // FAR ID
        case 109: // QER ID
        case 117: // User Plane Inactivity Timer
        case 120: // Aggregated URR ID
        case 122: // Subsequent Time Quota
        case 148: // Event Quota
        case 149: // Event Threshold
        case 150: // Subsequent Event Quota
        case 151: // Subsequent Event Threshold
        case 181: // Quota Validity Time
        case 234: // Average Packet Delay
        case 235: // Minimum Packet Delay
        case 236: // Maximum Packet Delay
            return integer(4);
        case 22:  // Network Instance
        case 24:  // Application ID
        case 232: // Data Network Access Identifier
            if (std::ranges::all_of(bytes, [](auto b) { return b > 0x20 && b < 0x7f; })) {
                return std::string(bytes.begin(), bytes.end());
            }
            return hex(bytes);
        default:
            return hex(bytes);
    }
}

json group_json(const std::vector<std::uint8_t>& ies, int depth) {
    json out = json::object();
    const auto decoded = decode_ies(ies);
    if (!decoded.has_value()) {
        return out;
    }
    for (const auto& ie : *decoded) {
        const auto known = names::kElements.find(ie.type);
        if (known == names::kElements.end() || out.contains(known->second.name)) {
            continue;
        }
        auto value = !known->second.grouped ? value_of(ie.type, ie.value)
                     : depth < kDeepest     ? group_json(ie.value, depth + 1)
                                            : json();
        if (!value.is_null()) {
            out[std::string(known->second.name)] = std::move(value);
        }
    }
    return out;
}

} // namespace

std::string message_name(MessageType type) {
    const auto it = names::kMessages.find(static_cast<std::uint8_t>(type));
    return it == names::kMessages.end() ? std::string{} : std::string(it->second);
}

json message_json(const std::vector<std::uint8_t>& ies) {
    return group_json(ies, 0);
}

std::optional<std::string> unknown_parameter(const std::string& message,
                                             const std::string& json_pointer) {
    if (std::ranges::none_of(names::kMessages,
                             [&](const auto& one) { return one.second == message; })) {
        return "PFCP has no message " + message;
    }
    std::vector<std::string> path;
    for (json::json_pointer rest(json_pointer); !rest.empty(); rest.pop_back()) {
        path.insert(path.begin(), rest.back());
    }
    for (std::size_t i = 0; i < path.size(); ++i) {
        const auto element = std::ranges::find_if(
            names::kElements, [&](const auto& one) { return one.second.name == path[i]; });
        if (element == names::kElements.end()) {
            return "PFCP has no information element " + path[i];
        }
        const auto inside = names::kContents.find(i == 0 ? message : path[i - 1]);
        if (inside == names::kContents.end() ||
            std::ranges::find(inside->second, path[i]) == inside->second.end()) {
            return (i == 0 ? message : path[i - 1]) + " has no " + path[i];
        }
        const bool last = i + 1 == path.size();
        if (element->second.grouped) {
            if (last) {
                return path[i] + " is a group: name one of its elements";
            }
            continue;
        }
        const auto parts = members(element->first);
        if (parts.empty()) {
            return last ? std::nullopt : std::optional(path[i] + " has no members");
        }
        if (i + 2 != path.size() || std::ranges::find(parts, path[i + 1]) == parts.end()) {
            std::string all;
            for (const auto part : parts) {
                all += (all.empty() ? "" : ", ") + std::string(part);
            }
            // A slice has a value of its own: its name.
            return last && parts.data() == kSlice.data() ? std::nullopt
                                                         : std::optional(path[i] + " has " + all);
        }
        return std::nullopt;
    }
    return std::nullopt;
}

json parameters() {
    json types = json::object();
    for (const auto& [number, element] : names::kElements) {
        const auto parts = element.grouped ? std::span<const std::string_view>{} : members(number);
        for (const auto part : parts) {
            types[std::string(element.name)][std::string(part)] = nullptr;
        }
    }
    for (const auto& [name, inside] : names::kContents) {
        for (const auto one : inside) {
            const auto element = std::ranges::find_if(
                names::kElements, [&](const auto& known) { return known.second.name == one; });
            const bool value = !element->second.grouped && members(element->first).empty();
            types[std::string(name)][std::string(one)] = value ? json() : json(one);
        }
    }
    json messages = json::object();
    for (const auto& [number, name] : names::kMessages) {
        if (types.contains(name)) {
            messages[std::string(name)] = name;
        }
    }
    return {{"messages", messages}, {"types", types}};
}

} // namespace pfcp_core
