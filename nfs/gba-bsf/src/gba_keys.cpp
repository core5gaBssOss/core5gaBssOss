#include "gba_keys.hpp"

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string_view>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace gba_bsf {
namespace {

constexpr std::string_view kTmpiRealm = "@tmpi.bsf.3gppnetwork.org";
// ( 0x01, 0x00, 0x00, 0x01, 0x00 ), TS 33.220 H.3.
constexpr std::string_view kTmpiProtocol("\x01\x00\x00\x01\x00", 5);
constexpr std::uint8_t kVersion1 = 0x10;

Bytes bytes(std::string_view text) {
    return {text.begin(), text.end()};
}

Key256 derive(const Key256& ks,
              const char* label,
              const aka_crypto::Key128& rand,
              const std::string& impi,
              std::string_view id) {
    return aka_crypto::generic_kdf(
        {ks.begin(), ks.end()},
        0x01,
        {bytes(label), {rand.begin(), rand.end()}, bytes(impi), bytes(id)});
}

} // namespace

Key256 ks_of(const Vector& av) {
    Key256 ks{};
    std::ranges::copy(av.ik, std::ranges::copy(av.ck, ks.begin()).out);
    return ks;
}

Vector for_gba_u(Vector av) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> hash{};
    unsigned int size = 0;
    if (EVP_Digest(av.ik.data(), av.ik.size(), hash.data(), &size, EVP_sha1(), nullptr) != 1) {
        throw std::runtime_error("SHA-1 failed");
    }
    for (std::size_t i = 0; i < 8; ++i) {
        av.autn.at(8 + i) ^= hash.at(i); // AUTN is SQN xor AK, AMF and MAC: 6, 2 and 8 octets
    }
    if (!av.xres.empty()) {
        av.xres.back() ^= 0x01U;
    }
    return av;
}

std::optional<std::string> naf_id(const std::string& fqdn, const std::string& protocol_hex) {
    const auto protocol = aka_crypto::from_hex<5>(protocol_hex);
    if (!protocol.has_value() || fqdn.empty()) {
        return std::nullopt;
    }
    return fqdn + std::string(protocol->begin(), protocol->end());
}

Key256 ks_naf(const Key256& ks,
              const aka_crypto::Key128& rand,
              const std::string& impi,
              const std::string& naf_id) {
    return derive(ks, "gba-me", rand, impi, naf_id);
}

Key256 ks_int_naf(const Key256& ks,
                  const aka_crypto::Key128& rand,
                  const std::string& impi,
                  const std::string& naf_id) {
    return derive(ks, "gba-u", rand, impi, naf_id);
}

std::string tmpi_of(const Key256& ks,
                    const aka_crypto::Key128& rand,
                    const std::string& impi,
                    const std::string& bsf_name) {
    const auto key = derive(ks, "gba-me", rand, impi, bsf_name + std::string(kTmpiProtocol));
    return aka_crypto::eap::base64_encode({key.begin(), key.begin() + 24}) +
           std::string(kTmpiRealm);
}

bool is_tmpi(const std::string& name) {
    return name.ends_with(kTmpiRealm);
}

std::optional<Bytes> push_info(const PushInfo& info, const Vector& av, const std::string& impi) {
    if (info.uicc_app_label.size() > 255 || info.naf_id.size() > 255 || info.p_tid.size() > 255) {
        return std::nullopt;
    }
    const auto ks = ks_of(av);
    // 5.3.2: the 128 least significant bits of the KDF's output.
    const auto protection_key = [&](std::string_view label) {
        const auto key = derive(ks, "gba-me", av.rand, impi, label);
        return Bytes(key.begin() + 16, key.end());
    };
    const auto integrity = protection_key("GPI_integrity");
    const auto cipher = protection_key("GPI_confidentiality");
    const auto iv = protection_key("GPI_IV");

    Bytes out{static_cast<std::uint8_t>(kVersion1 | (info.gba_u ? 1U : 0U))};
    const auto append = [&out](const auto& data) {
        out.insert(out.end(), data.begin(), data.end());
    };
    const auto append_with_length = [&](const std::string& text) {
        out.push_back(static_cast<std::uint8_t>(text.size()));
        append(text);
    };
    append(av.rand);
    append(av.autn);
    append_with_length(info.uicc_app_label);
    append_with_length(info.naf_id);
    const auto encrypted_from = out.size();
    // Seconds since 1900; after the overflow of 2036 the 32 bits begin again (NTP era 1).
    const auto ntp = static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::seconds>(info.key_expiry.time_since_epoch())
            .count() +
        2'208'988'800LL);
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>(ntp >> static_cast<unsigned>(shift)));
    }
    append_with_length(info.p_tid);

    // CTR-AES128 whose counter is only the last 16 bits (5.3.4). OpenSSL counts in all 128, so each
    // block starts anew.
    const std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                              EVP_CIPHER_CTX_free);
    auto counter = iv;
    for (std::size_t at = encrypted_from; at < out.size(); at += 16) {
        const auto size = static_cast<int>(std::min<std::size_t>(16, out.size() - at));
        int written = 0;
        if (ctx == nullptr ||
            EVP_EncryptInit_ex(
                ctx.get(), EVP_aes_128_ctr(), nullptr, cipher.data(), counter.data()) != 1 ||
            EVP_EncryptUpdate(ctx.get(), &out[at], &written, &out[at], size) != 1) {
            throw std::runtime_error("AES failed");
        }
        if (++counter[15] == 0) {
            ++counter[14];
        }
    }

    // 5.3.3: HMAC-SHA256-32 over everything, the field of the MAC being zero.
    out.insert(out.end(), 4, 0);
    std::array<unsigned char, EVP_MAX_MD_SIZE> mac{};
    unsigned int size = 0;
    if (HMAC(EVP_sha256(),
             integrity.data(),
             static_cast<int>(integrity.size()),
             out.data(),
             out.size(),
             mac.data(),
             &size) == nullptr) {
        throw std::runtime_error("HMAC failed");
    }
    std::copy_n(mac.begin(), 4, out.end() - 4);
    return out;
}

} // namespace gba_bsf
