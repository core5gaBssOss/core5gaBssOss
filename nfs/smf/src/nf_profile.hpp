#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>

namespace smf {

// The NFProfile this SMF registers (TS 29.510 6.1.6.2.2, 6.1.6.2.3, 6.1.6.2.12;
// TS29510_Nnrf_NFManagement.yaml NFProfile, NFService, SmfInfo), ADR-0869. `served_slices` is the
// configuration: [{"sNssai": Snssai, "dnns": ["internet", ...]}]. Empty: the profile names no
// slice, and this SMF is found for any slice and DNN. `served_tais`: Tai items, its service area
// (ADR-0922); empty: the whole network. SmfInfo needs a slice, so without one there is no area.
nlohmann::json nf_profile(const std::string& nf_instance_id,
                          const std::string& ipv4,
                          std::uint16_t port,
                          int heartbeat_seconds,
                          const nlohmann::json& served_slices,
                          const nlohmann::json& served_tais = nlohmann::json::array());

} // namespace smf
