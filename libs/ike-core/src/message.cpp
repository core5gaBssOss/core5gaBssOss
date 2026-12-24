#include "ike_core/message.hpp"

#include <algorithm>

namespace ike {

void put16(Bytes& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v));
}
void put32(Bytes& out, std::uint32_t v) {
    put16(out, static_cast<std::uint16_t>(v >> 16));
    put16(out, static_cast<std::uint16_t>(v));
}
void put64(Bytes& out, std::uint64_t v) {
    put32(out, static_cast<std::uint32_t>(v >> 32));
    put32(out, static_cast<std::uint32_t>(v));
}
std::uint16_t get16(View data, std::size_t at) {
    return static_cast<std::uint16_t>(data[at] << 8 | data[at + 1]);
}
std::uint32_t get32(View data, std::size_t at) {
    return static_cast<std::uint32_t>(get16(data, at)) << 16 | get16(data, at + 2);
}
std::uint64_t get64(View data, std::size_t at) {
    return static_cast<std::uint64_t>(get32(data, at)) << 32 | get32(data, at + 4);
}

namespace {
void append(Bytes& out, View data) {
    out.insert(out.end(), data.begin(), data.end());
}
Bytes copy(View data) {
    return {data.begin(), data.end()};
}
} // namespace

const Payload* find(const std::vector<Payload>& payloads, std::uint8_t type) {
    const auto it = std::ranges::find(payloads, type, &Payload::type);
    return it == payloads.end() ? nullptr : &*it;
}

const Payload* Message::find(std::uint8_t type) const {
    return ike::find(payloads, type);
}

std::optional<std::vector<Payload>> parse_payloads(std::uint8_t first, View data) {
    std::vector<Payload> out;
    std::uint8_t type = first;
    while (type != kNone) {
        if (data.size() < 4 || out.size() >= 64) {
            return std::nullopt;
        }
        const std::size_t length = get16(data, 2);
        if (length < 4 || length > data.size()) {
            return std::nullopt;
        }
        out.push_back({.type = type,
                       .body = copy(data.subspan(4, length - 4)),
                       .critical = (data[1] & 0x80) != 0});
        if (type == kEncrypted) {
            // 3.14: it is the last payload; its Next Payload field names the first one inside.
            return length == data.size() ? std::optional(std::move(out)) : std::nullopt;
        }
        type = data[0];
        data = data.subspan(length);
    }
    return data.empty() ? std::optional(std::move(out)) : std::nullopt;
}

Parse parse(View datagram, Message& out) {
    if (datagram.size() < kHeaderSize || get32(datagram, 24) != datagram.size()) {
        return Parse::Malformed;
    }
    if (datagram[17] >> 4 != 2) {
        return Parse::OtherVersion;
    }
    out.header = {.spi_i = get64(datagram, 0),
                  .spi_r = get64(datagram, 8),
                  .next = datagram[16],
                  .exchange = datagram[18],
                  .flags = datagram[19],
                  .id = get32(datagram, 20)};
    auto payloads = parse_payloads(out.header.next, datagram.subspan(kHeaderSize));
    if (!payloads) {
        return Parse::Malformed;
    }
    out.payloads = std::move(*payloads);
    out.inner = 0;
    if (!out.payloads.empty() && out.payloads.back().type == kEncrypted) {
        out.inner = datagram[datagram.size() - out.payloads.back().body.size() - 4];
    }
    return Parse::Ok;
}

Bytes encode_payloads(const std::vector<Payload>& payloads) {
    Bytes out;
    for (std::size_t i = 0; i < payloads.size(); ++i) {
        out.push_back(i + 1 < payloads.size() ? payloads[i + 1].type : std::uint8_t{kNone});
        out.push_back(payloads[i].critical ? 0x80 : 0);
        put16(out, static_cast<std::uint16_t>(payloads[i].body.size() + 4));
        append(out, payloads[i].body);
    }
    return out;
}

Bytes encode_header(const Header& header, std::size_t body_size) {
    Bytes out;
    out.reserve(kHeaderSize + body_size);
    put64(out, header.spi_i);
    put64(out, header.spi_r);
    out.push_back(header.next);
    out.push_back(0x20); // version 2.0
    out.push_back(header.exchange);
    out.push_back(header.flags);
    put32(out, header.id);
    put32(out, static_cast<std::uint32_t>(kHeaderSize + body_size));
    return out;
}

Bytes encode(Header header, const std::vector<Payload>& payloads) {
    header.next = payloads.empty() ? std::uint8_t{kNone} : payloads.front().type;
    const auto body = encode_payloads(payloads);
    auto out = encode_header(header, body.size());
    append(out, body);
    return out;
}

Payload sa(const std::vector<Proposal>& proposals) {
    Payload out{.type = kSa, .body = {}};
    for (std::size_t p = 0; p < proposals.size(); ++p) {
        const auto& proposal = proposals[p];
        Bytes transforms;
        for (std::size_t t = 0; t < proposal.transforms.size(); ++t) {
            const auto& transform = proposal.transforms[t];
            transforms.push_back(t + 1 < proposal.transforms.size() ? 3 : 0);
            transforms.push_back(0);
            put16(transforms, transform.key_bits ? 12 : 8);
            transforms.push_back(transform.type);
            transforms.push_back(0);
            put16(transforms, transform.id);
            if (transform.key_bits) { // 3.3.5: attribute 14, TV format
                put16(transforms, 0x8000 | 14);
                put16(transforms, *transform.key_bits);
            }
        }
        out.body.push_back(p + 1 < proposals.size() ? 2 : 0);
        out.body.push_back(0);
        put16(out.body, static_cast<std::uint16_t>(8 + proposal.spi.size() + transforms.size()));
        out.body.push_back(proposal.number);
        out.body.push_back(proposal.protocol);
        out.body.push_back(static_cast<std::uint8_t>(proposal.spi.size()));
        out.body.push_back(static_cast<std::uint8_t>(proposal.transforms.size()));
        append(out.body, proposal.spi);
        append(out.body, transforms);
    }
    return out;
}

std::optional<std::vector<Proposal>> parse_sa(View body) {
    std::vector<Proposal> out;
    while (!body.empty()) {
        if (body.size() < 8) {
            return std::nullopt;
        }
        const std::size_t length = get16(body, 2), spi_size = body[6];
        if (length < 8 + spi_size || length > body.size()) {
            return std::nullopt;
        }
        Proposal proposal{.number = body[4],
                          .protocol = body[5],
                          .spi = copy(body.subspan(8, spi_size)),
                          .transforms = {}};
        View rest = body.subspan(8 + spi_size, length - 8 - spi_size);
        const std::size_t count = body[7];
        while (!rest.empty()) {
            if (rest.size() < 8) {
                return std::nullopt;
            }
            const std::size_t size = get16(rest, 2);
            if (size < 8 || size > rest.size()) {
                return std::nullopt;
            }
            Transform transform{.type = rest[4], .id = get16(rest, 6), .key_bits = {}};
            View attributes = rest.subspan(8, size - 8);
            while (!attributes.empty()) {
                if (attributes.size() < 4) {
                    return std::nullopt;
                }
                const std::uint16_t type = get16(attributes, 0);
                std::size_t used = 4;
                if (!(type & 0x8000)) {
                    used += get16(attributes, 2);
                } else if ((type & 0x7FFF) == 14) {
                    transform.key_bits = get16(attributes, 2);
                }
                if (used > attributes.size()) {
                    return std::nullopt;
                }
                attributes = attributes.subspan(used);
            }
            proposal.transforms.push_back(transform);
            rest = rest.subspan(size);
        }
        if (proposal.transforms.size() != count) {
            return std::nullopt;
        }
        out.push_back(std::move(proposal));
        body = body.subspan(length);
    }
    return out.empty() ? std::nullopt : std::optional(std::move(out));
}

Payload ke(std::uint16_t group, View value) {
    Payload out{.type = kKe, .body = {}};
    put16(out.body, group);
    put16(out.body, 0);
    append(out.body, value);
    return out;
}
std::optional<std::pair<std::uint16_t, Bytes>> parse_ke(View body) {
    if (body.size() <= 4) {
        return std::nullopt;
    }
    return std::pair{get16(body, 0), copy(body.subspan(4))};
}

Payload notify(std::uint16_t type, View data, std::uint8_t protocol, View spi) {
    Payload out{.type = kNotify, .body = {protocol, static_cast<std::uint8_t>(spi.size())}};
    put16(out.body, type);
    append(out.body, spi);
    append(out.body, data);
    return out;
}
std::optional<Notify> parse_notify(View body) {
    if (body.size() < 4 || body.size() < 4U + body[1]) {
        return std::nullopt;
    }
    return Notify{.protocol = body[0],
                  .spi = copy(body.subspan(4, body[1])),
                  .type = get16(body, 2),
                  .data = copy(body.subspan(4U + body[1]))};
}
std::optional<Notify> find_notify(const std::vector<Payload>& payloads, std::uint16_t type) {
    for (const auto& payload : payloads) {
        if (payload.type == kNotify) {
            if (auto n = parse_notify(payload.body); n && n->type == type) {
                return n;
            }
        }
    }
    return std::nullopt;
}
std::optional<std::uint16_t> error_in(const std::vector<Payload>& payloads) {
    for (const auto& payload : payloads) {
        if (payload.type == kNotify) {
            if (const auto n = parse_notify(payload.body); n && n->type < 16384) {
                return n->type;
            }
        }
    }
    return std::nullopt;
}

Bytes id_body(std::uint8_t type, std::string_view value) {
    Bytes out{type, 0, 0, 0};
    out.insert(out.end(), value.begin(), value.end());
    return out;
}

Payload auth(std::uint8_t method, View data) {
    Payload out{.type = kAuth, .body = {method, 0, 0, 0}};
    append(out.body, data);
    return out;
}
std::optional<std::pair<std::uint8_t, Bytes>> parse_auth(View body) {
    if (body.size() <= 4) {
        return std::nullopt;
    }
    return std::pair{body[0], copy(body.subspan(4))};
}

const Bytes* Config::find(std::uint16_t attribute) const {
    for (const auto& [type, value] : attributes) {
        if (type == attribute) {
            return &value;
        }
    }
    return nullptr;
}
Payload config(const Config& value) {
    Payload out{.type = kConfig, .body = {value.type, 0, 0, 0}};
    for (const auto& [type, data] : value.attributes) {
        put16(out.body, type);
        put16(out.body, static_cast<std::uint16_t>(data.size()));
        append(out.body, data);
    }
    return out;
}
std::optional<Config> parse_config(View body) {
    if (body.size() < 4) {
        return std::nullopt;
    }
    Config out{.type = body[0], .attributes = {}};
    body = body.subspan(4);
    while (!body.empty()) {
        if (body.size() < 4 || body.size() < 4U + get16(body, 2)) {
            return std::nullopt;
        }
        const std::size_t size = get16(body, 2);
        out.attributes.emplace_back(static_cast<std::uint16_t>(get16(body, 0) & 0x7FFF),
                                    copy(body.subspan(4, size)));
        body = body.subspan(4 + size);
    }
    return out;
}

Payload traffic_selectors(std::uint8_t type, const std::vector<TrafficSelector>& selectors) {
    Payload out{.type = type, .body = {static_cast<std::uint8_t>(selectors.size()), 0, 0, 0}};
    for (const auto& ts : selectors) {
        out.body.push_back(7); // TS_IPV4_ADDR_RANGE
        out.body.push_back(ts.protocol);
        put16(out.body, 16);
        put16(out.body, ts.port_from);
        put16(out.body, ts.port_to);
        put32(out.body, ts.from);
        put32(out.body, ts.to);
    }
    return out;
}
std::optional<std::vector<TrafficSelector>> parse_traffic_selectors(View body) {
    if (body.size() < 4) {
        return std::nullopt;
    }
    const std::size_t count = body[0];
    body = body.subspan(4);
    std::vector<TrafficSelector> out;
    for (std::size_t i = 0; i < count; ++i) {
        if (body.size() < 8 || get16(body, 2) < 8 || get16(body, 2) > body.size()) {
            return std::nullopt;
        }
        const std::size_t size = get16(body, 2);
        if (body[0] == 7) {
            if (size != 16) {
                return std::nullopt;
            }
            out.push_back({.protocol = body[1],
                           .port_from = get16(body, 4),
                           .port_to = get16(body, 6),
                           .from = get32(body, 8),
                           .to = get32(body, 12)});
        }
        body = body.subspan(size);
    }
    return body.empty() ? std::optional(std::move(out)) : std::nullopt;
}

Payload delete_ike() {
    return {.type = kDelete, .body = {kProtocolIke, 0, 0, 0}};
}
Payload delete_esp(const std::vector<std::uint32_t>& spis) {
    Payload out{.type = kDelete, .body = {kProtocolEsp, 4}};
    put16(out.body, static_cast<std::uint16_t>(spis.size()));
    for (const auto spi : spis) {
        put32(out.body, spi);
    }
    return out;
}
std::optional<Delete> parse_delete(View body) {
    if (body.size() < 4 || body.size() != 4U + std::size_t{body[1]} * get16(body, 2)) {
        return std::nullopt;
    }
    Delete out{.protocol = body[0], .spis = {}};
    if (out.protocol == kProtocolEsp) {
        if (body[1] != 4) {
            return std::nullopt;
        }
        for (std::size_t at = 4; at < body.size(); at += 4) {
            out.spis.push_back(get32(body, at));
        }
    }
    return out;
}

} // namespace ike
