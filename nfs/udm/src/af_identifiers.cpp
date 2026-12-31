#include "af_identifiers.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "aka_crypto/hex.hpp"

namespace udm {

namespace {

using Octets = std::vector<std::uint8_t>;
constexpr std::size_t kTag = 16; // RFC 5297: the synthetic IV
constexpr std::size_t kFor = 8;  // which AF, in front of the SUPI
constexpr std::string_view kLetters = "abcdefghijklmnopqrstuvwxyz234567"; // RFC 4648 6, no case

std::string base32(const Octets& in) {
    std::string out;
    std::uint32_t bits = 0;
    int held = 0;
    for (const auto octet : in) {
        bits = (bits << 8 | octet) & 0xFFFFF;
        for (held += 8; held >= 5; held -= 5) {
            out += kLetters[bits >> (held - 5) & 31];
        }
    }
    if (held > 0) {
        out += kLetters[bits << (5 - held) & 31];
    }
    return out;
}

std::optional<Octets> from_base32(std::string_view in) {
    Octets out;
    std::uint32_t bits = 0;
    int held = 0;
    for (const char c : in) {
        const auto at = kLetters.find(c);
        if (at == std::string_view::npos) {
            return std::nullopt;
        }
        bits = (bits << 5 | static_cast<std::uint32_t>(at)) & 0xFFFFF;
        if ((held += 5) >= 8) {
            held -= 8;
            out.push_back(static_cast<std::uint8_t>(bits >> held));
        }
    }
    return out;
}

// AES-256-SIV (RFC 5297): the same text gives the same result, which is wanted here.
bool siv(bool encrypt,
         const std::array<std::uint8_t, 64>& key,
         const std::uint8_t* in,
         std::size_t size,
         std::uint8_t* out,
         std::uint8_t* tag) {
    const std::unique_ptr<EVP_CIPHER, decltype(&EVP_CIPHER_free)> cipher(
        EVP_CIPHER_fetch(nullptr, "AES-256-SIV", nullptr), EVP_CIPHER_free);
    const std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                              EVP_CIPHER_CTX_free);
    int length = 0;
    return cipher != nullptr && ctx != nullptr &&
           EVP_CipherInit_ex2(
               ctx.get(), cipher.get(), key.data(), nullptr, encrypt ? 1 : 0, nullptr) == 1 &&
           (encrypt || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, kTag, tag) == 1) &&
           EVP_CipherUpdate(ctx.get(), out, &length, in, static_cast<int>(size)) == 1 &&
           EVP_CipherFinal_ex(ctx.get(), out + length, &length) == 1 &&
           (!encrypt || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_GET_TAG, kTag, tag) == 1);
}

} // namespace

AfIdentifiers::AfIdentifiers(const nlohmann::json& settings, const std::string& certs_dir)
    : realm_(settings.value("realm", "")) {
    if (realm_.empty()) {
        return;
    }
    const auto path = std::filesystem::path(certs_dir) / settings.value("key_file", "");
    std::ifstream file(path);
    std::string text;
    file >> text;
    const auto key = aka_crypto::from_hex<64>(text);
    if (!key) {
        throw std::runtime_error("af_identifiers: " + path.string() + " has not 128 hex digits");
    }
    key_ = *key;
}

std::optional<std::string> AfIdentifiers::make(const std::string& supi,
                                               const std::string& af) const {
    if (realm_.empty()) {
        return std::nullopt;
    }
    std::array<std::uint8_t, EVP_MAX_MD_SIZE> digest{};
    if (EVP_Digest(af.data(), af.size(), digest.data(), nullptr, EVP_sha256(), nullptr) != 1) {
        return std::nullopt;
    }
    Octets plain(digest.begin(), digest.begin() + kFor);
    plain.insert(plain.end(), supi.begin(), supi.end());
    Octets out(kTag + plain.size());
    if (!siv(true, key_, plain.data(), plain.size(), out.data() + kTag, out.data())) {
        return std::nullopt;
    }
    return "extid-" + base32(out) + "@" + realm_;
}

std::optional<std::string> AfIdentifiers::open(const std::string& gpsi) const {
    const auto end = "@" + realm_;
    constexpr std::string_view kStart = "extid-";
    if (realm_.empty() || gpsi.size() > 512 || !gpsi.starts_with(kStart) || !gpsi.ends_with(end) ||
        gpsi.size() < kStart.size() + end.size()) {
        return std::nullopt;
    }
    auto in = from_base32(
        std::string_view(gpsi).substr(kStart.size(), gpsi.size() - kStart.size() - end.size()));
    if (!in.has_value() || in->size() <= kTag + kFor) {
        return std::nullopt;
    }
    Octets plain(in->size() - kTag);
    if (!siv(false, key_, in->data() + kTag, plain.size(), plain.data(), in->data())) {
        return std::nullopt;
    }
    return std::string(plain.begin() + kFor, plain.end());
}

} // namespace udm
