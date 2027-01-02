#pragma once

// ADR-1104: who the other end of a data channel, or of MDC1 and MDC2, is: the session description
// or the API names the fingerprint of its certificate (RFC 8122).

#include <memory>
#include <string>
#include <vector>

struct ssl_ctx_st; // of OpenSSL
struct ssl_st;

namespace data_channel {

// A key and a certificate that it signs itself, made for this run: the SDP has its fingerprint.
class Certificate {
public:
    Certificate(); // throws std::runtime_error
    ~Certificate();
    Certificate(const Certificate&) = delete;
    Certificate& operator=(const Certificate&) = delete;
    const std::string& fingerprint() const { return fingerprint_; } // "SHA-256 AB:CD:..."
    void use_in(ssl_ctx_st* context) const; // also for TLS. Throws std::runtime_error

private:
    struct Keys;
    std::unique_ptr<Keys> keys_;
    std::string fingerprint_;
};

// Whether the other end of `connection` has a certificate with one of these fingerprints, each with
// SHA-256, SHA-384 or SHA-512 (RFC 8122).
bool is_known(const ssl_st* connection, const std::vector<std::string>& fingerprints);

} // namespace data_channel
