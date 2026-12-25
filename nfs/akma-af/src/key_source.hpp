#pragma once

// ADR-0906, N62: the KAF of a UE from the AAnF, Naanf_AKMA_ApplicationKey_Get (TS 33.535 6.2.1,
// TS 29.535 5.2.2.3, TS29535_Naanf_AKMA.yaml).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <tl/expected.hpp>

namespace akma_af {

struct AkmaContext {
    std::string password; // the KAF in Base64
    std::string supi;
    std::chrono::system_clock::time_point until;
};

// The AF_ID of TS 33.535 A.4: the FQDN and the Ua* protocol identifier of TS 33.220 H.3 for HTTP
// Digest in TLS, (0x01, 0x00, 0x01, yy, zz) with the connection's cipher suite.
std::string af_id(const std::string& fqdn, std::uint16_t cipher_suite);

class KeySource {
public:
    struct NoKey {
        bool refused = false; // the AAnF answered
        std::string why;
    };

    KeySource(std::string aanf_base,
              const std::string& nrf_base,
              const std::string& nf_instance_id,
              std::string fqdn,
              std::chrono::seconds keep,
              std::chrono::milliseconds timeout,
              sbi_core::http2::TlsConfig tls);

    // From the context kept for this A-KID, else from the AAnF.
    tl::expected<AkmaContext, NoKey> get(const std::string& a_kid, std::uint16_t cipher_suite);

private:
    const std::string aanf_base_;
    const std::string fqdn_;
    const std::chrono::seconds keep_;
    sbi_core::http2::Client client_;
    sbi_core::http2::Client token_client_;
    sbi_core::OAuth2Client token_;
    std::mutex mutex_;
    std::map<std::string, AkmaContext> contexts_; // by A-KID and AF_ID
};

} // namespace akma_af
