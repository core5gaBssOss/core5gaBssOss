#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "aka_crypto/kdf.hpp"
#include "stores.hpp"

namespace ausf {

// ADR-0908: a primary authentication whose EAP server is the AAA server of a credentials holder
// (TS 33.501 V19.7.0 I.2.2.2.2). Between the AMF and the NSSAAF, Nnssaaf_AIW of TS 29.526 5.3
// (N83).
class ExternalLogins {
public:
    ExternalLogins(std::string nssaaf_base,
                   std::string udm_base,
                   std::string own_id,
                   const sbi_core::http2::TlsConfig& tls,
                   const std::string& nrf_base,
                   sbi_core::OAuth2Client& udm_oauth);

    struct Begun {
        std::string id;        // the NSSAAF's authCtxId
        std::string eap;       // the first EAP request, base64
        std::string auth_type; // AuthType, by the EAP method the AAA server asks for
    };
    tl::expected<Begun, sbi_core::http2::Response> begin(const std::string& supi) const;

    struct Step {
        std::string eap; // base64
        bool ended = false;
        std::optional<aka_crypto::Kausf> kausf; // when the UE is authenticated
        std::string supi;                       // who it is, then
    };
    // `eap`: the UE's EAP response, base64.
    tl::expected<Step, sbi_core::http2::Response> go_on(const AuthContext& login,
                                                        const std::string& eap) const;

private:
    // Step 11: whether this network has a subscription of the SUPI. Nothing when it has.
    std::optional<sbi_core::http2::Response>
    refused_by_udm(const std::string& supi, const std::string& serving_network_name) const;

    const std::string nssaaf_base_, udm_base_, own_id_;
    mutable sbi_core::http2::Client client_;
    mutable sbi_core::OAuth2Client nssaaf_oauth_;
    sbi_core::OAuth2Client& udm_oauth_;
};

} // namespace ausf
