#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json_fwd.hpp>

#include <string>
#include <tl/expected.hpp>

namespace ees {

// Who the phone at an address is, for one application server: Eees_UEIdentifier, TS 29.558 V19.8.0
// 5.4 (TS29558_Eees_UEIdentifier.yaml), from the NEF's 3gpp-ueid (TS 29.522 4.4.32.2).
class Identities {
public:
    // Without `nef_base` nobody is known.
    Identities(std::string nef_base,
               const std::string& nrf_base,
               const std::string& instance_id,
               const sbi_core::http2::TlsConfig& tls);

    // The GPSI of the phone at `address` (TS 29.571 IpAddr), which is only for `eas_id`. The
    // error: 404 (nobody known), 403 (the NEF does not allow it) or 503 (no answer).
    tl::expected<std::string, int> of(const nlohmann::json& address, const std::string& eas_id);

private:
    const std::string nef_base_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

} // namespace ees
