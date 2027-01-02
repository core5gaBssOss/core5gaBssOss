#pragma once

// The apiRoots at which the NRF says that a service is offered (Nnrf_NFDiscovery, TS 29.510 5.3).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/nf_service.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace sbi_core::nrf {

// `instance` empty: of every NF of the type. Nothing: the NRF named none or did not answer.
inline std::vector<std::string> service_roots(http2::Client& client,
                                              const std::string& nrf_base,
                                              const std::string& requester_type,
                                              const std::string& target_type,
                                              const std::string& service,
                                              const std::string& instance = {}) {
    http2::ClientRequest request;
    request.method = "GET";
    request.url = nrf_base + "/nnrf-disc/v1/nf-instances?target-nf-type=" + target_type +
                  "&requester-nf-type=" + requester_type + "&service-names=" + service +
                  (instance.empty() ? "" : "&target-nf-instance-id=" + instance);
    const auto found = client.send(request);
    const auto search = found.has_value() && found->status == 200
                            ? nlohmann::json::parse(found->body, nullptr, false)
                            : nlohmann::json();
    std::vector<std::string> out;
    if (!search.is_object()) {
        return out;
    }
    for (const auto& profile : search.value("nfInstances", nlohmann::json::array())) {
        for (const char* key : {"nfServiceList", "nfServices"}) {
            for (const auto& one : profile.value(key, nlohmann::json::array())) {
                if (one.value("serviceName", "") == service) {
                    if (auto root = service_api_root(profile, one)) {
                        out.push_back(std::move(*root));
                    }
                }
            }
        }
    }
    return out;
}

} // namespace sbi_core::nrf
