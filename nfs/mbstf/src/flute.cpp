#include "flute.hpp"

#include <algorithm>
#include <stdexcept>

namespace mbstf::flute {

namespace {
constexpr std::uint64_t kNtp = 2208988800ULL; // 1900 to 1970
constexpr std::uint8_t kExtFdt = 192;
constexpr std::uint8_t kExtFti = 64;
constexpr std::uint64_t kMostBlocks = 65536; // the source block number has 16 bits

void put(Octets& out, std::uint64_t value, int octets) {
    for (int i = octets - 1; i >= 0; --i) {
        out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
}

std::string escaped(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20) { // XML 1.0 has no others here
                    out += c;
                }
        }
    }
    return out;
}
std::string attribute(const std::string& name, const std::string& value) {
    return " " + name + "=\"" + escaped(value) + "\"";
}
} // namespace

std::string file_table(const std::vector<File>& files,
                       std::int64_t expires,
                       std::uint16_t symbol_length,
                       bool complete) {
    // RFC 3926 3.4.2: "the first 32 bits of NTP", so it wraps in 2036.
    const auto ntp = static_cast<std::uint32_t>(static_cast<std::uint64_t>(expires) + kNtp);
    std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                      "<FDT-Instance xmlns=\"urn:3GPP:metadata:2022:FLUTE:FDT\"" +
                      attribute("Expires", std::to_string(ntp));
    if (complete) {
        out += attribute("Complete", "true");
    }
    out += attribute("FEC-OTI-FEC-Encoding-ID", "0") +
           attribute("FEC-OTI-Maximum-Source-Block-Length", std::to_string(kLongestBlock)) +
           attribute("FEC-OTI-Encoding-Symbol-Length", std::to_string(symbol_length)) + ">\n";
    for (const auto& file : files) {
        out += "<File" + attribute("TOI", std::to_string(file.toi)) +
               attribute("Content-Location", file.location) +
               attribute("Content-Length", std::to_string(file.length));
        if (!file.type.empty()) {
            out += attribute("Content-Type", file.type);
        }
        if (!file.etag.empty()) {
            out += attribute("File-ETag", file.etag);
        }
        out += "/>\n";
    }
    return out + "<schemaVersion>3</schemaVersion>\n</FDT-Instance>\n";
}

Blocks blocks_of(std::uint64_t length, std::uint16_t symbol_length, std::uint32_t longest_block) {
    Blocks out;
    if (length == 0) { // one empty packet tells that the file is empty
        return {.symbols = 1, .count = 1, .large_count = 0, .large = 1, .small = 1};
    }
    out.symbols = (length + symbol_length - 1) / symbol_length;
    out.count = (out.symbols + longest_block - 1) / longest_block;
    out.small = out.symbols / out.count;
    out.large_count = out.symbols % out.count;
    out.large = out.large_count == 0 ? out.small : out.small + 1;
    return out;
}

Packets::Packets(std::uint32_t tsi,
                 std::uint32_t toi,
                 std::span<const std::uint8_t> content,
                 std::uint16_t symbol_length)
    : tsi_(tsi), toi_(toi), content_(content), symbol_length_(symbol_length),
      blocks_(blocks_of(content.size(), symbol_length, kLongestBlock)) {
    if (blocks_.count > kMostBlocks) {
        throw std::length_error("the file is too large for FLUTE");
    }
}

Packets Packets::of_table(std::uint32_t tsi,
                          std::uint32_t instance,
                          std::span<const std::uint8_t> table,
                          std::uint16_t symbol_length) {
    Packets out(tsi, 0, table, symbol_length);
    // 3.4.1: type, version 1, number of the instance.
    put(out.extensions_, kExtFdt, 1);
    put(out.extensions_, (1U << 20U) | (instance & 0xFFFFFU), 3);
    // 5.1.1 and 5.1.2.1.
    put(out.extensions_, kExtFti, 1);
    put(out.extensions_, 4, 1); // words
    put(out.extensions_, table.size(), 6);
    put(out.extensions_, 0, 2); // FEC Instance ID
    put(out.extensions_, symbol_length, 2);
    put(out.extensions_, kLongestBlock, 4);
    return out;
}

Octets Packets::next() {
    if (done()) {
        return {};
    }
    const auto in_large = blocks_.large_count * blocks_.large;
    std::uint64_t block = 0;
    std::uint64_t in_block = 0;
    if (symbol_ < in_large) {
        block = symbol_ / blocks_.large;
        in_block = symbol_ % blocks_.large;
    } else {
        block = blocks_.large_count + (symbol_ - in_large) / blocks_.small;
        in_block = (symbol_ - in_large) % blocks_.small;
    }
    const auto from = static_cast<std::size_t>(symbol_ * symbol_length_);
    const auto size = std::min<std::size_t>(symbol_length_, content_.size() - from);
    ++symbol_;

    Octets out;
    out.reserve(16 + extensions_.size() + 4 + size);
    // RFC 3451 5.1: version 1; TSI and TOI of 32 bits each; B in the last packet of an object.
    out.push_back(0x10);
    out.push_back(static_cast<std::uint8_t>(0x80U | 0x20U | (toi_ != 0 && done() ? 1U : 0U)));
    out.push_back(static_cast<std::uint8_t>((16 + extensions_.size()) / 4));
    out.push_back(0); // codepoint: the FEC Encoding ID
    put(out, 0, 4);   // no congestion control on a path that the network reserves
    put(out, tsi_, 4);
    put(out, toi_, 4);
    out.insert(out.end(), extensions_.begin(), extensions_.end());
    put(out, block, 2); // the FEC Payload ID of RFC 3452 for FEC Encoding ID 0
    put(out, in_block, 2);
    const auto part = content_.subspan(from, size);
    out.insert(out.end(), part.begin(), part.end());
    return out;
}

} // namespace mbstf::flute
