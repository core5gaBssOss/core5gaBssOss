#include "aka_crypto/kdf.hpp"
#include "ipsec.hpp"

namespace pcscf {
namespace {

using Bytes = std::vector<std::uint8_t>;

Bytes derive(std::uint8_t fc, const std::string& p0, const Key128& ck, const Key128& ik) {
    Bytes key(ck.begin(), ck.end());
    key.insert(key.end(), ik.begin(), ik.end());
    const auto out = aka_crypto::generic_kdf(key, fc, {Bytes(p0.begin(), p0.end())});
    return {out.begin(), out.end()};
}

Bytes with_salt(const Key128& key, const Bytes& derived, std::uint8_t sa_bits) {
    Bytes out(key.begin(), key.end());
    out.insert(out.end(), derived.end() - 4, derived.end());
    out.back() ^= sa_bits;
    return out;
}

} // namespace

std::optional<EspKeys> esp_keys(const Algorithms& algorithms,
                                const Key128& ck,
                                const Key128& ik,
                                bool to_ue,
                                bool from_server_port) {
    if (!supported(algorithms)) {
        return std::nullopt;
    }
    const auto bits =
        static_cast<std::uint8_t>((to_ue ? 0x01U : 0U) | (from_server_port ? 0x02U : 0U));
    const auto salt_bits = [&](const std::string& name) {
        return name.ends_with("-us") ? bits : std::uint8_t{0};
    };
    EspKeys keys;
    if (algorithms.integrity == "hmac-sha-1-96") {
        keys.integrity.assign(ik.begin(), ik.end());
        keys.integrity.resize(20, 0);
    } else if (algorithms.integrity == "hmac-sha2-256-128") {
        keys.integrity = derive(0x5A, "HMAC-SHA2-256-128", ck, ik);
    } else if (algorithms.integrity.starts_with("aes-gmac")) {
        keys.integrity =
            with_salt(ik, derive(0x58, "AES_GMAC_SALT", ck, ik), salt_bits(algorithms.integrity));
    }
    if (algorithms.encryption == "aes-cbc") {
        keys.encryption.assign(ck.begin(), ck.end());
    } else if (algorithms.encryption.starts_with("aes-gcm")) {
        keys.encryption =
            with_salt(ck, derive(0x59, "AES_GCM_SALT", ck, ik), salt_bits(algorithms.encryption));
    }
    return keys;
}

} // namespace pcscf
