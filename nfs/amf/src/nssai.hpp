#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace amf::ngap {

// An S-NSSAI as NAS and NGAP carry it (TS 23.003 28.4.2).
struct SNssaiBytes {
    std::uint8_t sst = 0;
    std::optional<std::array<std::uint8_t, 3>> sd;

    friend bool operator==(const SNssaiBytes&, const SNssaiBytes&) = default;
};

} // namespace amf::ngap

namespace amf {

using Nssai = std::vector<ngap::SNssaiBytes>;

// An allowed, requested or rejected NSSAI holds at most 8 S-NSSAIs, a configured NSSAI 16
// (TS 24.501 9.11.3.37 notes 1 to 3, 9.11.3.46 note 0; TS 38.413 9.3.1.31).
inline constexpr std::size_t kMaxAllowedNssai = 8;
inline constexpr std::size_t kMaxConfiguredNssai = 16;

} // namespace amf
