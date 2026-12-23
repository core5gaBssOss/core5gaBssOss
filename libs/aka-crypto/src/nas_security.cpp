#include "aka_crypto/nas_security.hpp"

#include <openssl/evp.h>
#include <openssl/params.h>

#include <array>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>

#include "aka_crypto/snow3g.hpp"

namespace aka_crypto {

namespace {

// TS 33.401 Annex B.1.3 (128-EEA2) IV / Annex B.2.3 (128-EIA2) M-prefix share the same first-5-byte
// packing: COUNT(32 bits, big-endian) then one byte of BEARER(5 bits, high) | DIRECTION(1 bit) |
// 00(2 bits spare). The two formats differ only in total padding length after that shared prefix
// (EEA2's IV pads to a full 16-byte block; EIA2's M-prefix is exactly 8 bytes before the message),
// so this helper produces just the shared 5-byte prefix and callers zero-pad the rest themselves.
std::array<uint8_t, 5>
count_bearer_direction_prefix(uint32_t count, uint8_t bearer, uint8_t direction) {
    std::array<uint8_t, 5> out{};
    out[0] = static_cast<uint8_t>((count >> 24) & 0xff);
    out[1] = static_cast<uint8_t>((count >> 16) & 0xff);
    out[2] = static_cast<uint8_t>((count >> 8) & 0xff);
    out[3] = static_cast<uint8_t>(count & 0xff);
    out[4] = static_cast<uint8_t>(((bearer & 0x1F) << 3) | ((direction & 0x1) << 2));
    return out;
}

} // namespace

std::vector<uint8_t> nea2_apply(const NasEncKey& key,
                                uint32_t count,
                                uint8_t bearer,
                                uint8_t direction,
                                const std::vector<uint8_t>& data) {
    std::array<uint8_t, 16> iv{}; // remaining 11 bytes stay zero, per Annex B.1.3
    const auto prefix = count_bearer_direction_prefix(count, bearer, direction);
    std::copy(prefix.begin(), prefix.end(), iv.begin());

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (ctx == nullptr) {
        throw std::runtime_error("EVP_CIPHER_CTX_new failed");
    }
    std::vector<uint8_t> out(data.size());
    int out_len = 0;
    int final_len = 0;
    bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_128_ctr(), nullptr, key.data(), iv.data()) == 1;
    ok = ok && (data.empty() ||
                EVP_EncryptUpdate(
                    ctx, out.data(), &out_len, data.data(), static_cast<int>(data.size())) == 1);
    ok = ok && (EVP_EncryptFinal_ex(ctx, out.data() + out_len, &final_len) == 1);
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) {
        throw std::runtime_error("128-NEA2 (AES-128-CTR) apply failed");
    }
    return out;
}

uint32_t nia2_mac(const NasIntKey& key,
                  uint32_t count,
                  uint8_t bearer,
                  uint8_t direction,
                  const std::vector<uint8_t>& message) {
    std::vector<uint8_t> input;
    const auto prefix = count_bearer_direction_prefix(count, bearer, direction);
    input.insert(input.end(), prefix.begin(), prefix.end());
    input.insert(input.end(), {0x00, 0x00, 0x00}); // pad the 5-byte prefix to 8 bytes, Annex B.2.3
    input.insert(input.end(), message.begin(), message.end());

    EVP_MAC* mac_algo = EVP_MAC_fetch(nullptr, "CMAC", nullptr);
    if (mac_algo == nullptr) {
        throw std::runtime_error("EVP_MAC_fetch(CMAC) failed");
    }
    EVP_MAC_CTX* ctx = EVP_MAC_CTX_new(mac_algo);
    EVP_MAC_free(mac_algo);
    if (ctx == nullptr) {
        throw std::runtime_error("EVP_MAC_CTX_new failed");
    }

    const OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string("cipher", const_cast<char*>("AES-128-CBC"), 0),
        OSSL_PARAM_construct_end(),
    };

    std::array<uint8_t, 16> full_mac{};
    size_t out_len = 0;
    bool ok = EVP_MAC_init(ctx, key.data(), key.size(), params) == 1;
    ok = ok && (EVP_MAC_update(ctx, input.data(), input.size()) == 1);
    ok = ok && (EVP_MAC_final(ctx, full_mac.data(), &out_len, full_mac.size()) == 1);
    EVP_MAC_CTX_free(ctx);
    if (!ok || out_len != full_mac.size()) {
        throw std::runtime_error("128-NIA2 (AES-128-CMAC) compute failed");
    }

    return (static_cast<uint32_t>(full_mac[0]) << 24) | (static_cast<uint32_t>(full_mac[1]) << 16) |
           (static_cast<uint32_t>(full_mac[2]) << 8) | static_cast<uint32_t>(full_mac[3]);
}

namespace {

// K3 is the key's first word, K0 its last (TS 35.215 clauses 3.4 and 4.4).
Snow3g::Words snow3g_key(std::span<const uint8_t, 16> key) {
    Snow3g::Words k{};
    for (std::size_t i = 0; i < key.size(); ++i) {
        auto& word = k[3 - i / 4];
        word = (word << 8) | key[i];
    }
    return k;
}

// Multiplication in GF(2^64) modulo x^64 + x^4 + x^3 + x + 1, without secret-dependent branches.
uint64_t gf64_mul(uint64_t v, uint64_t p) {
    uint64_t out = 0;
    for (int i = 0; i < 64; ++i) {
        out ^= v & (0 - (p & 1));
        p >>= 1;
        v = (v << 1) ^ (0x1b & (0 - (v >> 63)));
    }
    return out;
}

} // namespace

std::vector<uint8_t> nea1_apply(const NasEncKey& key,
                                uint32_t count,
                                uint8_t bearer,
                                uint8_t direction,
                                const std::vector<uint8_t>& data) {
    const uint32_t bearer_direction = (static_cast<uint32_t>(bearer & 0x1F) << 27) |
                                      (static_cast<uint32_t>(direction & 0x1) << 26);
    Snow3g cipher(snow3g_key(key), {bearer_direction, count, bearer_direction, count});
    std::vector<uint8_t> out(data);
    uint32_t z = 0;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (i % 4 == 0) {
            z = cipher.next();
        }
        out[i] ^= static_cast<uint8_t>(z >> (24 - 8 * (i % 4)));
    }
    return out;
}

uint32_t nia1_mac_bits(const NasIntKey& key,
                       uint32_t count,
                       uint8_t bearer,
                       uint8_t direction,
                       const std::vector<uint8_t>& message,
                       uint64_t length_bits) {
    if (length_bits > static_cast<uint64_t>(message.size()) * 8) {
        throw std::invalid_argument("128-NIA1: length exceeds the message");
    }
    const uint32_t fresh = static_cast<uint32_t>(bearer & 0x1F) << 27;
    const uint32_t dir = direction & 0x1;
    Snow3g cipher(snow3g_key(key), {fresh ^ (dir << 15), count ^ (dir << 31), fresh, count});
    const auto next64 = [&cipher] {
        const uint64_t high = cipher.next();
        return (high << 32) | cipher.next();
    };
    const uint64_t p = next64();
    const uint64_t q = next64();
    const uint32_t otp = cipher.next();

    uint64_t eval = 0;
    for (uint64_t bit = 0; bit < length_bits; bit += 64) {
        uint64_t block = 0;
        for (std::size_t i = 0; i < 8; ++i) {
            const std::size_t at = static_cast<std::size_t>(bit / 8) + i;
            block = (block << 8) | (at < message.size() ? message[at] : 0);
        }
        if (const uint64_t left = length_bits - bit; left < 64) {
            block &= ~uint64_t{0} << (64 - left); // the last block is padded with zero bits
        }
        eval = gf64_mul(eval ^ block, p);
    }
    eval = gf64_mul(eval ^ length_bits, q);
    return static_cast<uint32_t>(eval >> 32) ^ otp;
}

uint32_t nia1_mac(const NasIntKey& key,
                  uint32_t count,
                  uint8_t bearer,
                  uint8_t direction,
                  const std::vector<uint8_t>& message) {
    return nia1_mac_bits(
        key, count, bearer, direction, message, static_cast<uint64_t>(message.size()) * 8);
}

std::vector<uint8_t> nas_cipher(const NasEncKey& key,
                                uint32_t count,
                                uint8_t bearer,
                                uint8_t direction,
                                const std::vector<uint8_t>& data) {
    switch (key.algorithm) {
        case kNea0AlgorithmIdentity:
            return data;
        case kNea1AlgorithmIdentity:
            return nea1_apply(key, count, bearer, direction, data);
        case kNea2AlgorithmIdentity:
            return nea2_apply(key, count, bearer, direction, data);
        default:
            throw std::invalid_argument("NAS ciphering algorithm " + std::to_string(key.algorithm) +
                                        " is not implemented");
    }
}

uint32_t nas_mac(const NasIntKey& key,
                 uint32_t count,
                 uint8_t bearer,
                 uint8_t direction,
                 const std::vector<uint8_t>& message) {
    switch (key.algorithm) {
        case kNia1AlgorithmIdentity:
            return nia1_mac(key, count, bearer, direction, message);
        case kNia2AlgorithmIdentity:
            return nia2_mac(key, count, bearer, direction, message);
        default:
            throw std::invalid_argument("NAS integrity algorithm " + std::to_string(key.algorithm) +
                                        " is not implemented");
    }
}

} // namespace aka_crypto
