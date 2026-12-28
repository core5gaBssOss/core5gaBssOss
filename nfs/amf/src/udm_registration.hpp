#pragma once

// ADR-0896: the AMF registers itself at the UDM as the one that serves a UE, Nudm_UECM of N8 (TS
// 23.502 4.2.2.2.2 step 14a, TS 29.503 5.3.2.2.2 and 5.3.2.2.3), and purges that when the UE has
// deregistered (5.3.2.4.2 and 5.3.2.4.3). The UDM then knows the AMF, and tells it when the UE is
// no longer its own (5.3.2.3.2).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tl/expected.hpp>

#include "access.hpp"

namespace amf {

// The `udm_registration` setting.
struct UdmRegistrationSettings {
    bool enabled = false;
    bool reject_unanswered = false; // `no_answer`: "allow" or "reject"
    std::chrono::milliseconds timeout{3000};
    // T3522 (TS 24.501 table 10.2.2): how long a DEREGISTRATION REQUEST waits for its ACCEPT.
    std::chrono::milliseconds t3522{6000};
};

tl::expected<UdmRegistrationSettings, std::string>
parse_udm_registration(const nlohmann::json& setting);

struct UdmRegistrationRequest {
    std::string supi;
    Access access = Access::ThreeGpp;
    std::string rat_type; // empty: NR
    std::optional<std::string> pei;
    std::string dereg_callback_uri;
    bool initial = true; // false: it comes from another AMF (ADR-0903)
    std::string amf_instance_id;
    nlohmann::json guami;
    bool ims_voice_over_ps = false;
};

// Amf3GppAccessRegistration or AmfNon3GppAccessRegistration of an initial registration.
nlohmann::json udm_registration_body(const UdmRegistrationRequest& request);

// The 5GMM cause for the UE when the UDM refuses (TS 29.524 table 4.4.2.2-1). None: the answer does
// not refuse the UE, it says nothing about it.
std::optional<std::uint8_t>
udm_refusal_cause(int status, std::string_view problem_cause, Access access);

// TS 29.571 Guami, with the AMF ID of TS 23.003 2.10.1.
nlohmann::json guami_json(std::string_view mcc,
                          std::string_view mnc,
                          std::uint8_t region_id,
                          std::uint16_t set_id,
                          std::uint8_t pointer);

// What the AMF does when the UDM says the UE is no longer its own, by the reason (TS 29.503
// 6.2.6.3.x DeregistrationReason).
struct NetworkDeregistrationAction {
    bool tell_ue = false; // DEREGISTRATION REQUEST (TS 24.501 5.5.2.3)
    bool re_register = false;
    bool release_sessions = false; // not when another AMF or the EPS goes on with them
};
inline constexpr const char* kSilentPhone = "not reachable for too long"; // ADR-0960
NetworkDeregistrationAction network_deregistration_action(std::string_view reason);

class UdmRegistration {
public:
    UdmRegistration(UdmRegistrationSettings settings,
                    std::string udm_base,
                    const std::string& nrf_base,
                    std::string amf_instance_id,
                    nlohmann::json guami,
                    bool ims_voice_over_ps,
                    sbi_core::http2::TlsConfig tls);

    // Fills in what is the same for every UE. Returns the 5GMM cause to reject the registration
    // with; none when it goes on.
    std::optional<std::uint8_t> register_amf(UdmRegistrationRequest request);
    // The AMF has no UE context any more. Tried twice; what fails is logged.
    void purge(const std::string& supi, Access access);

    const UdmRegistrationSettings& settings() const { return settings_; }

private:
    tl::expected<sbi_core::http2::ClientResponse, std::string> send(const char* method,
                                                                    const char* content_type,
                                                                    const std::string& supi,
                                                                    Access access,
                                                                    const nlohmann::json& body);

    const UdmRegistrationSettings settings_;
    const std::string udm_base_;
    const std::string amf_instance_id_;
    const nlohmann::json guami_;
    const bool ims_voice_over_ps_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
};

} // namespace amf
