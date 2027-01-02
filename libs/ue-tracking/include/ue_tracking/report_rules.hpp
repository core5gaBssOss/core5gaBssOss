#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <tl/expected.hpp>

namespace ue_tracking {

using Clock = std::chrono::system_clock;

// When a subscription is told something: ReportingInformation (TS29523_Npcf_EventExposure.yaml),
// which the SEAL and ADAE servers of TS 29.549 take as their reporting requirements.
struct Rules {
    bool at_once = false; // immRep: in the answer to the subscription
    enum class When { Change, Once, Period } when = When::Change;
    std::chrono::seconds period{0};
    std::int64_t most = 0; // notifications; 0: no end
    std::optional<Clock::time_point> until;
};
// `reporting`: null, or a ReportingInformation. The error says what cannot be used.
tl::expected<Rules, std::string> parse_rules(const nlohmann::json& reporting);

} // namespace ue_tracking
