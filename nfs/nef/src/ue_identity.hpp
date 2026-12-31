#pragma once

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json_fwd.hpp>

#include <string>

#include "influence.hpp"

// ADR-1063: who the phone at an address is, for one application function (TS 23.502 4.15.10,
// TS 29.522 4.4.32.2).
namespace nef {

// The query for Nbsf_Management_Discovery. Empty: the request names no address.
std::string binding_query(const nlohmann::json& ue_id_req);
// The query for Nudm_SDM GetSupiOrGpsi, which says for whom the identifier is.
std::string identifier_query(const nlohmann::json& ue_id_req);

// The answer to a UeIdReq of an AF that is allowed to ask.
sbi_core::http2::Response af_specific_ue_id(influence::Broker& core,
                                            const std::string& bsf_base_url,
                                            const std::string& udm_base_url,
                                            const nlohmann::json& ue_id_req);

} // namespace nef
