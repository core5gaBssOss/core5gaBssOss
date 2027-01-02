#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "qos_sustainability.hpp"

// ADR-1086: E2E_DATA_VOL_TRANS_TIME (TS 23.288 V19.8.0 6.18), how long a given volume takes to or
// from a phone. Statistics only.
//
// "the NWDAF uses mainly the Data Volume [...] and the Average DL/UL UE throughput in gNB of the
// NG-RAN serving the UE" (6.18.2). The cell of the phone is from the AMF's location reports, its
// throughput from the OAM records (ADR-0741). What the way from the UPF to the application adds is
// not known here and not in the result.
namespace nwdaf {

// `asked`: the JSON of the EventFilter or the EventSubscription. `locations`:
// AmfEventNotifications. `oam_records`: of kOamPmSource. Nothing if no phone of the area has a
// throughput in the period.
std::vector<sbi_gen::E2eDataVolTransTimeInfo>
transfer_time(const std::vector<nlohmann::json>& locations,
              const std::vector<nlohmann::json>& oam_records,
              const std::vector<OamCell>& cells,
              const nlohmann::json& asked,
              const std::optional<sbi_gen::TargetUeInformation>& target,
              std::chrono::system_clock::time_point from,
              std::chrono::system_clock::time_point to);

// The attribute that cannot be served, and why. "tgtUe" is the target's.
std::optional<std::pair<std::string, std::string>>
transfer_time_request_error(const nlohmann::json& asked,
                            const std::optional<sbi_gen::TargetUeInformation>& target);

} // namespace nwdaf
