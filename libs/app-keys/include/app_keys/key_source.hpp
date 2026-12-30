#pragma once

// ADR-0906, N62: the KAF of a UE from the AAnF, Naanf_AKMA_ApplicationKey_Get (TS 33.535 6.2.1,
// TS 29.535 5.2.2.3, TS29535_Naanf_AKMA.yaml).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <tl/expected.hpp>

namespace app_keys {

struct PhoneContext {
    std::array<std::uint8_t, 32> key{}; // the KAF, or the Ks_NAF of GBA
    std::string supi;                   // or, when the AAnF tells this application that instead:
    std::string gpsi;
    std::chrono::system_clock::time_point until;
    // Of one connection, from the PhoneListener:
    std::string id{};        // the A-KID or B-TID it came with
    std::string address{};   // the IP address it called from
    std::string path{};      // what it called, or what is called at the device; empty: "/"
    unsigned short port = 0; // to call it at; 0: the one of the settings
};

// The key as the password of HTTP Digest, in Base64 (TS 33.222 5.3, TS 33.535 B.1.2.2).
std::string password_of(const PhoneContext& context);

// Ua* protocol identifiers of TS 33.220 H.3, in hexadecimal. HTTP Digest in TLS: (0x01, 0x00, 0x01,
// yy, zz) with the connection's cipher suite.
std::string digest_protocol(std::uint16_t cipher_suite);
// TLS 1.3 with the key as its external PSK, "( 0x01,0x00,0x00,0x00,0x07 )".
inline constexpr const char* kTls13PskProtocol = "0100000007";

// The AF_ID of TS 33.535 A.4: the FQDN and the protocol identifier.
std::string af_id(const std::string& fqdn, const std::string& protocol);

class KeySource {
public:
    // Which identity of the UE this AF needs. The AAnF gives one of them (TS 33.535 6.2.1): the
    // GPSI to those in its `gpsi_af_fqdns`.
    enum class Identity { Supi, Gpsi };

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
              sbi_core::http2::TlsConfig tls,
              Identity identity = Identity::Supi);

    // From the context kept for this A-KID, else from the AAnF.
    tl::expected<PhoneContext, NoKey> get(const std::string& a_kid, const std::string& protocol);

private:
    const std::string aanf_base_;
    const std::string fqdn_;
    const std::chrono::seconds keep_;
    const Identity identity_;
    sbi_core::http2::Client client_;
    sbi_core::http2::Client token_client_;
    sbi_core::OAuth2Client token_;
    std::mutex mutex_;
    std::map<std::string, PhoneContext> contexts_; // by A-KID and AF_ID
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
    tl::expected<PhoneContext, KeySource::NoKey> get(const std::string& b_tid,
                                                     const std::string& protocol);

private:
    tl::expected<std::string, KeySource::NoKey> ask(const std::string& operation,
                                                    const std::string& body);
    void keep(const std::string& name, const PhoneContext& context);

    const std::string bsf_base_;
    const std::string fqdn_;
    const std::chrono::seconds keep_;
    sbi_core::http2::Client client_;
    sbi_core::http2::Client token_client_;
    sbi_core::OAuth2Client token_;
    std::mutex mutex_;
    std::map<std::string, PhoneContext> contexts_; // by B-TID or P-TID, and protocol
};

} // namespace app_keys
