#pragma once

#include <string>
#include <vector>

#include "mbs_tmgi.hpp"

namespace nef {

// The apiRoots of `service` at the NFs of `nf_type` that the NRF names.
std::vector<std::string> service_roots(const MbsTmgis::Send& send,
                                       const std::string& nrf_base,
                                       const std::string& nf_type,
                                       const std::string& service,
                                       const std::string& instance = {}); // only of this one

} // namespace nef
