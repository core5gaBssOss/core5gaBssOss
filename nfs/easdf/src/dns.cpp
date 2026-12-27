#include "dns.hpp"

#include <algorithm>
#include <cstddef>

namespace easdf {
namespace {

constexpr std::size_t kHeader = 12;
constexpr std::uint16_t kTypeOpt = 41;
constexpr std::uint16_t kClassIn = 1;
constexpr std::uint16_t kOptionSubnet = 8;
constexpr std::uint16_t kOurUdpSize = 1232;
constexpr std::size_t kSmallestUdp = 512; // without EDNS, RFC 1035 4.2.1

std::uint16_t u16(const Bytes& in, std::size_t at) {
    return static_cast<std::uint16_t>(in[at] << 8 | in[at + 1]);
}
void put16(Bytes& out, std::size_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}
void set16(Bytes& out, std::size_t at, std::size_t value) {
    out[at] = static_cast<std::uint8_t>(value >> 8);
    out[at + 1] = static_cast<std::uint8_t>(value);
}

// Moves `at` behind the name. A pointer has to point backwards, so there is no loop.
std::optional<std::string> read_name(const Bytes& in, std::size_t& at) {
    std::string out;
    std::size_t here = at;
    bool jumped = false;
    while (true) {
        if (here >= in.size()) {
            return std::nullopt;
        }
        const std::size_t length = in[here];
        if ((length & 0xC0) == 0xC0) {
            if (here + 1 >= in.size()) {
                return std::nullopt;
            }
            const std::size_t to = (length & 0x3F) << 8 | in[here + 1];
            if (to >= here || to < kHeader) {
                return std::nullopt;
            }
            if (!jumped) {
                at = here + 2;
            }
            jumped = true;
            here = to;
            continue;
        }
        if (length > 63 || here + 1 + length > in.size() || out.size() + length + 1 > 254) {
            return std::nullopt;
        }
        ++here;
        if (length == 0) {
            break;
        }
        if (!out.empty()) {
            out += '.';
        }
        for (std::size_t i = 0; i < length; ++i, ++here) {
            const auto c = static_cast<char>(in[here]);
            if (c <= ' ' || c > '~' || c == '.') { // would read as another name
                return std::nullopt;
            }
            out += static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
        }
    }
    if (!jumped) {
        at = here;
    }
    return out;
}

struct Layout {
    DnsMessage message;
    std::size_t question_end = 0;
    std::size_t opt = 0; // 0: none
    std::size_t opt_end = 0;
    std::size_t additional_before_opt = 0; // records
};

std::optional<ClientSubnet> read_subnet(const Bytes& in, std::size_t at, std::size_t length) {
    if (length < 4) {
        return std::nullopt;
    }
    ClientSubnet out{.family = u16(in, at),
                     .source_prefix = in[at + 2],
                     .scope_prefix = in[at + 3],
                     .address = {}};
    const std::size_t size = out.family == 1 ? 4 : out.family == 2 ? 16 : 0;
    if (size == 0 || out.source_prefix > size * 8 || out.scope_prefix > size * 8 ||
        length - 4 != (out.source_prefix + 7U) / 8) {
        return std::nullopt;
    }
    out.address.assign(in.begin() + static_cast<std::ptrdiff_t>(at + 4),
                       in.begin() + static_cast<std::ptrdiff_t>(at + length));
    out.address.resize(size);
    return out;
}

std::optional<Layout> read(const Bytes& in) {
    if (in.size() < kHeader || u16(in, 4) != 1 || (in[2] & 0x78) != 0) { // one question, QUERY
        return std::nullopt;
    }
    Layout out;
    auto& message = out.message;
    message.id = u16(in, 0);
    message.response = (in[2] & 0x80) != 0;
    std::size_t at = kHeader;
    auto name = read_name(in, at);
    if (!name.has_value() || at + 4 > in.size()) {
        return std::nullopt;
    }
    message.name = std::move(*name);
    message.type = u16(in, at);
    at += 4;
    out.question_end = at;

    const std::size_t answers = u16(in, 6);
    const std::size_t before_additional = answers + u16(in, 8);
    const std::size_t records = before_additional + u16(in, 10);
    for (std::size_t i = 0; i < records; ++i) {
        const std::size_t start = at;
        auto owner = read_name(in, at);
        if (!owner.has_value() || at + 10 > in.size()) {
            return std::nullopt;
        }
        const auto type = u16(in, at);
        const auto record_class = u16(in, at + 2);
        const std::size_t length = u16(in, at + 8);
        at += 10;
        if (at + length > in.size()) {
            return std::nullopt;
        }
        if (i < answers) {
            if (std::ranges::find(message.answer_names, *owner) == message.answer_names.end()) {
                message.answer_names.push_back(std::move(*owner));
            }
            if (record_class == kClassIn &&
                ((type == kTypeA && length == 4) || (type == kTypeAaaa && length == 16))) {
                message.addresses.emplace_back(in.begin() + static_cast<std::ptrdiff_t>(at),
                                               in.begin() +
                                                   static_cast<std::ptrdiff_t>(at + length));
            }
        } else if (i >= before_additional && type == kTypeOpt) {
            if (out.opt != 0 || !owner->empty()) { // RFC 6891 6.1.1
                return std::nullopt;
            }
            out.opt = start;
            message.edns = true;
            out.opt_end = at + length;
            out.additional_before_opt = i - before_additional;
            for (std::size_t option = at; option < out.opt_end;) {
                if (option + 4 > out.opt_end || option + 4 + u16(in, option + 2) > out.opt_end) {
                    return std::nullopt;
                }
                const std::size_t size = u16(in, option + 2);
                if (u16(in, option) == kOptionSubnet) {
                    message.subnet = read_subnet(in, option + 4, size);
                    if (!message.subnet.has_value()) { // RFC 7871 7.1.2: FORMERR
                        return std::nullopt;
                    }
                }
                option += 4 + size;
            }
        }
        at += length;
    }
    return out;
}

Bytes option_of(const ClientSubnet& subnet) {
    const std::size_t octets =
        std::min<std::size_t>((subnet.source_prefix + 7U) / 8, subnet.address.size());
    Bytes out;
    put16(out, kOptionSubnet);
    put16(out, 4 + octets);
    put16(out, subnet.family);
    out.push_back(subnet.source_prefix);
    out.push_back(subnet.scope_prefix);
    out.insert(out.end(),
               subnet.address.begin(),
               subnet.address.begin() + static_cast<std::ptrdiff_t>(octets));
    if (octets > 0 && subnet.source_prefix % 8 != 0) { // RFC 7871 6: the rest is 0
        out.back() &= static_cast<std::uint8_t>(0xFF << (8 - subnet.source_prefix % 8));
    }
    return out;
}

// The header and the question of `query` as a response without records.
Bytes empty_response(const Bytes& query, std::size_t question_end) {
    Bytes out(query.begin(), query.begin() + static_cast<std::ptrdiff_t>(question_end));
    out[2] = static_cast<std::uint8_t>(0x80 | (query[2] & 0x01)); // QR, RD as asked
    out[3] = 0x80;                                                // RA
    std::fill(out.begin() + 6, out.begin() + 12, std::uint8_t{0});
    return out;
}

} // namespace

std::optional<DnsMessage> parse(const Bytes& packet) {
    auto got = read(packet);
    return got.has_value() ? std::optional(std::move(got->message)) : std::nullopt;
}

void set_id(Bytes& packet, std::uint16_t id) {
    set16(packet, 0, id);
}

Bytes with_subnet(const Bytes& packet, const std::optional<ClientSubnet>& subnet) {
    const auto got = read(packet);
    if (!got.has_value() || got->message.subnet == subnet) {
        return packet;
    }
    if (got->opt == 0) {
        Bytes out = packet;
        const auto option = option_of(*subnet);
        out.push_back(0); // root
        put16(out, kTypeOpt);
        put16(out, kOurUdpSize);
        out.insert(out.end(), 4, std::uint8_t{0}); // extended RCODE, version, flags
        put16(out, option.size());
        out.insert(out.end(), option.begin(), option.end());
        set16(out, 10, u16(packet, 10) + 1U);
        return out;
    }
    const std::size_t options = got->opt + 11; // root, type, class, TTL, length
    Bytes out(packet.begin(), packet.begin() + static_cast<std::ptrdiff_t>(options));
    for (std::size_t at = options; at < got->opt_end;) {
        const std::size_t end = at + 4 + u16(packet, at + 2);
        if (u16(packet, at) != kOptionSubnet) {
            out.insert(out.end(),
                       packet.begin() + static_cast<std::ptrdiff_t>(at),
                       packet.begin() + static_cast<std::ptrdiff_t>(end));
        }
        at = end;
    }
    if (subnet.has_value()) {
        const auto option = option_of(*subnet);
        out.insert(out.end(), option.begin(), option.end());
    }
    set16(out, options - 2, out.size() - options);
    set16(out, 10, got->additional_before_opt + 1);
    return out;
}

Bytes without_edns(const Bytes& packet) {
    const auto got = read(packet);
    if (!got.has_value() || got->opt == 0) {
        return packet;
    }
    Bytes out(packet.begin(), packet.begin() + static_cast<std::ptrdiff_t>(got->opt));
    set16(out, 10, got->additional_before_opt);
    return out;
}

Bytes answer(const Bytes& query, const std::vector<Bytes>& addresses, std::uint32_t ttl) {
    const auto got = read(query);
    if (!got.has_value()) {
        return {};
    }
    Bytes out = empty_response(query, got->question_end);
    std::size_t count = 0;
    for (const auto& address : addresses) {
        if (address.size() != (got->message.type == kTypeA      ? 4U
                               : got->message.type == kTypeAaaa ? 16U
                                                                : 0U) ||
            address.empty()) {
            continue;
        }
        put16(out, 0xC000 | kHeader); // the name of the question
        put16(out, got->message.type);
        put16(out, kClassIn);
        put16(out, ttl >> 16);
        put16(out, ttl & 0xFFFF);
        put16(out, address.size());
        out.insert(out.end(), address.begin(), address.end());
        ++count;
    }
    set16(out, 6, count);
    return out;
}

Bytes failure(const Bytes& query, std::uint8_t rcode) {
    const auto got = read(query);
    if (!got.has_value()) {
        return {};
    }
    Bytes out = empty_response(query, got->question_end);
    out[3] |= rcode & 0x0F;
    return out;
}

Bytes for_udp(const Bytes& query, const Bytes& response) {
    const auto asked = read(query);
    const std::size_t most = asked.has_value() && asked->opt != 0
                                 ? std::max<std::size_t>(u16(query, asked->opt + 3), kSmallestUdp)
                                 : kSmallestUdp;
    const auto got = read(response);
    if (response.size() <= most || !got.has_value()) {
        return response;
    }
    Bytes out(response.begin(), response.begin() + static_cast<std::ptrdiff_t>(got->question_end));
    out[2] |= 0x02; // TC
    std::fill(out.begin() + 6, out.begin() + 12, std::uint8_t{0});
    return out;
}

} // namespace easdf
