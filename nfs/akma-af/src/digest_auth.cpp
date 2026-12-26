#include "digest_auth.hpp"

#include "sbi_core/http_digest.hpp"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <charconv>
#include <stdexcept>
#include <utility>

namespace akma_af {
namespace {

using Digest = std::map<std::string, std::string>;
using sbi_core::http_digest::same;
using sbi_core::http_digest::value_of;

constexpr auto kHash = sbi_core::http_digest::Hash::kSha256;

std::string hex(const unsigned char* data, std::size_t size) {
    constexpr const char* kDigits = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        out += kDigits[data[i] >> 4U];
        out += kDigits[data[i] & 0x0FU];
    }
    return out;
}

template <typename Number> std::optional<Number> number(const std::string& text, int base) {
    Number out{};
    const auto* end = text.data() + text.size();
    const auto [at, error] = std::from_chars(text.data(), end, out, base);
    return error == std::errc() && at == end ? std::optional(out) : std::nullopt;
}

} // namespace

std::optional<Digest> parse_digest(const std::string& header) {
    return sbi_core::http_digest::parse(header);
}

std::string digest_response(const Digest& digest,
                            const std::string& password,
                            const std::string& method,
                            const std::string& body) {
    return sbi_core::http_digest::response(kHash, digest, password, method, body);
}

DigestAuth::DigestAuth(std::string realm, std::chrono::seconds nonce_lifetime)
    : realm_(std::move(realm)), nonce_lifetime_(nonce_lifetime) {
    if (RAND_bytes(nonce_key_.data(), static_cast<int>(nonce_key_.size())) != 1) {
        throw std::runtime_error("no random numbers");
    }
}

// A nonce is "<expiry>.<random>.<MAC>": it needs no store until a request with it is accepted.
std::string DigestAuth::nonce_mac(const std::string& expiry) const {
    std::array<unsigned char, EVP_MAX_MD_SIZE> out{};
    unsigned int size = 0;
    if (HMAC(EVP_sha256(),
             nonce_key_.data(),
             static_cast<int>(nonce_key_.size()),
             reinterpret_cast<const unsigned char*>(expiry.data()),
             expiry.size(),
             out.data(),
             &size) == nullptr) {
        throw std::runtime_error("HMAC failed");
    }
    return hex(out.data(), size);
}

std::string DigestAuth::challenge(bool stale, Clock::time_point now) const {
    std::array<unsigned char, 16> random{};
    if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1) {
        throw std::runtime_error("no random numbers");
    }
    const auto begin = std::to_string(Clock::to_time_t(now + nonce_lifetime_)) + "." +
                       hex(random.data(), random.size());
    return "Digest realm=\"" + realm_ + "\", nonce=\"" + begin + "." + nonce_mac(begin) +
           "\", algorithm=SHA-256, qop=\"auth,auth-int\"" + (stale ? ", stale=true" : "");
}

std::optional<std::string> DigestAuth::user_of(const Digest& digest,
                                               const DigestRequest& request) const {
    const auto nonce = value_of(digest, "nonce");
    const auto dot = nonce.rfind('.');
    const auto qop = value_of(digest, "qop");
    const auto algorithm = value_of(digest, "algorithm");
    const auto user = value_of(digest, "username");
    if (user.empty() || value_of(digest, "realm") != realm_ || dot == std::string::npos ||
        !same(nonce.substr(dot + 1), nonce_mac(nonce.substr(0, dot))) ||
        value_of(digest, "uri") != request.target || algorithm != "SHA-256" ||
        (qop != "auth" && qop != "auth-int") || value_of(digest, "cnonce").empty() ||
        value_of(digest, "nc").size() != 8) {
        return std::nullopt;
    }
    return user;
}

DigestAuth::Verdict DigestAuth::verify(const Digest& digest,
                                       const DigestRequest& request,
                                       const std::string& password,
                                       Clock::time_point now) {
    if (!user_of(digest, request).has_value() ||
        !same(value_of(digest, "response"),
              digest_response(digest, password, request.method, request.body))) {
        return Verdict::Wrong;
    }
    const auto nonce = value_of(digest, "nonce");
    const auto expiry = number<std::time_t>(nonce.substr(0, nonce.find('.')), 10);
    const auto count = number<std::uint32_t>(value_of(digest, "nc"), 16);
    if (!expiry.has_value() || !count.has_value()) {
        return Verdict::Wrong;
    }
    const auto until = Clock::from_time_t(*expiry);
    if (until <= now) {
        return Verdict::Stale;
    }
    const std::lock_guard lock(mutex_);
    std::erase_if(used_, [&](const auto& entry) { return entry.second.until <= now; });
    auto& used = used_[nonce];
    if (*count <= used.count) {
        return Verdict::Stale; // the same request again
    }
    used = {.count = *count, .until = until};
    return Verdict::Ok;
}

std::string DigestAuth::authentication_info(const Digest& digest,
                                            const std::string& password,
                                            const std::string& response_body) {
    return sbi_core::http_digest::authentication_info(kHash, digest, password, response_body);
}

} // namespace akma_af
