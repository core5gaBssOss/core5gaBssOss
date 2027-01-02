#pragma once

#include <openssl/evp.h>
#include <openssl/x509.h>

#include "data_channel/certificate.hpp"

namespace data_channel {

struct Certificate::Keys {
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{nullptr, EVP_PKEY_free};
    std::unique_ptr<X509, decltype(&X509_free)> certificate{nullptr, X509_free};
};

// As RFC 8122 5 and TS 29.571 write it; empty: no such algorithm. MD5 and SHA-1 are not taken.
std::string fingerprint_of(const X509* certificate, const std::string& algorithm);

} // namespace data_channel
