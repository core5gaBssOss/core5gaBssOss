#include "serving_amf.hpp"

#include "sbi_core/nf_service.hpp"
#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <optional>
#include <utility>

namespace pcf {

using nlohmann::json;

ServingAmf::ServingAmf(std::string nrf_base_url, std::string configured, Send send)
    : nrf_base_url_(std::move(nrf_base_url)), configured_(std::move(configured)),
      send_(std::move(send)) {}

std::string ServingAmf::at(const std::string& nf_instance_id) {
    using Clock = std::chrono::steady_clock;
    constexpr int kMostSeconds = 300;
    if (nf_instance_id.empty()) {
        return configured_;
    }
    {
        const std::lock_guard lock(mutex_);
        std::erase_if(known_, [](const auto& amf) { return amf.second.until <= Clock::now(); });
        if (const auto it = known_.find(nf_instance_id); it != known_.end()) {
            return it->second.api_root;
        }
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = nrf_base_url_ +
              "/nnrf-disc/v1/nf-instances?target-nf-type=AMF&requester-nf-type=PCF"
              "&service-names=namf-comm&target-nf-instance-id=" +
              sbi_core::uri::encode_query_value(nf_instance_id);
    const auto resp = send_(req);
    std::optional<std::string> root;
    int valid = kMostSeconds;
    if (resp.has_value() && resp->status == 200) {
        try {
            const auto answer = json::parse(resp->body);
            valid = std::clamp(answer.value("validityPeriod", kMostSeconds), 1, kMostSeconds);
            for (const auto& profile : answer.at("nfInstances")) {
                for (const char* list : {"nfServiceList", "nfServices"}) {
                    for (const auto& service : profile.value(list, json::array())) {
                        if (!root.has_value() && service.value("serviceName", "") == "namf-comm") {
                            root = sbi_core::nrf::service_api_root(profile, service);
                        }
                    }
                }
            }
        } catch (const json::exception& e) {
            spdlog::warn("pcf: an unreadable answer of the NRF about an AMF: {}", e.what());
        }
    }
    if (!root.has_value()) {
        spdlog::warn("pcf: the NRF does not say where AMF {} is; the configured one is used",
                     nf_instance_id);
        return configured_;
    }
    const std::lock_guard lock(mutex_);
    known_[nf_instance_id] = {*root, Clock::now() + std::chrono::seconds(valid)};
    return *root;
}

} // namespace pcf
