#pragma once

// ADR-0901: the PDU session status event of Nudm_EventExposure is detected by the SMF. The UDM
// forwards the subscription (TS 29.503 5.5.2.2, TS 23.502 4.15.3.2.3 step 3c) with the notification
// address of its consumer, and the SMF reports there directly.

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

namespace udm {

// The NsmfEventExposure (TS 29.508) for `subscription` (EeSubscription) of the UE `supi`; nothing
// when it does not monitor PDN_CONNECTIVITY_STATUS.
std::optional<nlohmann::json> smf_subscription(const nlohmann::json& subscription,
                                               const std::string& supi,
                                               const std::string& udm_instance_id);

// ADR-1064, TS 23.502 4.15.3.2.1: the AmfEventSubscription (TS 29.518) for where the phone is; the
// AMF reports to the consumer itself. nullopt when `subscription` does not ask for that.
std::optional<nlohmann::json> amf_subscription(const nlohmann::json& subscription,
                                               const std::string& supi,
                                               const std::string& udm_instance_id);
// The MonitoringReports of `subscription` for the reports in the answer of an AMF.
nlohmann::json location_reports(const nlohmann::json& subscription, const nlohmann::json& answer);

} // namespace udm
