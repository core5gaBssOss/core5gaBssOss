#include "aiot/identity.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace aiot {

namespace {

constexpr std::size_t kLongestFilter = 700; // bits, 31.3

class Reader {
public:
    Reader(const Bytes& octets, std::size_t bits) : octets_(octets), bits_(bits) {}
    explicit Reader(const Bytes& octets) : Reader(octets, octets.size() * 8) {}

    std::size_t at() const { return at_; }
    std::size_t left() const { return bits_ - at_; }
    // At most 16 bits. The caller has looked that they are there.
    std::size_t number(std::size_t bits) {
        std::size_t out = 0;
        for (; bits > 0; --bits) {
            out = out << 1U | static_cast<std::size_t>(bit(at_++));
        }
        return out;
    }
    Bits take(std::size_t bits) {
        Bits out{.octets = Bytes((bits + 7) / 8), .count = bits};
        for (std::size_t i = 0; i < bits; ++i) {
            if (bit(at_++)) {
                out.octets[i / 8] |= static_cast<std::uint8_t>(0x80U >> i % 8);
            }
        }
        return out;
    }
    void skip(std::size_t bits) { at_ += bits; }
    // Whether only padding is left: less than an octet, all zeros.
    bool only_padding() {
        if (left() >= 8) {
            return false;
        }
        while (left() > 0) {
            if (bit(at_++)) {
                return false;
            }
        }
        return true;
    }

private:
    bool bit(std::size_t at) const { return (octets_[at / 8] & (0x80U >> at % 8)) != 0; }

    const Bytes& octets_;
    std::size_t bits_;
    std::size_t at_ = 0;
};

class Writer {
public:
    void number(std::size_t value, std::size_t bits) {
        for (; bits > 0; --bits) {
            bit((value >> (bits - 1) & 1U) != 0);
        }
    }
    void bits(const Bits& from) {
        Reader reader(from.octets, from.count);
        for (std::size_t i = 0; i < from.count; ++i) {
            bit(reader.number(1) != 0);
        }
    }
    Bits take() { return std::move(out_); }

private:
    void bit(bool one) {
        if (out_.count % 8 == 0) {
            out_.octets.push_back(0);
        }
        if (one) {
            out_.octets.back() |= static_cast<std::uint8_t>(0x80U >> out_.count % 8);
        }
        ++out_.count;
    }
    Bits out_;
};

Bits part(const Bytes& octets, std::size_t from, std::size_t bits) {
    Reader reader(octets);
    reader.skip(from);
    return reader.take(bits);
}

// The filter, and how many bits it has.
struct ReadFilter {
    std::vector<FilterElement> elements;
    std::size_t bits = 0;
};
std::expected<ReadFilter, std::string> read_filter(const Bytes& filter) {
    Reader reader(filter);
    if (reader.left() < 4) {
        return std::unexpected("the filtering information is too short");
    }
    ReadFilter out;
    std::array<bool, 4> seen{};
    auto count = reader.number(4);
    if (count == 0) {
        return std::unexpected("the filtering information has no element");
    }
    for (; count > 0; --count) {
        if (reader.left() < 3) {
            return std::unexpected("the filtering information is too short");
        }
        FilterElement one{
            .type = static_cast<std::uint8_t>(reader.number(3)), .offset = 0, .value = {}};
        std::size_t bits = 24; // PLMN ID, Third Party Identifier
        if (one.type > 4) {
            return std::unexpected("a filtering type is reserved");
        }
        if (one.type < 4 && std::exchange(seen.at(one.type), true)) {
            return std::unexpected("two filtering elements for the same part");
        }
        if (one.type == 2) { // NID
            bits = 44;
        } else if (one.type == 0 || one.type == 4) { // ID Type, Identification Information
            const std::size_t width = one.type == 0 ? 3 : 9;
            if (reader.left() < 2 * width) {
                return std::unexpected("the filtering information is too short");
            }
            one.offset = reader.number(width);
            bits = reader.number(width) + 1;
            if (one.offset + bits > (one.type == 0 ? 8U : 496U)) {
                return std::unexpected("a filtering element goes beyond the identifier");
            }
        }
        if (reader.left() < bits) {
            return std::unexpected("the filtering information is too short");
        }
        one.value = reader.take(bits);
        out.elements.push_back(std::move(one));
    }
    out.bits = reader.at();
    if (out.bits > kLongestFilter) {
        return std::unexpected("the filtering information is too long");
    }
    if (!reader.only_padding()) {
        return std::unexpected("something follows the filtering information");
    }
    return out;
}

} // namespace

std::expected<DeviceIdLayout, std::string> parse_device_id(const Bytes& device_id) {
    static constexpr std::array<std::size_t, 6> kInformationBits{32, 64, 96, 128, 256, 496};
    if (device_id.empty()) {
        return std::unexpected("the device identifier is empty");
    }
    const auto type = device_id.front();
    const std::size_t length = type & 0x07U;
    if ((type & 0x10U) != 0 || length >= kInformationBits.size()) {
        return std::unexpected("the ID type of the device identifier is reserved");
    }
    DeviceIdLayout out;
    std::size_t at = 8;
    if ((type & 0x80U) != 0) {
        out.plmn = std::exchange(at, at + 24);
    }
    if ((type & 0x40U) != 0) {
        out.nid = std::exchange(at, at + 44);
    }
    if ((type & 0x20U) != 0) {
        out.third_party = std::exchange(at, at + 24);
    }
    out.information = at;
    out.information_bits = kInformationBits.at(length);
    out.bits = at + out.information_bits;
    if (device_id.size() != (out.bits + 7) / 8) {
        return std::unexpected("the device identifier does not have the length of its type");
    }
    Reader reader(device_id);
    reader.skip(out.bits);
    if (!reader.only_padding()) {
        return std::unexpected("the padding of the device identifier is not zero");
    }
    return out;
}

std::expected<std::vector<FilterElement>, std::string> parse_filter(const Bytes& filter) {
    auto read = read_filter(filter);
    if (!read.has_value()) {
        return std::unexpected(read.error());
    }
    return std::move(read->elements);
}

bool matches(const std::vector<FilterElement>& filter, const Bytes& device_id) {
    const auto layout = parse_device_id(device_id);
    if (!layout.has_value()) {
        return false;
    }
    return std::ranges::all_of(filter, [&](const FilterElement& one) {
        std::optional<std::size_t> start;
        switch (one.type) {
            case 0:
                start = 0;
                break;
            case 1:
                start = layout->plmn;
                break;
            case 2:
                start = layout->nid;
                break;
            case 3:
                start = layout->third_party;
                break;
            default:
                if (one.offset + one.value.count <= layout->information_bits) {
                    start = layout->information;
                }
        }
        return start.has_value() &&
               part(device_id, *start + one.offset, one.value.count) == one.value;
    });
}

Bits encode_identification(const Identification& what) {
    Writer out;
    if (const auto* filter = std::get_if<Filter>(&what)) {
        const auto read = read_filter(filter->information);
        if (!read.has_value()) {
            throw std::invalid_argument(read.error());
        }
        out.number(0, 2);
        out.bits({.octets = filter->information, .count = read->bits});
    } else if (const auto* permanent = std::get_if<PermanentId>(&what)) {
        const auto layout = parse_device_id(permanent->id);
        if (!layout.has_value()) {
            throw std::invalid_argument(layout.error());
        }
        out.number(1, 2);
        out.bits({.octets = permanent->id, .count = layout->bits});
    } else {
        const auto& temporary = std::get<TemporaryId>(what);
        out.number(2, 2);
        out.number(temporary.concealed ? 1 : 0, 2);
        if (!temporary.concealed) {
            out.number(temporary.update_with_command ? 1 : 0, 1);
        }
        out.bits({.octets = {temporary.id.begin(), temporary.id.end()}, .count = 128});
    }
    return out.take();
}

std::expected<Identification, std::string> decode_identification(const Bits& bits) {
    if (bits.count > bits.octets.size() * 8) {
        return std::unexpected("fewer octets than bits");
    }
    Reader reader(bits.octets, bits.count);
    if (reader.left() < 2) {
        return std::unexpected("the identification information is too short");
    }
    switch (reader.number(2)) {
        case 0: {
            Filter filter{.information = reader.take(reader.left()).octets};
            if (const auto read = read_filter(filter.information); !read.has_value()) {
                return std::unexpected(read.error());
            }
            return filter;
        }
        case 1: {
            PermanentId permanent{.id = reader.take(reader.left()).octets};
            if (const auto layout = parse_device_id(permanent.id); !layout.has_value()) {
                return std::unexpected(layout.error());
            }
            return permanent;
        }
        case 2: {
            TemporaryId temporary;
            const auto type = reader.left() < 2 ? 3 : reader.number(2);
            if (type > 1) {
                return std::unexpected("the T-ID type is reserved");
            }
            temporary.concealed = type == 1;
            if (!temporary.concealed && reader.left() > 0) {
                temporary.update_with_command = reader.number(1) != 0;
            }
            if (reader.left() < 128 || reader.left() >= 136) {
                return std::unexpected("the T-ID does not have 128 bits");
            }
            std::ranges::copy(reader.take(128).octets, temporary.id.begin());
            return temporary;
        }
        default:
            return std::unexpected("the type of the identification information is reserved");
    }
}

} // namespace aiot
