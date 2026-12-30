#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-0942: PDU_SESSION_TRAFFIC (TS 23.288 V19.8.0 6.20), whether the traffic of UEs in the PDU
// sessions of a DNN or slice is what the consumer expects there. Statistics only.
//
// Input: the usage reports of the UPF per flow (table 6.20.2-1). The UPF knows the flows it has a
// Packet Detection Rule for ("The assumption is that Traffic Descriptors are known", 6.20.1). All
// else is told as one volume without a description. A flow is the expected one if its description
// is the same text, but for spaces.
namespace nwdaf {

struct TrafficPeriod {
    std::chrono::system_clock::time_point from;
    std::chrono::system_clock::time_point to;
    std::optional<std::int64_t> max_objects;
};

// `asked`: the JSON of the EventFilter or the EventSubscription. One entry per UE, DNN and S-NSSAI.
std::vector<sbi_gen::PduSesTrafficInfo>
pdu_session_traffic(const std::vector<nlohmann::json>& usage,
                    const nlohmann::json& asked,
                    const std::vector<std::string>& supis,
                    const TrafficPeriod& period);

// The attribute that cannot be served, and why. "tgtUe" is the target's.
std::optional<std::pair<std::string, std::string>>
pdu_session_traffic_request_error(const nlohmann::json& asked,
                                  const std::optional<sbi_gen::TargetUeInformation>& target);

} // namespace nwdaf
