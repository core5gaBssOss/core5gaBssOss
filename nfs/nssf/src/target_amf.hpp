#pragma once

// The AMFs that can serve a phone with its Allowed NSSAI: targetAmfSet or candidateAmfList of a
// registration's 200 (TS 29.531 5.2.2.2.2 step 2a, TS 23.501 5.15.5.2.1). ADR-0931.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

namespace nssf {

struct ServingAmf {
    std::string nf_id;   // empty: only the set is known
    std::string amf_set; // "<MCC>-<MNC>-<region>-<set>", empty: not known
    std::optional<std::vector<nlohmann::json>> slices; // ExtSnssai; nullopt: any slice
};

// From the setting `amf_sets` of each of `network_slices`.
std::vector<ServingAmf> configured_amfs(const nlohmann::json& network_slices);
// From the NssaiAvailabilityInfo of each AMF, for this TAI (absent: anywhere).
std::vector<ServingAmf>
reporting_amfs(const std::vector<std::pair<std::string, nlohmann::json>>& records,
               const std::optional<sbi_gen::Tai_CommonData>& tai);
// From the NF profiles of a SearchResult.
std::vector<ServingAmf> discovered_amfs(const nlohmann::json& search_result);

// Names the AMF set, or the AMFs where no set is known, that serve most of the allowed S-NSSAIs;
// the requesting AMF and its set come first among equals. One AMF has to serve the phone, so an
// S-NSSAI that this choice does not serve is rejected in the TA. False: none serves any of them.
bool name_target_amf(sbi_gen::AuthorizedNetworkSliceInfo& info,
                     const std::vector<ServingAmf>& amfs,
                     const std::string& requester);

// The AMFs in the NRF, asked again after ten seconds.
class AmfDirectory {
public:
    using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        const sbi_core::http2::ClientRequest&)>;
    AmfDirectory(std::string nrf_disc_api_uri, std::string nf_instance_id, Send send);

    // nullopt: the NRF does not answer, and nothing from the last five minutes is known.
    std::optional<std::vector<ServingAmf>> find(const std::optional<sbi_gen::Tai_CommonData>& tai);

private:
    struct Known {
        std::vector<ServingAmf> amfs;
        std::chrono::steady_clock::time_point at;
    };
    std::string nrf_;
    std::string own_id_;
    Send send_;
    std::mutex mutex_;
    std::unordered_map<std::string, Known> known_;
};

} // namespace nssf
