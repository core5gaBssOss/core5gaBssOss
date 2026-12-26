#include "producer.hpp"

#include "sbi_core/nf_service.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <utility>

namespace tsctsf {

using nlohmann::json;

std::vector<std::string> api_roots(const json& search_result, const std::string& service_name) {
    std::vector<std::tuple<std::int64_t, std::int64_t, std::string>> found;
    for (const auto& profile : search_result.value("nfInstances", json::array())) {
        if (profile.value("nfStatus", "") != "REGISTERED") {
            continue;
        }
        for (const char* key : {"nfServiceList", "nfServices"}) {
            for (const auto& service : profile.value(key, json::array())) {
                if (service.value("serviceName", "") != service_name ||
                    service.value("nfServiceStatus", "") != "REGISTERED") {
                    continue;
                }
                if (auto root = sbi_core::nrf::service_api_root(profile, service)) {
                    found.emplace_back(
                        profile.value("priority", 65535), profile.value("load", 0), *root);
                }
            }
        }
    }
    std::ranges::sort(found);
    std::vector<std::string> roots;
    for (auto& [priority, load, root] : found) {
        if (std::ranges::find(roots, root) == roots.end()) {
            roots.push_back(std::move(root));
        }
    }
    return roots;
}

std::vector<Amf>
amfs_serving(const json& search_result, const json& areas, const std::string& service) {
    std::vector<Amf> out;
    for (const auto& profile : search_result.value("nfInstances", json::array())) {
        const auto info = profile.value("amfInfo", json::object());
        const bool may_serve = !info.contains("taiList") || info.contains("taiRangeList") ||
                               std::ranges::any_of(info.at("taiList"), [&](const json& tai) {
                                   return std::ranges::find(areas, tai) != areas.end();
                               });
        const auto roots = api_roots({{"nfInstances", json::array({profile})}}, service);
        if (may_serve && !roots.empty()) {
            out.push_back({.instance = profile.value("nfInstanceId", ""), .root = roots.front()});
        }
    }
    return out;
}

Producer::Producer(sbi_core::http2::Client& client,
                   std::string nrf_base,
                   std::string configured,
                   std::string nf_type,
                   std::string service)
    : client_(client), nrf_base_(std::move(nrf_base)), configured_(std::move(configured)),
      nf_type_(std::move(nf_type)), service_(std::move(service)) {}

std::optional<json> Producer::discover() {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = nrf_base_ + "/nnrf-disc/v1/nf-instances?target-nf-type=" + nf_type_ +
              "&requester-nf-type=TSCTSF&service-names=" + service_;
    const auto resp = client_.send(req);
    auto answer =
        resp.has_value() && resp->status == 200 ? json::parse(resp->body, nullptr, false) : json();
    if (!answer.is_object()) {
        spdlog::warn("tsctsf: the NRF named no {} ({})",
                     nf_type_,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return std::nullopt;
    }
    return std::make_optional<json>(std::move(answer));
}

std::vector<std::string> Producer::roots() {
    if (!configured_.empty()) {
        return {configured_};
    }
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (now < until_) {
            return found_;
        }
    }
    const auto answer = discover();
    if (!answer.has_value()) {
        return {};
    }
    std::vector<std::string> found;
    std::int64_t valid = 0;
    try {
        found = api_roots(*answer, service_);
        valid = std::clamp<std::int64_t>(answer->value("validityPeriod", 0), 0, 3600);
    } catch (const json::exception& e) {
        spdlog::warn("tsctsf: unreadable discovery answer for {}: {}", nf_type_, e.what());
        return {};
    }
    if (found.empty()) {
        spdlog::warn("tsctsf: no {} is registered at the NRF", nf_type_);
        return {};
    }
    const std::lock_guard lock(mutex_);
    found_ = found;
    until_ = now + std::chrono::seconds(valid);
    return found;
}

tl::expected<sbi_core::http2::ClientResponse, std::string>
Producer::send(sbi_core::http2::ClientRequest request, const std::string& path) {
    std::string error = "no " + nf_type_ + " is known";
    for (const auto& root : roots()) {
        request.url = root + path;
        auto resp = client_.send(request);
        if (resp.has_value()) {
            return resp;
        }
        error = resp.error();
        spdlog::warn("tsctsf: the {} at {} did not answer: {}", nf_type_, root, error);
        const std::lock_guard lock(mutex_);
        until_ = {};
    }
    return tl::make_unexpected(error);
}

} // namespace tsctsf
