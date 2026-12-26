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
    std::string password; // the KAF, or the Ks_NAF of GBA, in Base64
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
        bool renew = false;   // the BSF has no such key: the UE has to bootstrap again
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

// ADR-0911, N66: this AF as a NAF of GBA. The key Ks_NAF of a UE from the GBA BSF,
// Nbsp_GBA_BootstrapInfo (TS 33.220 4.5.3, TS 29.309 5.2.2.2, TS29309_Nbsp_GBA.yaml). The NAF_Id is
// made as the AF_ID is (TS 33.220 H.3, TS 33.222 5.3).
class GbaKeySource {
public:
    GbaKeySource(std::string bsf_base,
                 const std::string& nrf_base,
                 const std::string& nf_instance_id,
                 std::string fqdn,
                 std::chrono::seconds keep,
                 std::chrono::milliseconds timeout,
                 sbi_core::http2::TlsConfig tls);

    // N67, this AF as a Push-NAF (Nbsp_GBA_PushInfo, TS 33.223 5.1): a key for a phone that did not
    // ask for one. The GBA Push Information goes to the phone by any way there is; with it the
    // phone derives the key and signs in, its user name being the P-TID in there.
    struct Pushed {
        std::string push_info; // hexadecimal
        std::chrono::system_clock::time_point until;
    };
    tl::expected<Pushed, KeySource::NoKey> push(const std::string& msisdn,
                                                std::chrono::seconds lifetime);

    // From the context kept for this B-TID or P-TID, else from the BSF.
    tl::expected<AkmaContext, KeySource::NoKey> get(const std::string& b_tid,
                                                    std::uint16_t cipher_suite);

private:
    tl::expected<std::string, KeySource::NoKey> ask(const std::string& operation,
                                                    const std::string& body);
    void keep(const std::string& name, const AkmaContext& context);

    const std::string bsf_base_;
    const std::string fqdn_;
    const std::chrono::seconds keep_;
    sbi_core::http2::Client client_;
    sbi_core::http2::Client token_client_;
    sbi_core::OAuth2Client token_;
    std::mutex mutex_;
    std::map<std::string, AkmaContext> contexts_; // by B-TID or P-TID, and cipher suite
};

} // namespace akma_af
