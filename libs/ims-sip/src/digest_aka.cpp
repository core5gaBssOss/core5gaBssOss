#include "ims_sip/digest_aka.hpp"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <vector>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace ims_sip {
namespace {

using Bytes = std::vector<std::uint8_t>;

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_no_case(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) { return lower(x) == lower(y); });
}

const EVP_MD* hash_of(AkaAlgorithm algorithm) {
    return algorithm == AkaAlgorithm::kAkaV1Md5 ? EVP_md5() : EVP_sha256();
}

void append(Bytes& out, std::string_view text) {
    out.insert(out.end(), text.begin(), text.end());
}

// H(data) in lowercase hex.
std::optional<std::string> hex_hash(AkaAlgorithm algorithm, const Bytes& data) {
    Bytes digest(EVP_MAX_MD_SIZE);
    unsigned int length = 0;
    if (EVP_Digest(data.data(), data.size(), digest.data(), &length, hash_of(algorithm), nullptr) !=
        1) {
        return std::nullopt;
    }
    digest.resize(length);
    return aka_crypto::to_hex(digest);
}

// RFC 3310 3.3: the password is RES itself, in binary. RFC 4169 2.1: it is
// base64(PRF(RES || IK || CK, "http-digest-akav2-password")), the PRF being HMAC.
std::optional<Bytes> password(AkaAlgorithm algorithm,
                              std::span<const std::uint8_t> res,
                              const Key128& ik,
                              const Key128& ck) {
    if (algorithm == AkaAlgorithm::kAkaV1Md5 || res.empty()) {
        return Bytes(res.begin(), res.end());
    }
    Bytes key(res.begin(), res.end());
    key.insert(key.end(), ik.begin(), ik.end());
    key.insert(key.end(), ck.begin(), ck.end());
    static constexpr std::string_view kLabel = "http-digest-akav2-password";
    Bytes mac(EVP_MAX_MD_SIZE);
    unsigned int length = 0;
    const auto* done = HMAC(hash_of(algorithm),
                            key.data(),
                            static_cast<int>(key.size()),
                            reinterpret_cast<const unsigned char*>(kLabel.data()),
                            kLabel.size(),
                            mac.data(),
                            &length);
    OPENSSL_cleanse(key.data(), key.size());
    if (done == nullptr) {
        return std::nullopt;
    }
    mac.resize(length);
    const std::string encoded = aka_crypto::eap::base64_encode(mac);
    return Bytes(encoded.begin(), encoded.end());
}

} // namespace

std::optional<AkaAlgorithm> parse_aka_algorithm(std::string_view name) {
    for (const auto algorithm : {AkaAlgorithm::kAkaV1Md5, AkaAlgorithm::kAkaV2Sha256}) {
        if (equal_no_case(name, to_string(algorithm))) {
            return algorithm;
        }
    }
    return std::nullopt;
}

std::string_view to_string(AkaAlgorithm algorithm) {
    return algorithm == AkaAlgorithm::kAkaV1Md5 ? "AKAv1-MD5" : "AKAv2-SHA-256";
}

std::string make_aka_nonce(const Key128& rand, const Key128& autn) {
    Bytes value(rand.begin(), rand.end());
    value.insert(value.end(), autn.begin(), autn.end());
    return aka_crypto::eap::base64_encode(value);
}

std::optional<AkaNonce> parse_aka_nonce(const std::string& nonce) {
    const auto value = aka_crypto::eap::base64_decode(nonce);
    if (!value || value->size() < 32) {
        return std::nullopt;
    }
    AkaNonce out;
    std::copy_n(value->begin(), 16, out.rand.begin());
    std::copy_n(value->begin() + 16, 16, out.autn.begin());
    return out;
}

std::optional<Auts> parse_auts(const std::string& auts) {
    const auto value = aka_crypto::eap::base64_decode(auts);
    Auts out{};
    if (!value || value->size() != out.size()) {
        return std::nullopt;
    }
    std::ranges::copy(*value, out.begin());
    return out;
}

std::string format_auts(const Auts& auts) {
    return aka_crypto::eap::base64_encode(Bytes(auts.begin(), auts.end()));
}

std::optional<std::string> aka_digest_response(AkaAlgorithm algorithm,
                                               std::span<const std::uint8_t> res,
                                               const Key128& ik,
                                               const Key128& ck,
                                               const DigestFields& fields) {
    const bool with_qop = !fields.qop.empty();
    if (with_qop && (!equal_no_case(fields.qop, "auth") || fields.nonce_count.empty() ||
                     fields.cnonce.empty())) {
        return std::nullopt;
    }

    auto secret = password(algorithm, res, ik, ck);
    if (!secret) {
        return std::nullopt;
    }
    Bytes a1;
    append(a1, fields.username + ":" + fields.realm + ":");
    a1.insert(a1.end(), secret->begin(), secret->end());
    const auto ha1 = hex_hash(algorithm, a1);
    OPENSSL_cleanse(a1.data(), a1.size());
    OPENSSL_cleanse(secret->data(), secret->size());

    Bytes a2;
    append(a2, fields.method + ":" + fields.uri);
    const auto ha2 = hex_hash(algorithm, a2);
    if (!ha1 || !ha2) {
        return std::nullopt;
    }

    Bytes input;
    append(input, *ha1 + ":" + fields.nonce + ":");
    if (with_qop) {
        append(input, fields.nonce_count + ":" + fields.cnonce + ":" + fields.qop + ":");
    }
    append(input, *ha2);
    return hex_hash(algorithm, input);
}

bool verify_aka_digest_response(AkaAlgorithm algorithm,
                                std::span<const std::uint8_t> xres,
                                const Key128& ik,
                                const Key128& ck,
                                const DigestFields& fields,
                                std::string_view received_response) {
    const auto expected = aka_digest_response(algorithm, xres, ik, ck, fields);
    if (!expected || expected->size() != received_response.size()) {
        return false;
    }
    std::string received(received_response);
    std::ranges::transform(received, received.begin(), lower);
    return CRYPTO_memcmp(expected->data(), received.data(), received.size()) == 0;
}

} // namespace ims_sip
