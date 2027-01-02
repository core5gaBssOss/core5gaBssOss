#include "discovery.hpp"

#include "sbi_core/nf_service.hpp"

#include <spdlog/spdlog.h>

namespace nef {

using nlohmann::json;

std::vector<std::string> service_roots(const MbsTmgis::Send& send,
                                       const std::string& nrf_base,
                                       const std::string& nf_type,
                                       const std::string& service,
                                       const std::string& instance) {
    const auto found = send("GET",
                            nrf_base + "/nnrf-disc/v1/nf-instances?target-nf-type=" + nf_type +
                                "&requester-nf-type=NEF&service-names=" + service +
                                (instance.empty() ? "" : "&target-nf-instance-id=" + instance),
                            "");
    const auto search = found.has_value() && found->status == 200
                            ? json::parse(found->body, nullptr, false)
                            : json();
    std::vector<std::string> out;
    if (search.is_object()) {
        for (const auto& profile : search.value("nfInstances", json::array())) {
            for (const char* key : {"nfServiceList", "nfServices"}) {
                for (const auto& one : profile.value(key, json::array())) {
                    if (one.value("serviceName", "") == service) {
                        if (auto root = sbi_core::nrf::service_api_root(profile, one)) {
                            out.push_back(std::move(*root));
                        }
                    }
                }
            }
        }
    }
    if (out.empty()) {
        spdlog::warn("nef: the NRF named no {} (status={})", nf_type, found ? found->status : 0);
    }
    return out;
}

} // namespace nef
