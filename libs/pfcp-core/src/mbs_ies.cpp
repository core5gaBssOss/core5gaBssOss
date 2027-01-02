#include "pfcp_core/mbs_ies.hpp"

#include <algorithm>
#include <charconv>

#include "pfcp_core/session_ies.hpp"

namespace pfcp_core::mbs {

namespace {

constexpr std::uint8_t kTmgi = 0x01; // 8.2.206
constexpr std::uint8_t kSsmi = 0x02;
constexpr std::uint8_t kJoin = 0x02; // 8.2.208
constexpr std::uint8_t kRestore = 0x04;
constexpr std::uint8_t kV4 = 0x01; // 8.2.209
constexpr std::uint8_t kChoose = 0x04;
constexpr std::uint8_t kMbsu = 0x10;            // 8.2.26, octet 6
constexpr std::uint8_t kIqfisn = 0x01;          // 8.2.174
constexpr std::uint8_t kIpv4AddressType = 0x04; // 8.2.207: type 0, length 4
constexpr std::uint8_t kMulticastV4 = 0x02;     // 8.2.137 and 8.2.138

void put(Octets& out, IeType type, const Octets& value) {
    encode_ie(out, static_cast<std::uint16_t>(type), value);
}
const Ie* find(const std::vector<Ie>& ies, IeType type) {
    return find_ie(ies, static_cast<std::uint16_t>(type));
}
Octets two(std::uint16_t value) {
    return {static_cast<std::uint8_t>(value >> 8U), static_cast<std::uint8_t>(value)};
}
std::optional<std::uint16_t> two(const Octets& value, std::size_t at = 0) {
    if (value.size() < at + 2) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>((value[at] << 8U) | value[at + 1]);
}
Ipv4 four(const Octets& value, std::size_t at) {
    return {value[at], value[at + 1], value[at + 2], value[at + 3]};
}
bool digits(const std::string& text, std::size_t least, std::size_t most) {
    return text.size() >= least && text.size() <= most &&
           std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

Octets encode(const SessionId& id) {
    Octets out{0};
    if (id.tmgi.has_value()) {
        out[0] |= kTmgi;
        out.insert(out.end(), id.tmgi->begin(), id.tmgi->end());
    }
    if (id.ssm.has_value()) { // 8.2.207: the group, then the source
        out[0] |= kSsmi;
        for (const auto& address : {id.ssm->destination, id.ssm->source}) {
            out.push_back(kIpv4AddressType);
            out.insert(out.end(), address.begin(), address.end());
        }
    }
    return out;
}

std::optional<SessionId> decode_session_id(const Octets& value) {
    if (value.empty() || (value[0] & (kTmgi | kSsmi)) == 0) {
        return std::nullopt;
    }
    SessionId id;
    std::size_t at = 1;
    if ((value[0] & kTmgi) != 0) {
        if (value.size() < at + 6) {
            return std::nullopt;
        }
        std::copy_n(value.begin() + 1, 6, id.tmgi.emplace().begin());
        at += 6;
    }
    if ((value[0] & kSsmi) != 0) {
        if (value.size() < at + 10 || value[at] != kIpv4AddressType ||
            value[at + 5] != kIpv4AddressType) {
            return std::nullopt;
        }
        id.ssm = Ssm{.source = four(value, at + 6), .destination = four(value, at + 1)};
    }
    return id;
}

} // namespace

std::optional<std::array<std::uint8_t, 6>>
tmgi_octets(const std::string& service_id, const std::string& mcc, const std::string& mnc) {
    std::uint32_t service = 0;
    const auto* end = service_id.data() + service_id.size();
    const auto read = std::from_chars(service_id.data(), end, service, 16);
    if (service_id.size() != 6 || read.ec != std::errc() || read.ptr != end || !digits(mcc, 3, 3) ||
        !digits(mnc, 2, 3)) {
        return std::nullopt;
    }
    const auto digit = [](char c) { return static_cast<std::uint8_t>(c - '0'); };
    const auto pair = [](std::uint8_t high, std::uint8_t low) {
        return static_cast<std::uint8_t>((high << 4U) | low);
    };
    return std::array<std::uint8_t, 6>{
        static_cast<std::uint8_t>(service >> 16U),
        static_cast<std::uint8_t>(service >> 8U),
        static_cast<std::uint8_t>(service),
        pair(digit(mcc[1]), digit(mcc[0])),
        pair(mnc.size() == 3 ? digit(mnc[2]) : std::uint8_t{0xF}, digit(mcc[2])),
        pair(digit(mnc[1]), digit(mnc[0]))};
}

Octets encode(const Control& control) {
    Octets out;
    put(out, IeType::MbsSessionIdentifier, encode(control.session));
    if (control.area_session.has_value()) {
        put(out, IeType::AreaSessionId, two(*control.area_session));
    }
    const auto flags =
        static_cast<std::uint8_t>((control.join ? kJoin : 0) | (control.restore ? kRestore : 0));
    if (flags != 0) {
        put(out, IeType::MbsN4mbReqFlags, {flags});
    }
    return out;
}

std::optional<Control> decode_control(const Octets& value) {
    const auto ies = decode_ies(value);
    const auto* id = ies.has_value() ? find(*ies, IeType::MbsSessionIdentifier) : nullptr;
    const auto session = id != nullptr ? decode_session_id(id->value) : std::nullopt;
    if (!session.has_value()) {
        return std::nullopt;
    }
    Control control;
    control.session = *session;
    if (const auto* area = find(*ies, IeType::AreaSessionId); area != nullptr) {
        control.area_session = two(area->value);
        if (!control.area_session.has_value()) {
            return std::nullopt;
        }
    }
    if (const auto* flags = find(*ies, IeType::MbsN4mbReqFlags);
        flags != nullptr && !flags->value.empty()) {
        control.join = (flags->value[0] & kJoin) != 0;
        control.restore = (flags->value[0] & kRestore) != 0;
    }
    return control;
}

Octets encode(const LocalIngressTunnel& tunnel) {
    if (tunnel.choose) {
        return {static_cast<std::uint8_t>(kV4 | kChoose)};
    }
    Octets out{kV4};
    const auto port = two(tunnel.port);
    out.insert(out.end(), port.begin(), port.end());
    out.insert(out.end(), tunnel.address.begin(), tunnel.address.end());
    return out;
}

std::optional<LocalIngressTunnel> decode_local_ingress_tunnel(const Octets& value) {
    if (value.empty() || (value[0] & kV4) == 0) {
        return std::nullopt;
    }
    if ((value[0] & kChoose) != 0) {
        return LocalIngressTunnel{.choose = true};
    }
    if (value.size() < 7) {
        return std::nullopt;
    }
    return LocalIngressTunnel{.port = *two(value, 1), .address = four(value, 3)};
}

Octets encode(const Ssm& ssm) {
    Octets out;
    for (const auto& [type, address] : {std::pair{IeType::IpMulticastAddress, ssm.destination},
                                        std::pair{IeType::SourceIpAddress, ssm.source}}) {
        Octets value{kMulticastV4};
        value.insert(value.end(), address.begin(), address.end());
        put(out, type, value);
    }
    return out;
}

Octets encode(const Station& station) {
    Octets out;
    put(out, IeType::DestinationInterface, encode_destination_interface(InterfaceValue::Access));
    put(out, IeType::MbsUnicastParametersId, two(station.id));
    put(out,
        IeType::OuterHeaderCreation,
        encode_outer_header_creation_gtpu_ipv4(station.teid, station.address));
    return out;
}

std::optional<Station> decode_station(const Octets& value) {
    const auto ies = decode_ies(value);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* id = find(*ies, IeType::MbsUnicastParametersId);
    const auto* header = find(*ies, IeType::OuterHeaderCreation);
    const auto number = id != nullptr ? two(id->value) : std::nullopt;
    const auto to =
        header != nullptr ? decode_outer_header_creation_gtpu_ipv4(header->value) : std::nullopt;
    if (!number.has_value() || !to.has_value()) {
        return std::nullopt;
    }
    return Station{.id = *number, .teid = to->teid, .address = to->ipv4};
}

Octets encode_remove_station(std::uint16_t id) {
    Octets out;
    put(out, IeType::MbsUnicastParametersId, two(id));
    return out;
}

std::optional<std::uint16_t> decode_remove_station(const Octets& value) {
    const auto ies = decode_ies(value);
    const auto* id = ies.has_value() ? find(*ies, IeType::MbsUnicastParametersId) : nullptr;
    return id != nullptr ? two(id->value) : std::nullopt;
}

Octets encode_apply_action_unicast() {
    return {0, kMbsu};
}
bool is_apply_action_unicast(const Octets& value) {
    return value.size() >= 2 && (value[1] & kMbsu) != 0;
}

Octets encode_insert_sequence_numbers() {
    return {kIqfisn};
}
bool inserts_sequence_numbers(const Octets& value) {
    return !value.empty() && (value[0] & kIqfisn) != 0;
}

Octets gpdu_header(std::uint32_t teid,
                   std::uint8_t qfi,
                   std::optional<std::uint32_t> sequence_number,
                   std::size_t tpdu_octets) {
    const std::uint32_t number = sequence_number.value_or(0);
    const std::size_t extension = sequence_number.has_value() ? 8 : 4;
    const std::size_t length = 4 + extension + tpdu_octets;
    Octets out{0x34, // version 1, GTP, with an extension header (TS 29.281 5.1)
               0xFF, // G-PDU
               static_cast<std::uint8_t>(length >> 8U),
               static_cast<std::uint8_t>(length),
               static_cast<std::uint8_t>(teid >> 24U),
               static_cast<std::uint8_t>(teid >> 16U),
               static_cast<std::uint8_t>(teid >> 8U),
               static_cast<std::uint8_t>(teid),
               0,
               0,
               0,
               0x85, // PDU Session Container
               static_cast<std::uint8_t>(extension / 4),
               // PDU Type 0; MSNP is bit 1
               static_cast<std::uint8_t>(sequence_number.has_value() ? 0x02 : 0x00),
               static_cast<std::uint8_t>(qfi & 0x3FU)};
    if (sequence_number.has_value()) {
        for (const unsigned shift : {24U, 16U, 8U, 0U}) {
            out.push_back(static_cast<std::uint8_t>(number >> shift));
        }
    }
    out.push_back(0); // no further extension header
    return out;
}

} // namespace pfcp_core::mbs
