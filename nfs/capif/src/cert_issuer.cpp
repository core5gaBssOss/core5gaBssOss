#include "cert_issuer.hpp"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509v3.h>

#include <array>
#include <cstdio>
#include <stdexcept>

namespace capif {

namespace {

struct BioFree {
    void operator()(BIO* b) const { BIO_free(b); }
};
struct BnFree {
    void operator()(BIGNUM* b) const { BN_free(b); }
};
struct ExtFree {
    void operator()(X509_EXTENSION* e) const { X509_EXTENSION_free(e); }
};
struct FileClose {
    void operator()(std::FILE* f) const {
        if (f != nullptr) {
            std::fclose(f);
        }
    }
};

std::string openssl_error() {
    const unsigned long code = ERR_get_error();
    if (code == 0) {
        return "unknown OpenSSL error";
    }
    std::array<char, 256> buf{};
    ERR_error_string_n(code, buf.data(), buf.size());
    return buf.data();
}

std::unique_ptr<std::FILE, FileClose> open_file(const std::string& path) {
    return std::unique_ptr<std::FILE, FileClose>(std::fopen(path.c_str(), "rb"));
}

// Adds one X.509 v3 extension given in OpenSSL's config syntax (e.g. "critical,CA:FALSE").
bool add_extension(X509* cert, X509* issuer, int nid, const char* value) {
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, issuer, cert, nullptr, nullptr, 0);
    std::unique_ptr<X509_EXTENSION, ExtFree> ext(X509V3_EXT_conf_nid(nullptr, &ctx, nid, value));
    return ext != nullptr && X509_add_ext(cert, ext.get(), -1) == 1;
}

} // namespace

tl::expected<std::unique_ptr<EVP_PKEY, EvpPkeyFree>, std::string>
parse_public_key(const std::string& public_key_pem) {
    if (public_key_pem.find("-----BEGIN PUBLIC KEY-----") == std::string::npos) {
        return tl::unexpected(std::string("not a PEM SubjectPublicKeyInfo "
                                          "(\"-----BEGIN PUBLIC KEY-----\")"));
    }
    std::unique_ptr<BIO, BioFree> bio(
        BIO_new_mem_buf(public_key_pem.data(), static_cast<int>(public_key_pem.size())));
    if (bio == nullptr) {
        return tl::unexpected(openssl_error());
    }
    std::unique_ptr<EVP_PKEY, EvpPkeyFree> key(
        PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr));
    if (key == nullptr) {
        ERR_clear_error();
        return tl::unexpected(std::string("the PEM SubjectPublicKeyInfo does not parse"));
    }
    if (EVP_PKEY_is_a(key.get(), "EC")) {
        std::array<char, 64> group{};
        std::size_t len = 0;
        if (EVP_PKEY_get_utf8_string_param(key.get(), "group", group.data(), group.size(), &len) !=
                1 ||
            std::string(group.data(), len) != "prime256v1") {
            return tl::unexpected(std::string("an EC key must be on P-256 (prime256v1)"));
        }
        return key;
    }
    if (EVP_PKEY_is_a(key.get(), "RSA")) {
        if (EVP_PKEY_get_bits(key.get()) < 2048) {
            return tl::unexpected(std::string("an RSA key must have at least 2048 bits"));
        }
        return key;
    }
    return tl::unexpected(std::string("only EC P-256 and RSA keys are accepted"));
}

CertIssuer::CertIssuer(const std::string& ca_cert_path,
                       const std::string& ca_key_path,
                       std::chrono::hours validity)
    : validity_(validity) {
    auto cert_file = open_file(ca_cert_path);
    if (cert_file == nullptr) {
        throw std::runtime_error("capif: cannot open the CA certificate " + ca_cert_path);
    }
    ca_cert_.reset(PEM_read_X509(cert_file.get(), nullptr, nullptr, nullptr));
    if (ca_cert_ == nullptr) {
        throw std::runtime_error("capif: cannot read the CA certificate " + ca_cert_path + ": " +
                                 openssl_error());
    }
    auto key_file = open_file(ca_key_path);
    if (key_file == nullptr) {
        throw std::runtime_error("capif: cannot open the CA key " + ca_key_path);
    }
    ca_key_.reset(PEM_read_PrivateKey(key_file.get(), nullptr, nullptr, nullptr));
    if (ca_key_ == nullptr) {
        throw std::runtime_error("capif: cannot read the CA key " + ca_key_path + ": " +
                                 openssl_error());
    }
    if (X509_check_private_key(ca_cert_.get(), ca_key_.get()) != 1) {
        throw std::runtime_error("capif: the CA key does not match the CA certificate");
    }
    if (validity_.count() <= 0) {
        throw std::runtime_error("capif: certificate validity must be positive");
    }
}

tl::expected<std::string, std::string> CertIssuer::issue(const std::string& public_key_pem,
                                                         const std::string& common_name) const {
    auto key = parse_public_key(public_key_pem);
    if (!key.has_value()) {
        return tl::unexpected(key.error());
    }
    std::unique_ptr<X509, X509Free> cert(X509_new());
    if (cert == nullptr || X509_set_version(cert.get(), 2) != 1) {
        return tl::unexpected(openssl_error());
    }
    // A random 127-bit positive serial (RFC 5280 4.1.2.2: unique per CA, at most 20 octets).
    std::array<unsigned char, 16> serial_bytes{};
    if (RAND_bytes(serial_bytes.data(), static_cast<int>(serial_bytes.size())) != 1) {
        return tl::unexpected(openssl_error());
    }
    serial_bytes[0] &= 0x7F;
    std::unique_ptr<BIGNUM, BnFree> serial(
        BN_bin2bn(serial_bytes.data(), static_cast<int>(serial_bytes.size()), nullptr));
    if (serial == nullptr ||
        BN_to_ASN1_INTEGER(serial.get(), X509_get_serialNumber(cert.get())) == nullptr) {
        return tl::unexpected(openssl_error());
    }
    X509_NAME* subject = X509_get_subject_name(cert.get());
    if (X509_NAME_add_entry_by_NID(subject,
                                   NID_commonName,
                                   MBSTRING_UTF8,
                                   reinterpret_cast<const unsigned char*>(common_name.c_str()),
                                   -1,
                                   -1,
                                   0) != 1 ||
        X509_set_issuer_name(cert.get(), X509_get_subject_name(ca_cert_.get())) != 1 ||
        X509_gmtime_adj(X509_getm_notBefore(cert.get()), 0) == nullptr ||
        X509_gmtime_adj(X509_getm_notAfter(cert.get()),
                        static_cast<long>(validity_.count()) * 3600L) == nullptr ||
        X509_set_pubkey(cert.get(), key->get()) != 1) {
        return tl::unexpected(openssl_error());
    }
    const bool rsa = EVP_PKEY_is_a(key->get(), "RSA") == 1;
    if (!add_extension(cert.get(), ca_cert_.get(), NID_basic_constraints, "critical,CA:FALSE") ||
        !add_extension(cert.get(),
                       ca_cert_.get(),
                       NID_key_usage,
                       rsa ? "critical,digitalSignature,keyEncipherment"
                           : "critical,digitalSignature") ||
        !add_extension(cert.get(), ca_cert_.get(), NID_ext_key_usage, "clientAuth") ||
        !add_extension(cert.get(), ca_cert_.get(), NID_subject_key_identifier, "hash") ||
        !add_extension(cert.get(), ca_cert_.get(), NID_authority_key_identifier, "keyid")) {
        return tl::unexpected(openssl_error());
    }
    if (X509_sign(cert.get(), ca_key_.get(), EVP_sha256()) == 0) {
        return tl::unexpected(openssl_error());
    }
    std::unique_ptr<BIO, BioFree> out(BIO_new(BIO_s_mem()));
    if (out == nullptr || PEM_write_bio_X509(out.get(), cert.get()) != 1) {
        return tl::unexpected(openssl_error());
    }
    char* data = nullptr;
    const long len = BIO_get_mem_data(out.get(), &data);
    return std::string(data, static_cast<std::size_t>(len));
}

} // namespace capif
