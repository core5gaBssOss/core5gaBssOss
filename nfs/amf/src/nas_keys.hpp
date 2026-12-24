// AMF -- the NAS keys of a UE for the NAS connection of one access (ADR-0884).
#pragma once

#include "access.hpp"
#include "aka_crypto/kdf.hpp"
#include "nas_algorithm_selection.hpp"

namespace amf {

inline aka_crypto::NasIntKey
nas_int_key(const aka_crypto::Kamf& kamf, const NasAlgorithms& algorithms, Access access) {
    auto key = aka_crypto::derive_knas_int(kamf, algorithms.integrity);
    key.nas_connection = static_cast<std::uint8_t>(access);
    return key;
}

inline aka_crypto::NasEncKey
nas_enc_key(const aka_crypto::Kamf& kamf, const NasAlgorithms& algorithms, Access access) {
    auto key = aka_crypto::derive_knas_enc(kamf, algorithms.ciphering);
    key.nas_connection = static_cast<std::uint8_t>(access);
    return key;
}

} // namespace amf
