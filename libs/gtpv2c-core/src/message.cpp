#include "gtpv2c_core/message.hpp"

#include <algorithm>

namespace gtpv2c {

namespace {

constexpr std::uint8_t kVersion2 = 2;
constexpr std::uint8_t kTeidFlag = 0x08, kPiggybackFlag = 0x10;

void put(Bytes& out, std::uint32_t value, int octets) {
    for (int i = octets - 1; i >= 0; --i) {
        out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
}
std::uint32_t get(std::span<const std::uint8_t> in, std::size_t at, int octets) {
    std::uint32_t out = 0;
    for (int i = 0; i < octets; ++i) {
        out = out << 8 | in[at + static_cast<std::size_t>(i)];
    }
    return out;
}

bool without_teid(MessageType type) { // 5.5.1
    return type == MessageType::EchoRequest || type == MessageType::EchoResponse ||
           type == MessageType::VersionNotSupportedIndication;
}

} // namespace

Bytes encode(const Message& message) {
    Bytes body;
    if (message.teid.has_value()) {
        put(body, *message.teid, 4);
    }
    put(body, message.sequence & 0xFFFFFF, 3);
    body.push_back(0);
    for (const auto& ie : message.ies) {
        body.push_back(static_cast<std::uint8_t>(ie.type));
        put(body, static_cast<std::uint32_t>(ie.value.size()), 2);
        body.push_back(ie.instance & 0x0F);
        body.insert(body.end(), ie.value.begin(), ie.value.end());
    }
    Bytes out;
    out.push_back(
        static_cast<std::uint8_t>(kVersion2 << 5 | (message.teid.has_value() ? kTeidFlag : 0)));
    out.push_back(static_cast<std::uint8_t>(message.type));
    put(out, static_cast<std::uint32_t>(body.size()), 2);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

Decoded decode(std::span<const std::uint8_t> in) {
    Decoded out;
    if (in.empty()) {
        return out;
    }
    if (in[0] >> 5 != kVersion2) {
        out.error.other_version = true;
        return out;
    }
    if (in.size() < 8) {
        return out;
    }
    const bool has_teid = (in[0] & kTeidFlag) != 0;
    const std::size_t length = get(in, 2, 2);
    const std::size_t header = has_teid ? 12 : 8;
    Message message;
    message.type = static_cast<MessageType>(in[1]);
    // No message of N26 has another one behind it.
    if (4 + length != in.size() || in.size() < header || (in[0] & kPiggybackFlag) != 0 ||
        has_teid == without_teid(message.type)) {
        return out;
    }
    if (has_teid) {
        message.teid = get(in, 4, 4);
    }
    message.sequence = get(in, header - 4, 3);
    for (std::size_t at = header; at < in.size();) {
        if (in.size() - at < 4) {
            return out;
        }
        const std::size_t size = get(in, at + 1, 2);
        if (in.size() - at - 4 < size) {
            return out;
        }
        const auto value = in.subspan(at + 4, size);
        message.ies.push_back({static_cast<IeType>(in[at]),
                               static_cast<std::uint8_t>(in[at + 3] & 0x0F),
                               Bytes(value.begin(), value.end())});
        at += 4 + size;
    }
    out.message = std::move(message);
    return out;
}

const Ie* find(const Message& message, IeType type, std::uint8_t instance) {
    const auto it = std::find_if(message.ies.begin(), message.ies.end(), [&](const Ie& ie) {
        return ie.type == type && ie.instance == instance;
    });
    return it == message.ies.end() ? nullptr : &*it;
}

std::optional<Bytes> encode_imsi(const std::string& digits) {
    if (digits.empty() || digits.size() > 15 ||
        !std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    Bytes out;
    for (std::size_t i = 0; i < digits.size(); i += 2) {
        const int high = i + 1 < digits.size() ? digits[i + 1] - '0' : 0x0F;
        out.push_back(static_cast<std::uint8_t>(high << 4 | (digits[i] - '0')));
    }
    return out;
}

std::optional<std::string> decode_imsi(const Bytes& value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const int low = value[i] & 0x0F;
        const int high = value[i] >> 4;
        const bool last = i + 1 == value.size();
        if (low > 9 || (high > 9 && !(high == 0x0F && last))) {
            return std::nullopt;
        }
        out.push_back(static_cast<char>('0' + low));
        if (high <= 9) {
            out.push_back(static_cast<char>('0' + high));
        }
    }
    return out.empty() || out.size() > 15 ? std::nullopt : std::optional(out);
}

Bytes encode_cause(Cause cause) {
    return {static_cast<std::uint8_t>(cause), 0};
}

std::optional<Cause> decode_cause(const Bytes& value) {
    return value.size() < 2 ? std::nullopt : std::optional(static_cast<Cause>(value[0]));
}

Bytes encode_f_teid(const FTeid& f_teid) {
    Bytes out{static_cast<std::uint8_t>(0x80 | (f_teid.interface_type & 0x3F))};
    put(out, f_teid.teid, 4);
    out.insert(out.end(), f_teid.ipv4.begin(), f_teid.ipv4.end());
    return out;
}

std::optional<FTeid> decode_f_teid(const Bytes& value) {
    if (value.size() < 9 || (value[0] & 0x80) == 0) {
        return std::nullopt;
    }
    FTeid out;
    out.interface_type = value[0] & 0x3F;
    out.teid = get(value, 1, 4);
    std::copy_n(value.begin() + 5, 4, out.ipv4.begin());
    return out;
}

Bytes encode_guti(const Guti& guti) {
    Bytes out(guti.plmn.begin(), guti.plmn.end());
    put(out, guti.mme_group_id, 2);
    out.push_back(guti.mme_code);
    put(out, guti.m_tmsi, 4);
    return out;
}

std::optional<Guti> decode_guti(const Bytes& value) {
    if (value.size() < 10) {
        return std::nullopt;
    }
    Guti out;
    std::copy_n(value.begin(), 3, out.plmn.begin());
    out.mme_group_id = static_cast<std::uint16_t>(get(value, 3, 2));
    out.mme_code = value[5];
    out.m_tmsi = get(value, 6, 4);
    return out;
}

Bytes encode_complete_request(const CompleteRequest& request) {
    Bytes out{static_cast<std::uint8_t>(request.attach ? 0 : 1)};
    out.insert(out.end(), request.nas.begin(), request.nas.end());
    return out;
}

std::optional<CompleteRequest> decode_complete_request(const Bytes& value) {
    if (value.size() < 2 || value[0] > 1) {
        return std::nullopt;
    }
    return CompleteRequest{value[0] == 0, Bytes(value.begin() + 1, value.end())};
}

Bytes encode_indication_msv() {
    return {0, 0x01};
}
bool indication_msv(const Bytes& value) {
    return value.size() >= 2 && (value[1] & 0x01) != 0;
}
Bytes encode_attach_without_pdn() {
    return {0x04};
}
bool attach_without_pdn(const Bytes& value) {
    return !value.empty() && (value[0] & 0x04) != 0;
}

} // namespace gtpv2c
