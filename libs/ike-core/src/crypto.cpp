#include "ike_core/crypto.hpp"

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/param_build.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>
#include <tuple>

namespace ike {
namespace {

template <auto Free> struct Deleter {
    template <typename T> void operator()(T* p) const { Free(p); }
};
using Pkey = std::unique_ptr<EVP_PKEY, Deleter<EVP_PKEY_free>>;
using PkeyCtx = std::unique_ptr<EVP_PKEY_CTX, Deleter<EVP_PKEY_CTX_free>>;
using CipherCtx = std::unique_ptr<EVP_CIPHER_CTX, Deleter<EVP_CIPHER_CTX_free>>;
using MdCtx = std::unique_ptr<EVP_MD_CTX, Deleter<EVP_MD_CTX_free>>;
using X509Ptr = std::unique_ptr<X509, Deleter<X509_free>>;
using BioPtr = std::unique_ptr<BIO, Deleter<BIO_free_all>>;

void check(bool ok, const char* what) {
    if (!ok) {
        throw std::runtime_error(std::string("OpenSSL: ") + what);
    }
}

const EVP_MD* prf_hash(std::uint16_t id) {
    return id == kPrfSha256 ? EVP_sha256() : id == kPrfSha384 ? EVP_sha384() : EVP_sha1();
}
const EVP_MD* integ_hash(std::uint16_t id) {
    return id == kIntegSha256_128   ? EVP_sha256()
           : id == kIntegSha384_192 ? EVP_sha384()
                                    : EVP_sha1();
}

Bytes hmac(const EVP_MD* md, View key, View data) {
    Bytes out(EVP_MAX_MD_SIZE);
    unsigned size = 0;
    const std::uint8_t none = 0;
    check(HMAC(md,
               key.empty() ? &none : key.data(),
               static_cast<int>(key.size()),
               data.data(),
               data.size(),
               out.data(),
               &size) != nullptr,
          "HMAC");
    out.resize(size);
    return out;
}

const char* group_name(std::uint16_t group) {
    switch (group) {
        case kModp2048:
            return "modp_2048";
        case kEcp256:
            return "P-256";
        case kEcp384:
            return "P-384";
        default:
            return "X25519";
    }
}
std::size_t public_size(std::uint16_t group) {
    return group == kModp2048 ? 256 : group == kEcp256 ? 64 : group == kEcp384 ? 96 : 32;
}
bool is_ec(std::uint16_t group) {
    return group == kEcp256 || group == kEcp384;
}

// A public key of the peer. OpenSSL checks that the point is on the curve; derive() checks the
// range of a MODP value and refuses an all-zero X25519 result.
Pkey peer_key(std::uint16_t group, View value) {
    if (value.size() != public_size(group)) {
        return {};
    }
    if (group == kX25519) {
        return Pkey(
            EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, value.data(), value.size()));
    }
    Bytes encoded;
    if (is_ec(group)) {
        encoded.push_back(0x04);
    }
    encoded.insert(encoded.end(), value.begin(), value.end());
    std::string name = group_name(group);
    std::unique_ptr<OSSL_PARAM_BLD, Deleter<OSSL_PARAM_BLD_free>> build(OSSL_PARAM_BLD_new());
    std::unique_ptr<BIGNUM, Deleter<BN_free>> number;
    check(build && OSSL_PARAM_BLD_push_utf8_string(
                       build.get(), OSSL_PKEY_PARAM_GROUP_NAME, name.c_str(), 0),
          "group");
    if (is_ec(group)) {
        check(OSSL_PARAM_BLD_push_octet_string(
                  build.get(), OSSL_PKEY_PARAM_PUB_KEY, encoded.data(), encoded.size()),
              "public key");
    } else {
        number.reset(BN_bin2bn(encoded.data(), static_cast<int>(encoded.size()), nullptr));
        check(number && OSSL_PARAM_BLD_push_BN(build.get(), OSSL_PKEY_PARAM_PUB_KEY, number.get()),
              "public key");
    }
    std::unique_ptr<OSSL_PARAM, Deleter<OSSL_PARAM_free>> params(
        OSSL_PARAM_BLD_to_param(build.get()));
    PkeyCtx ctx(EVP_PKEY_CTX_new_from_name(nullptr, is_ec(group) ? "EC" : "DH", nullptr));
    EVP_PKEY* key = nullptr;
    if (!params || !ctx || EVP_PKEY_fromdata_init(ctx.get()) <= 0 ||
        EVP_PKEY_fromdata(ctx.get(), &key, EVP_PKEY_PUBLIC_KEY, params.get()) <= 0) {
        return {};
    }
    Pkey out(key);
    PkeyCtx checker(EVP_PKEY_CTX_new_from_pkey(nullptr, out.get(), nullptr));
    return checker && EVP_PKEY_public_check(checker.get()) == 1 ? std::move(out) : Pkey{};
}

Secret part(View material, std::size_t& at, std::size_t size) {
    const View piece = material.subspan(at, size);
    at += size;
    return Secret(Bytes(piece.begin(), piece.end()));
}

const EVP_CIPHER* evp(const Cipher& cipher) {
    if (cipher.encr == kEncrAesGcm16) {
        return cipher.key_bits == 256 ? EVP_aes_256_gcm() : EVP_aes_128_gcm();
    }
    return cipher.key_bits == 256 ? EVP_aes_256_cbc() : EVP_aes_128_cbc();
}

std::vector<std::uint16_t> names(const std::vector<std::string>& given,
                                 const std::map<std::string, std::uint16_t>& known) {
    std::vector<std::uint16_t> out;
    for (const auto& name : given) {
        const auto it = known.find(name);
        if (it == known.end()) {
            throw std::invalid_argument("unknown IPsec algorithm \"" + name + "\"");
        }
        out.push_back(it->second);
    }
    return out;
}

// The first of `allowed` that is among the transforms.
std::optional<std::uint16_t> pick(const std::vector<Transform>& offered,
                                  std::uint8_t type,
                                  const std::vector<std::uint16_t>& allowed) {
    for (const auto id : allowed) {
        if (std::ranges::any_of(offered,
                                [&](const auto& t) { return t.type == type && t.id == id; })) {
            return id;
        }
    }
    return std::nullopt;
}

std::optional<Cipher> pick_cipher(const std::vector<Transform>& offered, const Policy& allowed) {
    for (const auto& [encr, bits] : allowed.encryption) {
        const bool there = std::ranges::any_of(offered, [&](const Transform& t) {
            return t.type == kEncr && t.id == encr && t.key_bits.value_or(0) == bits;
        });
        if (!there) {
            continue;
        }
        Cipher out{.encr = encr, .key_bits = bits, .integ = kIntegNone};
        if (out.aead()) { // 3.3.3: no integrity transform, or NONE
            if (std::ranges::any_of(
                    offered,
                    [](const auto& t) { return t.type == kInteg && t.id != kIntegNone; }) &&
                !pick(offered, kInteg, {kIntegNone})) {
                continue;
            }
            return out;
        }
        if (const auto integ = pick(offered, kInteg, allowed.integrity)) {
            out.integ = *integ;
            return out;
        }
    }
    return std::nullopt;
}

std::vector<Transform> transforms_of(const Cipher& cipher) {
    std::vector<Transform> out{
        {.type = kEncr,
         .id = cipher.encr,
         .key_bits = cipher.key_bits ? std::optional(cipher.key_bits) : std::nullopt}};
    if (!cipher.aead()) {
        out.push_back({.type = kInteg, .id = cipher.integ, .key_bits = {}});
    }
    return out;
}

} // namespace

std::size_t Cipher::encr_key_size() const {
    return key_bits / 8U + (aead() ? 4 : 0);
}
std::size_t Cipher::integ_key_size() const {
    return integ == kIntegSha256_128 ? 32 : integ == kIntegSha384_192 ? 48 : integ ? 20 : 0;
}
std::size_t Cipher::icv_size() const {
    return aead() ? 16 : integ == kIntegSha256_128 ? 16 : integ == kIntegSha384_192 ? 24 : 12;
}
std::string describe(const Cipher& cipher) {
    std::string out = cipher.encr == kEncrNull ? "null" : "aes" + std::to_string(cipher.key_bits);
    if (cipher.aead()) {
        return out + "-gcm";
    }
    if (cipher.encr == kEncrAesCbc) {
        out += "-cbc";
    }
    return out + (cipher.integ == kIntegSha256_128   ? "/sha256"
                  : cipher.integ == kIntegSha384_192 ? "/sha384"
                                                     : "/sha1");
}

Policy policy(const std::vector<std::string>& encryption,
              const std::vector<std::string>& integrity,
              const std::vector<std::string>& prf_names,
              const std::vector<std::string>& groups) {
    static const std::map<std::string, std::pair<std::uint16_t, std::uint16_t>> ciphers{
        {"aes128-gcm", {kEncrAesGcm16, 128}},
        {"aes256-gcm", {kEncrAesGcm16, 256}},
        {"aes128-cbc", {kEncrAesCbc, 128}},
        {"aes256-cbc", {kEncrAesCbc, 256}},
        {"null", {kEncrNull, 0}}};
    Policy out;
    for (const auto& name : encryption) {
        const auto it = ciphers.find(name);
        if (it == ciphers.end()) {
            throw std::invalid_argument("unknown IPsec algorithm \"" + name + "\"");
        }
        out.encryption.push_back(it->second);
    }
    out.integrity = names(
        integrity,
        {{"sha256", kIntegSha256_128}, {"sha384", kIntegSha384_192}, {"sha1", kIntegSha1_96}});
    out.prf =
        names(prf_names, {{"sha256", kPrfSha256}, {"sha384", kPrfSha384}, {"sha1", kPrfSha1}});
    out.groups = names(
        groups,
        {{"ecp256", kEcp256}, {"ecp384", kEcp384}, {"x25519", kX25519}, {"modp2048", kModp2048}});
    return out;
}

std::optional<IkeChoice> choose_ike(const std::vector<Proposal>& offered, const Policy& allowed) {
    for (const auto& proposal : offered) {
        if (proposal.protocol != kProtocolIke) {
            continue;
        }
        const auto cipher = pick_cipher(proposal.transforms, allowed);
        const auto prf_id = pick(proposal.transforms, kPrf, allowed.prf);
        const auto group = pick(proposal.transforms, kDh, allowed.groups);
        if (cipher && prf_id && group) {
            IkeChoice out{.cipher = *cipher,
                          .prf = *prf_id,
                          .group = *group,
                          .answer = {.number = proposal.number,
                                     .protocol = kProtocolIke,
                                     .spi = {},
                                     .transforms = transforms_of(*cipher)}};
            out.answer.transforms.push_back({.type = kPrf, .id = *prf_id, .key_bits = {}});
            out.answer.transforms.push_back({.type = kDh, .id = *group, .key_bits = {}});
            return out;
        }
    }
    return std::nullopt;
}

std::optional<ChildChoice> choose_child(const std::vector<Proposal>& offered,
                                        const Policy& allowed) {
    for (const auto& proposal : offered) {
        if (proposal.protocol != kProtocolEsp || proposal.spi.size() != 4) {
            continue;
        }
        const auto cipher = pick_cipher(proposal.transforms, allowed);
        const auto has = [&](std::uint8_t type) {
            return std::ranges::any_of(proposal.transforms,
                                       [&](const auto& t) { return t.type == type; });
        };
        // Extended sequence numbers are not done; a new Diffie-Hellman exchange neither.
        if (!cipher || (has(kEsn) && !pick(proposal.transforms, kEsn, {0})) ||
            (has(kDh) && !pick(proposal.transforms, kDh, {0}))) {
            continue;
        }
        ChildChoice out{.cipher = *cipher,
                        .peer_spi = get32(proposal.spi, 0),
                        .answer = {.number = proposal.number,
                                   .protocol = kProtocolEsp,
                                   .spi = {},
                                   .transforms = transforms_of(*cipher)}};
        if (has(kEsn)) {
            out.answer.transforms.push_back({.type = kEsn, .id = 0, .key_bits = {}});
        }
        return out;
    }
    return std::nullopt;
}

std::vector<Proposal> child_offer(const Policy& allowed, std::uint32_t spi) {
    std::vector<Proposal> out;
    for (const auto& [encr, bits] : allowed.encryption) {
        const bool aead = encr == kEncrAesGcm16;
        if (!aead && allowed.integrity.empty()) {
            continue;
        }
        Proposal proposal{.number = static_cast<std::uint8_t>(out.size() + 1),
                          .protocol = kProtocolEsp,
                          .spi = {},
                          .transforms = {{.type = kEncr,
                                          .id = encr,
                                          .key_bits = bits ? std::optional(bits) : std::nullopt}}};
        put32(proposal.spi, spi);
        if (!aead) {
            for (const auto id : allowed.integrity) {
                proposal.transforms.push_back({.type = kInteg, .id = id, .key_bits = {}});
            }
        }
        proposal.transforms.push_back({.type = kEsn, .id = 0, .key_bits = {}});
        out.push_back(std::move(proposal));
    }
    return out;
}

void random(std::span<std::uint8_t> out) {
    check(RAND_bytes(out.data(), static_cast<int>(out.size())) == 1, "random numbers");
}
Bytes random(std::size_t size) {
    Bytes out(size);
    random(std::span(out));
    return out;
}
bool equal(View a, View b) {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}
void Secret::wipe() {
    OPENSSL_cleanse(value_.data(), value_.size());
}

KeyExchange::KeyExchange(std::uint16_t group) : group_(group) {
    EVP_PKEY* key = nullptr;
    if (is_ec(group)) {
        key = EVP_EC_gen(group_name(group));
    } else {
        PkeyCtx ctx(
            EVP_PKEY_CTX_new_from_name(nullptr, group == kX25519 ? "X25519" : "DH", nullptr));
        check(ctx && EVP_PKEY_keygen_init(ctx.get()) > 0, "key generation");
        if (group == kModp2048) {
            check(EVP_PKEY_CTX_set_group_name(ctx.get(), group_name(group)) > 0, "group");
        }
        check(EVP_PKEY_generate(ctx.get(), &key) > 0, "key generation");
    }
    check(key != nullptr, "key generation");
    key_ = std::shared_ptr<void>(key, [](void* p) { EVP_PKEY_free(static_cast<EVP_PKEY*>(p)); });
    public_.resize(public_size(group));
    if (group == kModp2048) {
        BIGNUM* number = nullptr;
        check(EVP_PKEY_get_bn_param(key, OSSL_PKEY_PARAM_PUB_KEY, &number) == 1, "public key");
        const std::unique_ptr<BIGNUM, Deleter<BN_free>> owned(number);
        check(BN_bn2binpad(number, public_.data(), static_cast<int>(public_.size())) > 0,
              "public key");
    } else {
        std::array<std::uint8_t, 128> raw{};
        std::size_t size = 0;
        check(EVP_PKEY_get_octet_string_param(
                  key, OSSL_PKEY_PARAM_PUB_KEY, raw.data(), raw.size(), &size) == 1 &&
                  size == public_.size() + (is_ec(group) ? 1 : 0),
              "public key");
        std::copy(raw.begin() + (is_ec(group) ? 1 : 0),
                  raw.begin() + static_cast<std::ptrdiff_t>(size),
                  public_.begin());
    }
}

std::optional<Secret> KeyExchange::shared(View peer) const {
    const auto other = peer_key(group_, peer);
    if (!other) {
        return std::nullopt;
    }
    PkeyCtx ctx(EVP_PKEY_CTX_new_from_pkey(nullptr, static_cast<EVP_PKEY*>(key_.get()), nullptr));
    std::size_t size = 0;
    if (!ctx || EVP_PKEY_derive_init(ctx.get()) <= 0) {
        return std::nullopt;
    }
    if (group_ == kModp2048) { // 2.14: with its leading zeros
        const unsigned pad = 1;
        const std::array<OSSL_PARAM, 2> params{
            OSSL_PARAM_construct_uint(OSSL_EXCHANGE_PARAM_PAD, const_cast<unsigned*>(&pad)),
            OSSL_PARAM_construct_end()};
        check(EVP_PKEY_CTX_set_params(ctx.get(), params.data()) > 0, "padding");
    }
    if (EVP_PKEY_derive_set_peer(ctx.get(), other.get()) <= 0 ||
        EVP_PKEY_derive(ctx.get(), nullptr, &size) <= 0) {
        return std::nullopt;
    }
    Bytes out(size);
    if (EVP_PKEY_derive(ctx.get(), out.data(), &size) <= 0) {
        return std::nullopt;
    }
    out.resize(size);
    return Secret(std::move(out));
}

Bytes prf(std::uint16_t id, View key, View data) {
    return hmac(prf_hash(id), key, data);
}
Bytes prf_plus(std::uint16_t id, View key, View seed, std::size_t size) {
    Bytes out, last;
    for (std::uint8_t i = 1; out.size() < size; ++i) {
        check(i != 0, "too much key material");
        last.insert(last.end(), seed.begin(), seed.end());
        last.push_back(i);
        last = prf(id, key, last);
        out.insert(out.end(), last.begin(), last.end());
    }
    out.resize(size);
    return out;
}

IkeKeys derive_ike(const IkeChoice& choice,
                   View shared,
                   View nonce_i,
                   View nonce_r,
                   std::uint64_t spi_i,
                   std::uint64_t spi_r) {
    Bytes seed(nonce_i.begin(), nonce_i.end());
    seed.insert(seed.end(), nonce_r.begin(), nonce_r.end());
    const Secret skeyseed(prf(choice.prf, seed, shared));
    put64(seed, spi_i);
    put64(seed, spi_r);
    const auto size = static_cast<std::size_t>(EVP_MD_get_size(prf_hash(choice.prf)));
    const std::size_t encr = choice.cipher.encr_key_size(), integ = choice.cipher.integ_key_size();
    const Secret all(prf_plus(choice.prf, skeyseed, seed, 3 * size + 2 * (encr + integ)));
    std::size_t at = 0;
    IkeKeys out{.cipher = choice.cipher,
                .prf = choice.prf,
                .d = {},
                .ai = {},
                .ar = {},
                .ei = {},
                .er = {},
                .pi = {},
                .pr = {}};
    for (auto [secret, bytes] : {std::pair{&out.d, size},
                                 {&out.ai, integ},
                                 {&out.ar, integ},
                                 {&out.ei, encr},
                                 {&out.er, encr},
                                 {&out.pi, size},
                                 {&out.pr, size}}) {
        *secret = part(all, at, bytes);
    }
    return out;
}

ChildKeys derive_child(const IkeKeys& ike, const Cipher& cipher, View nonce_i, View nonce_r) {
    Bytes seed(nonce_i.begin(), nonce_i.end());
    seed.insert(seed.end(), nonce_r.begin(), nonce_r.end());
    const std::size_t encr = cipher.encr_key_size(), integ = cipher.integ_key_size();
    const Secret all(prf_plus(ike.prf, ike.d, seed, 2 * (encr + integ)));
    std::size_t at = 0;
    ChildKeys out;
    out.encr_i = part(all, at, encr);
    out.integ_i = part(all, at, integ);
    out.encr_r = part(all, at, encr);
    out.integ_r = part(all, at, integ);
    return out;
}

Bytes seal(const IkeKeys& keys,
           Header header,
           const std::vector<Payload>& payloads,
           bool from_initiator) {
    const auto& cipher = keys.cipher;
    const View key = from_initiator ? keys.ei : keys.er;
    Bytes plain = encode_payloads(payloads);
    const std::size_t block = cipher.encr == kEncrAesCbc ? 16 : 1;
    const std::size_t pad = (block - (plain.size() + 1) % block) % block;
    plain.insert(plain.end(), pad, 0);
    plain.push_back(static_cast<std::uint8_t>(pad));
    const std::size_t iv_size = cipher.aead() ? 8 : cipher.encr == kEncrNull ? 0 : 16;

    header.next = kEncrypted;
    const std::size_t body = iv_size + plain.size() + cipher.icv_size();
    Bytes out = encode_header(header, body + 4);
    out.push_back(payloads.empty() ? std::uint8_t{kNone} : payloads.front().type);
    out.push_back(0);
    put16(out, static_cast<std::uint16_t>(body + 4));
    const std::size_t aad = out.size();
    Bytes iv = iv_size ? random(iv_size) : Bytes{};
    if (cipher.aead()) { // RFC 5282 3.1: never the same twice for a key; the message ID is not
                         // used twice in a direction, and a retransmission is the same message
        iv.clear();
        put32(iv, header.response() ? 1 : 0);
        put32(iv, header.id);
    }
    out.insert(out.end(), iv.begin(), iv.end());

    if (cipher.encr == kEncrNull) {
        out.insert(out.end(), plain.begin(), plain.end());
    } else {
        CipherCtx ctx(EVP_CIPHER_CTX_new());
        Bytes nonce = iv;
        if (cipher.aead()) { // RFC 5282 4: the salt is the end of the key
            nonce.insert(nonce.begin(), key.end() - 4, key.end());
        }
        int n = 0;
        check(ctx && EVP_EncryptInit_ex2(
                         ctx.get(), evp(cipher), key.data(), nonce.data(), nullptr) == 1,
              "encryption");
        EVP_CIPHER_CTX_set_padding(ctx.get(), 0);
        if (cipher.aead()) {
            check(EVP_EncryptUpdate(ctx.get(), nullptr, &n, out.data(), static_cast<int>(aad)) == 1,
                  "encryption");
        }
        const std::size_t at = out.size();
        out.resize(at + plain.size());
        int last = 0;
        check(EVP_EncryptUpdate(
                  ctx.get(), out.data() + at, &n, plain.data(), static_cast<int>(plain.size())) ==
                      1 &&
                  EVP_EncryptFinal_ex(ctx.get(), out.data() + at + n, &last) == 1 &&
                  static_cast<std::size_t>(n + last) == plain.size(),
              "encryption");
        if (cipher.aead()) {
            out.resize(out.size() + 16);
            check(EVP_CIPHER_CTX_ctrl(
                      ctx.get(), EVP_CTRL_AEAD_GET_TAG, 16, out.data() + out.size() - 16) == 1,
                  "encryption");
        }
    }
    if (!cipher.aead()) {
        auto mac = hmac(integ_hash(cipher.integ), from_initiator ? keys.ai : keys.ar, out);
        out.insert(
            out.end(), mac.begin(), mac.begin() + static_cast<std::ptrdiff_t>(cipher.icv_size()));
    }
    return out;
}

std::optional<std::vector<Payload>>
open(const IkeKeys& keys, View datagram, const Message& message, bool from_initiator) {
    const auto& cipher = keys.cipher;
    const View key = from_initiator ? keys.ei : keys.er;
    if (message.payloads.empty() || message.payloads.back().type != kEncrypted) {
        return std::nullopt;
    }
    const std::size_t iv_size = cipher.aead() ? 8 : cipher.encr == kEncrNull ? 0 : 16;
    const std::size_t size = message.payloads.back().body.size();
    if (size < iv_size + cipher.icv_size() + 1) {
        return std::nullopt;
    }
    const std::size_t start = datagram.size() - size;
    const View iv = datagram.subspan(start, iv_size);
    const View icv = datagram.last(cipher.icv_size());
    const View data = datagram.subspan(start + iv_size, size - iv_size - cipher.icv_size());
    if (!cipher.aead()) {
        const auto mac = hmac(integ_hash(cipher.integ),
                              from_initiator ? keys.ai : keys.ar,
                              datagram.first(datagram.size() - icv.size()));
        if (!equal(View(mac).first(icv.size()), icv)) {
            return std::nullopt;
        }
    }
    Bytes plain(data.begin(), data.end());
    if (cipher.encr != kEncrNull) {
        if (cipher.encr == kEncrAesCbc && data.size() % 16 != 0) {
            return std::nullopt;
        }
        CipherCtx ctx(EVP_CIPHER_CTX_new());
        Bytes nonce(iv.begin(), iv.end());
        if (cipher.aead()) {
            nonce.insert(nonce.begin(), key.end() - 4, key.end());
        }
        int n = 0, last = 0;
        check(ctx && EVP_DecryptInit_ex2(
                         ctx.get(), evp(cipher), key.data(), nonce.data(), nullptr) == 1,
              "decryption");
        EVP_CIPHER_CTX_set_padding(ctx.get(), 0);
        if (cipher.aead()) {
            Bytes tag(icv.begin(), icv.end());
            check(EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, 16, tag.data()) == 1 &&
                      EVP_DecryptUpdate(
                          ctx.get(), nullptr, &n, datagram.data(), static_cast<int>(start)) == 1,
                  "decryption");
        }
        if (EVP_DecryptUpdate(
                ctx.get(), plain.data(), &n, data.data(), static_cast<int>(data.size())) != 1 ||
            EVP_DecryptFinal_ex(ctx.get(), plain.data() + n, &last) != 1) {
            return std::nullopt;
        }
    }
    const std::size_t pad = plain.back();
    if (pad + 1 > plain.size()) {
        return std::nullopt;
    }
    plain.resize(plain.size() - pad - 1);
    auto inner = parse_payloads(message.inner, plain);
    if (inner) { // what stands before the Encrypted payload is authenticated too
        inner->insert(inner->begin(), message.payloads.begin(), message.payloads.end() - 1);
    }
    return inner;
}

Bytes signed_octets(std::uint16_t prf_id, View first_message, View nonce, View sk_p, View id) {
    Bytes out(first_message.begin(), first_message.end());
    out.insert(out.end(), nonce.begin(), nonce.end());
    const auto mac = prf(prf_id, sk_p, id);
    out.insert(out.end(), mac.begin(), mac.end());
    return out;
}
Bytes shared_key_mic(std::uint16_t prf_id, View secret, View octets) {
    static constexpr std::string_view kPad = "Key Pad for IKEv2";
    const Secret key(
        prf(prf_id, secret, View(reinterpret_cast<const std::uint8_t*>(kPad.data()), kPad.size())));
    return prf(prf_id, key, octets);
}

namespace {
// RFC 7427 appendix A: the AlgorithmIdentifiers of SHA-256 with RSA (PKCS #1 v1.5) and with ECDSA.
constexpr std::array<std::uint8_t, 15> kRsaSha256{
    0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b, 0x05, 0x00};
constexpr std::array<std::uint8_t, 12> kEcdsaSha256{
    0x30, 0x0a, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02};
} // namespace

Identity::Identity(const std::string& certificate_path, const std::string& key_path) {
    const BioPtr cert_file(BIO_new_file(certificate_path.c_str(), "r"));
    const X509Ptr cert(cert_file ? PEM_read_bio_X509(cert_file.get(), nullptr, nullptr, nullptr)
                                 : nullptr);
    const BioPtr key_file(BIO_new_file(key_path.c_str(), "r"));
    EVP_PKEY* key =
        key_file ? PEM_read_bio_PrivateKey(key_file.get(), nullptr, nullptr, nullptr) : nullptr;
    key_ = std::shared_ptr<void>(key, [](void* p) { EVP_PKEY_free(static_cast<EVP_PKEY*>(p)); });
    if (!cert || !key || X509_check_private_key(cert.get(), key) != 1) {
        throw std::invalid_argument("no usable certificate and key in " + certificate_path +
                                    " and " + key_path);
    }
    rsa_ = EVP_PKEY_is_a(key, "RSA") == 1;
    if (!rsa_ && !(EVP_PKEY_is_a(key, "EC") == 1 && EVP_PKEY_get_bits(key) == 256)) {
        throw std::invalid_argument(certificate_path + ": only RSA and P-256 keys");
    }
    std::uint8_t* der = nullptr;
    const int size = i2d_X509(cert.get(), &der);
    check(size > 0, "certificate");
    der_.assign(der, der + size);
    OPENSSL_free(der);
}

std::pair<std::uint8_t, Bytes> Identity::sign(View octets, bool sha2) const {
    MdCtx ctx(EVP_MD_CTX_new());
    std::size_t size = 0;
    check(ctx &&
              EVP_DigestSignInit(ctx.get(),
                                 nullptr,
                                 rsa_ && !sha2 ? EVP_sha1() : EVP_sha256(),
                                 nullptr,
                                 static_cast<EVP_PKEY*>(key_.get())) == 1 &&
              EVP_DigestSign(ctx.get(), nullptr, &size, octets.data(), octets.size()) == 1,
          "signature");
    Bytes signature(size);
    check(EVP_DigestSign(ctx.get(), signature.data(), &size, octets.data(), octets.size()) == 1,
          "signature");
    signature.resize(size);
    if (sha2) { // RFC 7427 3: the length of the identifier, the identifier, the signature
        const View algorithm = rsa_ ? View(kRsaSha256) : View(kEcdsaSha256);
        Bytes out{static_cast<std::uint8_t>(algorithm.size())};
        out.insert(out.end(), algorithm.begin(), algorithm.end());
        out.insert(out.end(), signature.begin(), signature.end());
        return {kAuthDigital, std::move(out)};
    }
    if (rsa_) {
        return {kAuthRsa, std::move(signature)};
    }
    // RFC 4754 7: r and s, 32 octets each.
    const std::uint8_t* p = signature.data();
    const std::unique_ptr<ECDSA_SIG, Deleter<ECDSA_SIG_free>> pair(
        d2i_ECDSA_SIG(nullptr, &p, static_cast<long>(signature.size())));
    Bytes out(64);
    check(pair && BN_bn2binpad(ECDSA_SIG_get0_r(pair.get()), out.data(), 32) == 32 &&
              BN_bn2binpad(ECDSA_SIG_get0_s(pair.get()), out.data() + 32, 32) == 32,
          "signature");
    return {kAuthEcdsa256, std::move(out)};
}

bool verify(View certificate, std::uint8_t method, View signature, View octets) {
    const std::uint8_t* p = certificate.data();
    const X509Ptr cert(d2i_X509(nullptr, &p, static_cast<long>(certificate.size())));
    if (!cert || (method != kAuthRsa && method != kAuthDigital)) {
        return false;
    }
    if (method == kAuthDigital) {
        if (signature.empty() || signature.size() <= 1U + signature[0]) {
            return false;
        }
        signature = signature.subspan(1U + signature[0]);
    }
    MdCtx ctx(EVP_MD_CTX_new());
    return ctx &&
           EVP_DigestVerifyInit(ctx.get(),
                                nullptr,
                                method == kAuthRsa ? EVP_sha1() : EVP_sha256(),
                                nullptr,
                                X509_get0_pubkey(cert.get())) == 1 &&
           EVP_DigestVerify(
               ctx.get(), signature.data(), signature.size(), octets.data(), octets.size()) == 1;
}

Bytes sha1(std::initializer_list<View> parts) {
    MdCtx ctx(EVP_MD_CTX_new());
    Bytes out(20);
    check(ctx && EVP_DigestInit_ex(ctx.get(), EVP_sha1(), nullptr) == 1, "SHA-1");
    for (const auto data : parts) {
        check(EVP_DigestUpdate(ctx.get(), data.data(), data.size()) == 1, "SHA-1");
    }
    check(EVP_DigestFinal_ex(ctx.get(), out.data(), nullptr) == 1, "SHA-1");
    return out;
}

} // namespace ike
