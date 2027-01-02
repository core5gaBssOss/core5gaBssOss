#include "mf_client.hpp"

#include "sbi_core/nf_service.hpp"

#include <spdlog/spdlog.h>

#include <chrono>

namespace imsas {

using nlohmann::json;
namespace http2 = sbi_core::http2;

MfClient::MfClient(http2::TlsConfig tls, Settings settings)
    : client_(std::move(tls)), settings_(std::move(settings)) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

std::optional<std::string> MfClient::read(const json& search_result) {
    if (!search_result.is_object()) {
        return std::nullopt;
    }
    for (const auto& profile : search_result.value("nfInstances", json::array())) {
        for (const char* list : {"nfServiceList", "nfServices"}) {
            for (const auto& service : profile.value(list, json::array())) {
                if (service.value("serviceName", "") == "nmf-mrm") {
                    return sbi_core::nrf::service_api_root(profile, service);
                }
            }
        }
    }
    return std::nullopt;
}

std::optional<std::string> MfClient::root() {
    if (!settings_.mf_base.empty()) {
        return settings_.mf_base;
    }
    http2::ClientRequest req;
    req.method = "GET";
    req.url = settings_.nrf_base + "/nnrf-disc/v1/nf-instances?target-nf-type=MF"
                                   "&requester-nf-type=IMS_AS&service-names=nmf-mrm";
    const auto resp = client_.send(req);
    const auto found = resp.has_value() && resp->status == 200
                           ? read(json::parse(resp->body, nullptr, false))
                           : std::nullopt;
    if (!found) {
        spdlog::warn("imsas: the NRF names no MF");
    }
    return found;
}

std::optional<Sessions::Answer>
MfClient::send(const std::string& method, const std::string& where, const json& body) {
    http2::ClientRequest req;
    req.method = method;
    req.url = where;
    if (where.starts_with('/')) {
        const auto base = root();
        if (!base) {
            return std::nullopt;
        }
        req.url = *base + "/nmf-mrm/v1" + where;
    }
    if (!body.is_null()) {
        req.headers.emplace("content-type",
                            method == "PATCH" ? "application/json-patch+json" : "application/json");
        req.body = body.dump();
    }
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::warn("imsas: MF: {}", resp.error());
        return std::nullopt;
    }
    Sessions::Answer out{.status = static_cast<int>(resp->status),
                         .body = json::parse(resp->body, nullptr, false)};
    if (const auto at = resp->headers.find("location"); at != resp->headers.end()) {
        out.location = at->second;
    }
    return out;
}

} // namespace imsas
