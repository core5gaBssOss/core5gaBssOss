#include "ike_core/eap5g.hpp"

namespace ike::eap {
namespace {

constexpr std::uint32_t kVendor3gpp = 10415;
constexpr std::uint32_t kMethodEap5g = 3; // TS 33.402 annex C

Bytes five_g(std::uint8_t code, std::uint8_t identifier, std::uint8_t id, View rest) {
    Bytes out{code, identifier};
    put16(out, static_cast<std::uint16_t>(14 + rest.size()));
    out.push_back(kTypeExpanded);
    out.push_back(static_cast<std::uint8_t>(kVendor3gpp >> 16));
    put16(out, static_cast<std::uint16_t>(kVendor3gpp));
    put32(out, kMethodEap5g);
    out.push_back(id);
    out.push_back(0);
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}

void read_parameters(View data, std::size_t length_octets, AnParameters& out) {
    while (data.size() > length_octets) {
        const std::size_t size = length_octets == 1 ? data[1] : get16(data, 1);
        const std::size_t head = 1 + length_octets;
        if (data.size() < head + size) {
            return;
        }
        const View value = data.subspan(head, size);
        Bytes copy(value.begin(), value.end());
        if (data[0] == 6 && size > 0) {
            out.ue_identity = std::move(copy);
        } else if (length_octets == 1) { // the extended ones have the UE identity only
            if (data[0] == 1 && size == 6) {
                out.guami = std::move(copy);
            } else if (data[0] == 2 && size == 3) {
                out.plmn = std::move(copy);
            } else if (data[0] == 3) {
                out.nssai = std::move(copy);
            } else if (data[0] == 4 && size == 1) {
                out.cause = static_cast<std::uint8_t>(value[0] & 0x0F);
            }
        }
        data = data.subspan(head + size);
    }
}

// Unit and value of a rate, 9.3.1.1: units are 1 Kbps times powers of 4, or 1 Mbps, 1 Gbps ... in
// the place of 1024.
void put_rate(Bytes& out, std::uint64_t bits_per_second) {
    std::uint8_t unit = 1;
    std::uint64_t step = 1000;
    while ((bits_per_second + step - 1) / step > 0xFFFF && unit < 0x19) {
        ++unit;
        step = unit % 5 == 1 ? step / 256 * 1000 : step * 4;
    }
    out.push_back(unit);
    put16(out, static_cast<std::uint16_t>((bits_per_second + step - 1) / step));
}

} // namespace

std::optional<Packet> parse(View data) {
    if (data.size() < 4 || get16(data, 2) < 4 || get16(data, 2) > data.size()) {
        return std::nullopt;
    }
    data = data.first(get16(data, 2)); // RFC 3748 4.1: octets after it are padding
    Packet out{.code = data[0], .identifier = data[1], .type = 0, .data = {}};
    if (out.code == kRequest || out.code == kResponse) {
        if (data.size() < 5) {
            return std::nullopt;
        }
        out.type = data[4];
        out.data.assign(data.begin() + 5, data.end());
    }
    return out;
}

Bytes result(std::uint8_t code, std::uint8_t identifier) {
    return {code, identifier, 0, 4};
}

std::optional<FiveG> parse_5g(const Packet& packet) {
    const View data = packet.data;
    if (packet.type != kTypeExpanded || data.size() < 9 || get32(data, 0) >> 8 != kVendor3gpp ||
        get32(data, 3) != kMethodEap5g) {
        return std::nullopt;
    }
    FiveG out{.id = data[7], .an = {}, .nas = {}};
    if (out.id != kNas) {
        return out;
    }
    View rest = data.subspan(9);
    if (rest.size() < 2 || rest.size() < 4U + get16(rest, 0)) {
        return std::nullopt;
    }
    const std::size_t an = get16(rest, 0);
    read_parameters(rest.subspan(2, an), 1, out.an);
    rest = rest.subspan(2 + an);
    const std::size_t size = get16(rest, 0);
    if (size == 0 || rest.size() < 2 + size) {
        return std::nullopt;
    }
    out.nas.assign(rest.begin() + 2, rest.begin() + 2 + static_cast<std::ptrdiff_t>(size));
    rest = rest.subspan(2 + size);
    if (rest.size() >= 2 && rest.size() >= 2U + get16(rest, 0)) {
        read_parameters(rest.subspan(2, get16(rest, 0)), 2, out.an);
    }
    return out;
}

Bytes start(std::uint8_t identifier) {
    return five_g(kRequest, identifier, kStart, {});
}
Bytes nas(std::uint8_t identifier, View message) {
    Bytes rest;
    put16(rest, static_cast<std::uint16_t>(message.size()));
    rest.insert(rest.end(), message.begin(), message.end());
    return five_g(kRequest, identifier, kNas, rest);
}
Bytes notification(std::uint8_t identifier, std::uint32_t tngf_ipv4) {
    Bytes rest;
    put16(rest, 6);
    rest.push_back(1); // TNGF IPv4 contact info
    rest.push_back(4);
    put32(rest, tngf_ipv4);
    return five_g(kRequest, identifier, kNotification, rest);
}
Bytes nas_response(std::uint8_t identifier, View an_parameters, View message) {
    Bytes rest;
    put16(rest, static_cast<std::uint16_t>(an_parameters.size()));
    rest.insert(rest.end(), an_parameters.begin(), an_parameters.end());
    put16(rest, static_cast<std::uint16_t>(message.size()));
    rest.insert(rest.end(), message.begin(), message.end());
    return five_g(kResponse, identifier, kNas, rest);
}
Bytes empty_response(std::uint8_t identifier, std::uint8_t message_id) {
    return five_g(kResponse, identifier, message_id, {});
}

Bytes qos_info(const QosInfo& info) {
    Bytes out{0, info.pdu_session, static_cast<std::uint8_t>(info.qfis.size())};
    out.insert(out.end(), info.qfis.begin(), info.qfis.end());
    out.push_back(static_cast<std::uint8_t>((info.default_sa ? 2 : 0) | (info.additional ? 4 : 0)));
    if (info.additional) {
        const auto& q = *info.additional;
        Bytes content{q.resource_type, q.priority};
        put16(content, q.delay_budget_half_ms);
        content.push_back(q.error_scalar);
        content.push_back(q.error_exponent);
        const bool gbr = q.resource_type != 2;
        if (gbr) {
            put16(content, q.averaging_window_half_ms);
        }
        if (q.resource_type == 1) {
            put16(content, q.burst_octets);
        }
        out.push_back(gbr ? 5 : 1);
        out.push_back(1);
        out.push_back(static_cast<std::uint8_t>(content.size()));
        out.insert(out.end(), content.begin(), content.end());
        if (gbr) {
            std::uint8_t id = 2;
            for (const auto rate : {q.mfbr_dl, q.mfbr_ul, q.gfbr_dl, q.gfbr_ul}) {
                out.push_back(id++);
                out.push_back(3);
                put_rate(out, rate);
            }
        }
    }
    out[0] = static_cast<std::uint8_t>(out.size() - 1); // counted from the octet after it
    return out;
}

std::array<std::uint8_t, kGreSize> gre(std::uint8_t qfi, bool rqi) {
    return {0x20,
            0,
            0,
            0,
            static_cast<std::uint8_t>(qfi & 0x3F),
            0,
            0,
            static_cast<std::uint8_t>(rqi ? 0x80 : 0)};
}
std::optional<std::uint8_t> gre_qfi(View packet) {
    if (packet.size() <= kGreSize || packet[0] != 0x20 || (packet[1] & 0x07) != 0) {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(packet[4] & 0x3F);
}

} // namespace ike::eap
