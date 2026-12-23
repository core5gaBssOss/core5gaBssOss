#pragma once

#include <array>
#include <cstdint>

// SNOW 3G, the word-oriented stream cipher under 128-NEA1/128-NIA1 (TS 33.501 Annex D.2.1.2 and
// D.3.1.2, TS 33.401 Annex B.1.2 and B.2.2, TS 35.216). ADR-0864.
//
// The cipher's structure and its two S-boxes follow free5GC's Go implementation
// (github.com/free5gc/nas, internal/algo/snow3g/snow3g.go at commit
// ff5ea67383b7b5841247aab712889890b4c67d55, Apache-2.0; see NOTICE), rewritten in C++ with tables
// computed at compile time. The correctness evidence is the published test data in
// tests/conformance/test_snow3g.cpp, not that origin.
//
// Table look-ups are indexed by secret state, so, like every table-based SNOW 3G, this is not
// hardened against an attacker who can measure this process's cache timing.
namespace aka_crypto {

class Snow3g {
public:
    using Words = std::array<std::uint32_t, 4>;

    // k and iv as K0..K3 and IV0..IV3 of TS 35.216 (K3 holds the key's first four octets).
    Snow3g(const Words& k, const Words& iv);

    // The next 32-bit keystream word z1, z2, ...
    std::uint32_t next();

private:
    std::uint32_t clock_fsm();
    void clock_lfsr(std::uint32_t input);

    std::array<std::uint32_t, 16> lfsr_{};
    std::array<std::uint32_t, 3> fsm_{};
};

} // namespace aka_crypto
