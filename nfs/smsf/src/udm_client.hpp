#pragma once
// The SMSF as a consumer of the UDM on N21 (ADR-0845; TS 23.502 4.13.3.1 steps 7a-7c, 4.13.3.2):
//
//   Nudm_UECM_Registration    PUT    /nudm-uecm/v1/{supi}/registrations/smsf-3gpp-access
//   Nudm_UECM_Deregistration  DELETE    (or .../smsf-non-3gpp-access for NON_3GPP_ACCESS)
//   Nudm_SDM_Get              GET    /nudm-sdm/v2/{supi}/sms-mng-data
//
// Shapes: TS29503_Nudm_UECM.yaml SmsfRegistration, TS29503_Nudm_SDM.yaml
// SmsManagementSubscriptionData. The access token of each API comes from the SMSF's default token
// source (ADR-0499).
//
// Disclosed: one UDM (udm_base_url), no discovery through the NRF (step 6). No Nudm_SDM_Subscribe
// (step 7c): this project's UDM sends no notification when subscription data changes, so a changed
// SMS subscription counts from the UE's next activation.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <tl/expected.hpp>

namespace smsf {

struct UdmClientConfig {
    std::string base_url;
    std::string smsf_instance_id;
    nlohmann::json plmn_id; // PlmnId {mcc, mnc}
};

// The answer Nsmsf_SMService_Activate gives when the UDM refuses or fails (TS 29.540 5.2.2.2.2
// step 2d, table 6.1.7.3-1).
struct UdmRefusal {
    int status = 500;
    std::string cause;
    std::string detail;
};

class UdmClient {
public:
    UdmClient(UdmClientConfig config, sbi_core::http2::TlsConfig tls);

    tl::expected<void, UdmRefusal> register_smsf(const std::string& supi,
                                                 const std::string& access_type);
    // True when the UDM no longer holds the registration (204, or 404: it had none).
    bool deregister_smsf(const std::string& supi, const std::string& access_type);
    // nullopt: the UDM has no SMS Management Subscription data for the user (404 DATA_NOT_FOUND).
    tl::expected<std::optional<nlohmann::json>, UdmRefusal>
    sms_management_data(const std::string& supi);

private:
    std::string registration_url(const std::string& supi, const std::string& access_type) const;

    UdmClientConfig config_;
    sbi_core::http2::Client client_;
};

} // namespace smsf
