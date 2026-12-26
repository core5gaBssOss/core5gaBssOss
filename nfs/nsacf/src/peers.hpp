#pragma once

#include "sbi_core/http2_client.hpp"

#include <string>

#include "hierarchy.hpp"

namespace nsacf {

// Other NSACFs and the NRF over SBI (TS29536_Nnsacf_NSAC.yaml,
// TS29536_Nnsacf_SliceEventExposure.yaml, TS29510_Nnrf_NFDiscovery.yaml). `client` must outlive the
// result.
Peers sbi_peers(sbi_core::http2::Client& client,
                const std::string& nrf_base_url,
                const std::string& instance_id,
                const std::string& service_area);

} // namespace nsacf
