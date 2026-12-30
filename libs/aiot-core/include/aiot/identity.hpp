#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <variant>

#include "aiot/keys.hpp"

// The identifiers of Ambient IoT, TS 23.003 V19.8.0 clause 31 (ADR-0979). They are strings of bits;
// here they are octets with the bits left aligned and padded with zeros at the end (31.2, 31.3).

namespace aiot {

// Bits, left aligned in `octets`; the rest of the last octet is zero.
struct Bits {
    Bytes octets;
    std::size_t count = 0;

    bool operator==(const Bits&) const = default;
};

// Where the parts of an AIoT Device Permanent Identifier are (31.2), in bits from its start.
struct DeviceIdLayout {
    std::optional<std::size_t> plmn;        // 24 bits
    std::optional<std::size_t> nid;         // 44 bits
    std::optional<std::size_t> third_party; // 24 bits
    std::size_t information = 0;
    std::size_t information_bits = 0;
    std::size_t bits = 0; // of the whole
};
// Or what is wrong with it: a reserved type or length, or not as many octets as its type says.
std::expected<DeviceIdLayout, std::string> parse_device_id(const Bytes& device_id);

// The Filtering Information (31.3). Or what is wrong with it.
struct FilterElement {
    std::uint8_t type = 0;  // Filtering Type
    std::size_t offset = 0; // within that part of the identifier
    Bits value;
};
std::expected<std::vector<FilterElement>, std::string> parse_filter(const Bytes& filter);

// Whether the identifier has all that the filter asks for (TS 24.369 5.2.3). False for an
// identifier that is none.
bool matches(const std::vector<FilterElement>& filter, const Bytes& device_id);

// AIoT Device Temporary Identifier Information (31.6).
struct TemporaryId {
    bool concealed = true;            // otherwise the stored type
    bool update_with_command = false; // of the stored type only
    TId id{};

    bool operator==(const TemporaryId&) const = default;
};

struct Filter {
    Bytes information;
    bool operator==(const Filter&) const = default;
};
struct PermanentId {
    Bytes id;
    bool operator==(const PermanentId&) const = default;
};

// AIoT Identification Information (31.7): what is paged. The content must be valid
// (std::invalid_argument).
using Identification = std::variant<Filter, PermanentId, TemporaryId>;
Bits encode_identification(const Identification& what);
std::expected<Identification, std::string> decode_identification(const Bits& bits);

} // namespace aiot
