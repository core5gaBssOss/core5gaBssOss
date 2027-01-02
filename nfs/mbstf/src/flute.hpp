#pragma once

// Files over a one-way path: FLUTE version 1 (RFC 3926) as TS 26.517 V19 6.2 uses it, over
// ALC (RFC 3450) and LCT (RFC 3451), without forward error correction (FEC Encoding ID 0, Compact
// No-Code, RFC 3452). Only what is in the UDP payload.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace mbstf::flute {

using Octets = std::vector<std::uint8_t>;

constexpr std::uint32_t kLongestBlock = 1024; // source symbols

struct File {
    std::uint32_t toi = 1; // not 0, which is the file table
    std::string location;  // its URL for the receiver
    std::string type;      // may be empty
    std::string etag;      // may be empty
    std::uint64_t length = 0;
};

// The file table (FDT Instance) of TS 26.346 L.6. `expires`: seconds since 1970.
std::string file_table(const std::vector<File>& files,
                       std::int64_t expires,
                       std::uint16_t symbol_length,
                       bool complete);

// How an object is cut, RFC 3926 5.1.2.3.
struct Blocks {
    std::uint64_t symbols = 0;
    std::uint64_t count = 0;
    std::uint64_t large_count = 0; // the first ones have `large` symbols, the others `small`
    std::uint64_t large = 0;
    std::uint64_t small = 0;
};
Blocks blocks_of(std::uint64_t length, std::uint16_t symbol_length, std::uint32_t longest_block);

// The packets of one object, one symbol in each, in order.
class Packets {
public:
    // `content` has to outlive this.
    Packets(std::uint32_t tsi,
            std::uint32_t toi,
            std::span<const std::uint8_t> content,
            std::uint16_t symbol_length);
    // Of a file table: TOI 0 with the headers EXT_FDT and EXT_FTI.
    static Packets of_table(std::uint32_t tsi,
                            std::uint32_t instance,
                            std::span<const std::uint8_t> table,
                            std::uint16_t symbol_length);

    bool done() const { return symbol_ >= blocks_.symbols; }
    Octets next();

private:
    std::uint32_t tsi_;
    std::uint32_t toi_;
    std::span<const std::uint8_t> content_;
    std::uint16_t symbol_length_;
    Octets extensions_;
    Blocks blocks_;
    std::uint64_t symbol_ = 0; // the next one, in the object
};

} // namespace mbstf::flute
