#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "nssai.hpp"

namespace amf {

// ADR-0907: the `slice_authentication` setting (TS 23.501 5.15.10, N58).
struct SliceAuthenticationSettings {
    bool enabled = false;
    // T3575 and T3555 (TS 24.501 table 10.2.2): each message goes out five times at most.
    std::chrono::milliseconds t3575{15000};
    std::chrono::milliseconds t3555{6000};
    std::chrono::milliseconds timeout{20000}; // of the NSSAAF, which waits for the AAA server
    std::chrono::seconds retry{60};           // after the AAA server did not answer
};

tl::expected<SliceAuthenticationSettings, std::string>
parse_slice_authentication(const nlohmann::json& setting);

struct SliceLogin { // of one UE for one slice, at the NSSAAF
    std::string gpsi;
    ngap::SNssaiBytes slice;
    std::string context_uri; // empty before the first message
};

// NoAnswer: nothing is known of the UE, it may be tried again.
enum class SliceLoginResult { GoesOn, Success, Failure, NoAnswer };

struct SliceLoginStep {
    SliceLoginResult result = SliceLoginResult::NoAnswer;
    std::vector<std::uint8_t> eap; // for the UE
};

// EAP Request/Identity (RFC 3748 5.1), which the AMF asks itself (TS 23.502 4.2.9.2 step 2).
std::vector<std::uint8_t> eap_identity_request();

// Nnssaaf_NSSAA_Authenticate, TS 29.526 5.2.2.2.
class SliceAuthentication {
public:
    SliceAuthentication(SliceAuthenticationSettings settings,
                        std::string nssaaf_base,
                        const std::string& nrf_base,
                        std::string amf_instance_id,
                        sbi_core::http2::TlsConfig tls);

    const SliceAuthenticationSettings& settings() const { return settings_; }

    // `eap`: the UE's EAP response.
    SliceLoginStep next(SliceLogin& login, const std::vector<std::uint8_t>& eap);

private:
    const SliceAuthenticationSettings settings_;
    const std::string nssaaf_base_, amf_instance_id_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
};

} // namespace amf
