#pragma once

// The MM Context of type "EPS Security Context, Quadruplets and Quintuplets", TS 29.274
// V19.6.0 8.38, figure 8.38-5.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "message.hpp"

namespace gtpv2c {

enum class SecurityContextType : std::uint8_t { NotReported = 0, Native = 1, Mapped = 2 };

struct NextHop {
    std::array<std::uint8_t, 32> nh{};
    std::uint8_t ncc = 0; // 3 bits
    bool operator==(const NextHop&) const = default;
};

struct EpsMmContext {
    std::uint8_t ksi = 7;             // the value of the eKSI, 3 bits
    std::uint8_t integrity = 0;       // EIA identity
    std::uint8_t ciphering = 0;       // EEA identity
    std::uint32_t downlink_count = 0; // for the next message; 24 bits
    std::uint32_t uplink_count = 0;   // the largest one that was verified; 24 bits
    std::array<std::uint8_t, 32> kasme{};
    std::optional<NextHop> next_hop;
    Bytes ue_network_capability;     // TS 24.301 9.9.3.34, from octet 3 on
    Bytes ue_nr_security_capability; // TS 24.501 9.11.3.54, from octet 3 on
    std::string mei;                 // IMEI or IMEISV digits; empty: none
    bool nr_in_5gs_not_allowed = false;
    SecurityContextType type = SecurityContextType::NotReported;
    bool operator==(const EpsMmContext&) const = default;
};

Bytes encode_mm_context(const EpsMmContext& context);
// Authentication vectors in it are skipped: an AMF discards them. An older peer may end the element
// after the access restrictions or any later field; what is absent then stays at its default.
std::optional<EpsMmContext> decode_mm_context(const Bytes& value);

} // namespace gtpv2c
