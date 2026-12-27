#pragma once

#include "sbi_core/roaming.hpp"

#include <nlohmann/json.hpp>

#include <string>

namespace nssf {

// N31 (ADR-0916), TS 23.502 4.3.2.2.3.3 steps 2 to 4, TS 29.531 5.2.2.2.3: the slice of a home
// routed session in the subscriber's network. `session` is the AMF's SliceInfoForPDUSession.
// The home NSSF's answer, with the NRF there, goes to the AMF as it is.
sbi_core::http2::Response ask_home_nssf(const sbi_core::roaming::Settings& networks,
                                        sbi_core::roaming::PartnerClient& home_nssfs,
                                        const nlohmann::json& home_plmn,
                                        const nlohmann::json& session,
                                        const std::string& nf_instance_id);

} // namespace nssf
