#pragma once

#include <openssl/evp.h>
#include <openssl/x509.h>

#include <chrono>
#include <memory>
#include <string>
#include <tl/expected.hpp>

// ADR-0794. The CAPIF core function's certificate issuer (TS 33.122 6.1 steps 4-5): it signs the
// API invoker's generic client certificate ("apiInvokerCertificate", subject CN = API invoker ID,
// TS 29.222 table 8.4.4.2.3-1) and an API provider domain function's ("apiProvCert") from the
// public key the request carries ("apiInvokerPublicKey", "apiProvPubKey").
//
// TS 29.222 and TS 33.122 give those attributes as plain strings and define no encoding. This
// implementation reads the key as a PEM SubjectPublicKeyInfo ("-----BEGIN PUBLIC KEY-----", EC
// P-256 or RSA of at least 2048 bits) and returns the certificate as PEM -- a deployment choice,
// disclosed in ADR-0794, not a 3GPP-defined format. The structure of the PKI is out of scope of
// TS 33.122 (6.3.1.1); the CA key and certificate come from configured paths.
namespace capif {

struct EvpPkeyFree {
    void operator()(EVP_PKEY* k) const { EVP_PKEY_free(k); }
};
struct X509Free {
    void operator()(X509* c) const { X509_free(c); }
};

class CertIssuer {
public:
    // Throws std::runtime_error when the CA certificate or key cannot be read or do not match.
    CertIssuer(const std::string& ca_cert_path,
               const std::string& ca_key_path,
               std::chrono::hours validity);

    // A PEM X.509 v3 end-entity certificate for `public_key_pem` with subject CN `common_name`,
    // signed with SHA-256 by the CA: basicConstraints CA:FALSE, keyUsage digitalSignature (and
    // keyEncipherment for RSA), extendedKeyUsage clientAuth. The error says why the key was not
    // accepted (not PEM SubjectPublicKeyInfo, unsupported type or size) or what failed.
    [[nodiscard]] tl::expected<std::string, std::string>
    issue(const std::string& public_key_pem, const std::string& common_name) const;

private:
    std::unique_ptr<X509, X509Free> ca_cert_;
    std::unique_ptr<EVP_PKEY, EvpPkeyFree> ca_key_;
    std::chrono::hours validity_;
};

// The checks issue() applies to a public key, without signing: the parsed key, or why it is not
// accepted. Exposed for the request handlers' validation and for tests.
[[nodiscard]] tl::expected<std::unique_ptr<EVP_PKEY, EvpPkeyFree>, std::string>
parse_public_key(const std::string& public_key_pem);

} // namespace capif
