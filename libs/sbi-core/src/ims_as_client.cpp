#include "sbi_core/ims_as_client.hpp"

#include "sbi_core/nf_service.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <utility>

namespace sbi_core {

using nlohmann::json;

namespace {
constexpr const char* kImsas = "/nimsas-ee/v1/subscriptions";
}

ImsAsClient::ImsAsClient(http2::TlsConfig tls, std::string nrf_base, std::string own_nf_type)
    : client_(std::move(tls)), nrf_base_(std::move(nrf_base)),
      own_nf_type_(std::move(own_nf_type)) {}

std::optional<std::vector<ImsAs::Found>> ImsAsClient::find(const std::string& instance) {
    http2::ClientRequest req;
    req.method = "GET";
    req.url = nrf_base_ +
              "/nnrf-disc/v1/nf-instances?target-nf-type=IMS_AS&requester-nf-type=" + own_nf_type_ +
              "&service-names=nimsas-ee";
    if (!instance.empty()) {
        req.url += "&target-nf-instance-id=" + uri::encode_path_segment(instance);
    }
    const auto resp = client_.send(req);
    const auto body = resp.has_value() && resp->status == 200
                          ? json::parse(resp->body, nullptr, false)
                          : json(nullptr);
    if (!body.is_object() || !body.contains("nfInstances")) {
        spdlog::warn("sbi-core: the NRF gives no list of IMS application servers: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return std::nullopt;
    }
    std::vector<Found> out;
    for (const auto& profile : body.at("nfInstances")) {
        Found found{.instance = profile.value("nfInstanceId", ""), .root = {}, .events = {}};
        if (!instance.empty() && found.instance != instance) {
            continue;
        }
        if (profile.contains("imsasInfo")) {
            found.events = profile.at("imsasInfo").value("imsEventList", std::set<std::string>{});
        }
        for (const char* list : {"nfServiceList", "nfServices"}) {
            for (const auto& service : profile.value(list, json::array())) {
                if (found.root.empty() && service.value("serviceName", "") == "nimsas-ee") {
                    found.root = nrf::service_api_root(profile, service).value_or("");
                }
            }
        }
        if (!found.root.empty()) {
            out.push_back(std::move(found));
        }
    }
    return out;
}

std::optional<ImsAs::Answer> ImsAsClient::subscribe(const std::string& root,
                                                    const json& subscription) {
    http2::ClientRequest req;
    req.method = "POST";
    req.url = root + kImsas;
    req.headers.emplace("content-type", "application/json");
    req.body = subscription.dump();
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::warn("sbi-core: no answer from the IMS AS at {}: {}", root, resp.error());
        return std::nullopt;
    }
    Answer answer{.status = static_cast<int>(resp->status),
                  .body = json::parse(resp->body, nullptr, false),
                  .location = {}};
    if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
        answer.location = it->second.starts_with("/") ? root + it->second : it->second;
    }
    return answer;
}

void ImsAsClient::unsubscribe(const std::string& location) {
    http2::ClientRequest req;
    req.method = "DELETE";
    req.url = location;
    const auto resp = client_.send(req);
    if (!resp.has_value() || (resp->status != 204 && resp->status != 404)) {
        spdlog::warn("sbi-core: an event subscription stays at the IMS AS, {}: {}",
                     location,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
    }
}

} // namespace sbi_core
