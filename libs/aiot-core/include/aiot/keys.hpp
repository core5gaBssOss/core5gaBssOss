#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "aka_crypto/kdf.hpp"

// The keys and temporary identifiers of Ambient IoT, TS 33.369 V19.4.0 Annexes A and B (ADR-0979).

namespace aiot {

using Bytes = std::vector<std::uint8_t>;
using Rand = std::array<std::uint8_t, 16>;
using Res = std::array<std::uint8_t, 8>;
using Kaiotf = std::array<std::uint8_t, 16>;
using TId = std::array<std::uint8_t, 16>;

// A.2: RESAIOT and XRESAIOT. `device_id` is the AIoT Device Permanent Identifier. Throws
// std::invalid_argument for a root key of less than 128 bits, as the next two do.
Res response(const Bytes& root_key,
             const Rand& rand_n,
             const Rand& rand_d,
             std::span<const std::uint8_t> device_id);

// A.3.
Kaiotf session_key(const Bytes& root_key, const Rand& rand_n, const Rand& rand_d);

// B.1: `from` is the AIoT Device Permanent Identifier, or the stored T-ID that this one follows.
TId temporary_id(const Bytes& root_key, std::span<const std::uint8_t> from, const Rand& rand_n);

// A.4.
struct CommandKeys {
    aka_crypto::NasEncKey encryption;
    aka_crypto::NasIntKey integrity;
};
CommandKeys command_keys(const Kaiotf& key);

} // namespace aiot
