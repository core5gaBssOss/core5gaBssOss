#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "uas_core/service_level_aa.hpp"

namespace uas {

// The first request has the identity of the UAV and all that is known of it; the later ones of the
// same UUAA carry the UE's next payload only.
struct UavLogin {
    std::string gpsi;
    std::string device_id; // the CAA-level UAV ID, replaced when the USS gives another one
    std::string server_address;
    std::string notification_uri;
    std::optional<std::string> pei;
    std::optional<std::string> dnn;
    std::optional<nlohmann::json> snssai;   // TS 29.571 Snssai
    std::optional<nlohmann::json> location; // TS 29.571 UserLocation
    std::optional<nlohmann::json> ip;       // of the PDU session, TS 29.571 IpAddr
    bool begun = false;
};

// NoAnswer: nothing is known of the UAV, it may be tried again.
enum class UavLoginResult { GoesOn, Success, Failure, NoAnswer };

struct UavLoginStep {
    UavLoginResult result = UavLoginResult::NoAnswer;
    std::vector<AaPayload> payloads; // for the UE
    // Of a C2 authorization (TS 23.256 5.2.5.2). Asked for alone, `result` says the same.
    AaResult c2_result = AaResult::NoInformation;
    std::string authorized_id;      // the CAA-level UAV ID the USS has authorized
    std::string notify_corr_id;     // names this UUAA in the notices of the NEF
    std::string profile_index;      // DN Authorization Profile Index, for the PCF
    bool release_resources = false; // of a failure: the sessions for UAS services may go
};

// A notice of the NEF, TS 29.256 5.2.2.3.
struct UavNotice {
    enum class What { Reauthenticate, Update, Revoke };
    What what = What::Revoke;
    std::string gpsi, device_id, notify_corr_id;
    std::vector<AaPayload> payloads;
};
// The text of the error is for the ProblemDetails.
tl::expected<UavNotice, std::string> parse_uav_notice(const std::string& content_type,
                                                      const std::string& body);

// Nnef_Authentication_AuthenticateAuthorize, TS 29.256 V19.4.0 5.2.2.2
// (TS29256_Nnef_Authentication.yaml), as the AMF or the SMF asks it.
class UavAuthentication {
public:
    UavAuthentication(std::string nef_base,
                      const std::string& nrf_base,
                      const std::string& nf_instance_id,
                      std::string nf_type,
                      sbi_core::http2::TlsConfig tls,
                      std::chrono::milliseconds timeout);

    UavLoginStep next(UavLogin& login, const std::vector<AaPayload>& payloads);

private:
    const std::string nef_base_, nf_type_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
};

} // namespace uas
