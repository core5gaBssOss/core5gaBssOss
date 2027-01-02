#include "certificate.hpp"

#include <openssl/rand.h>
#include <openssl/ssl.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>

namespace data_channel {

namespace {
std::string upper_case(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}
} // namespace

std::string fingerprint_of(const X509* certificate, const std::string& algorithm) {
    const auto name = upper_case(algorithm);
    if (name != "SHA-256" && name != "SHA-384" && name != "SHA-512") {
        return {};
    }
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    const auto* md = EVP_get_digestbyname(name.c_str());
    if (md == nullptr || X509_digest(certificate, md, digest.data(), &length) != 1) {
        return {};
    }
    constexpr const char* kHex = "0123456789ABCDEF";
    std::string out = name;
    for (unsigned int i = 0; i < length; ++i) {
        out += i == 0 ? ' ' : ':';
        out += kHex[digest[i] >> 4U];
        out += kHex[digest[i] & 15U];
    }
    return out;
}

Certificate::Certificate() : keys_(std::make_unique<Keys>()) {
    const auto must = [](bool good) {
        if (!good) {
            throw std::runtime_error("the certificate for data channels cannot be made");
        }
    };
    keys_->key.reset(EVP_EC_gen("P-256"));
    keys_->certificate.reset(X509_new());
    auto* x = keys_->certificate.get();
    must(keys_->key != nullptr && x != nullptr);
    std::uint64_t serial = 0;
    must(RAND_bytes(reinterpret_cast<unsigned char*>(&serial), sizeof serial) == 1);
    must(X509_set_version(x, X509_VERSION_3) == 1 &&
         ASN1_INTEGER_set_uint64(X509_get_serialNumber(x), serial >> 1U) == 1 &&
         X509_gmtime_adj(X509_getm_notBefore(x), -86400) != nullptr &&
         X509_time_adj_ex(X509_getm_notAfter(x), 3650, 0, nullptr) != nullptr &&
         X509_set_pubkey(x, keys_->key.get()) == 1);
    auto* name = X509_get_subject_name(x);
    must(X509_NAME_add_entry_by_txt(name,
                                    "CN",
                                    MBSTRING_ASC,
                                    reinterpret_cast<const unsigned char*>("data channel"),
                                    -1,
                                    -1,
                                    0) == 1 &&
         X509_set_issuer_name(x, name) == 1 && X509_sign(x, keys_->key.get(), EVP_sha256()) > 0);
    fingerprint_ = fingerprint_of(x, "SHA-256");
    must(!fingerprint_.empty());
}

Certificate::~Certificate() = default;

void Certificate::use_in(ssl_ctx_st* context) const {
    if (SSL_CTX_use_certificate(context, keys_->certificate.get()) != 1 ||
        SSL_CTX_use_PrivateKey(context, keys_->key.get()) != 1) {
        throw std::runtime_error("the certificate for data channels cannot be used");
    }
}

bool is_known(const ssl_st* connection, const std::vector<std::string>& fingerprints) {
    const std::unique_ptr<X509, decltype(&X509_free)> theirs(SSL_get1_peer_certificate(connection),
                                                             X509_free);
    return theirs != nullptr && std::ranges::any_of(fingerprints, [&](const std::string& wanted) {
               const auto upper = upper_case(wanted);
               return upper == fingerprint_of(theirs.get(), upper.substr(0, upper.find(' ')));
           });
}

} // namespace data_channel
