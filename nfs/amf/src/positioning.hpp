#pragma once

// ADR-1114: ProvidePositioningInfo (TS 29.518 5.5.2.2, TS 23.273 6.1.1 steps 7 to 11): this AMF
// knows the cell of the phone and asks an LMF for the position. ProvideLocationInfo (5.5.2.3).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>

namespace amf {

struct Position {
    int status = 200;
    nlohmann::json body; // ProvidePosInfo
    std::string cause, detail;
};

// `request`: a RequestPosInfo whose form has been checked; `location`: the last NrLocation known
// of `supi`, from the time `since` on.
Position ask_lmf(sbi_core::http2::Client& client,
                 const std::string& nrf_base,
                 const std::string& amf_instance_id,
                 const std::string& supi,
                 const nlohmann::json& request,
                 const nlohmann::json& location,
                 std::optional<std::chrono::system_clock::time_point> since);

// A ProvideLocInfo with what the RequestLocInfo asks for and is known here.
nlohmann::json location_info(const nlohmann::json& request, const nlohmann::json& location);

} // namespace amf
