#include "dcsf_client.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace imsas {

using nlohmann::json;
namespace http2 = sbi_core::http2;

namespace {
constexpr auto kCacheTime = std::chrono::seconds(30);
}

DcsfClient::DcsfClient(http2::TlsConfig tls, Settings settings)
    : client_(std::move(tls)), settings_(std::move(settings)) {}

std::vector<DcsfClient::Dcsf> DcsfClient::read(const json& search_result) {
    std::vector<Dcsf> out;
    if (!search_result.is_object()) {
        return out;
    }
    for (const auto& profile : search_result.value("nfInstances", json::array())) {
        for (const auto& entry : profile.value("defaultNotificationSubscriptions", json::array())) {
            if (entry.value("notificationType", "") != "DC_SESSION_EVENT_NOTIFICATION" ||
                entry.value("callbackUri", "").empty()) {
                continue;
            }
            out.push_back({.uri = entry.value("callbackUri", ""),
                           .domains = profile.value("dcsfInfo", json::object())
                                          .value("imsDomainNameList", std::vector<std::string>{})});
        }
    }
    return out;
}

std::optional<std::string> DcsfClient::pick(const std::vector<Dcsf>& all, const std::string& user) {
    const auto at = user.find('@');
    if (at != std::string::npos) {
        const auto domain = user.substr(at + 1);
        for (const auto& dcsf : all) {
            if (std::ranges::find(dcsf.domains, domain) != dcsf.domains.end()) {
                return dcsf.uri;
            }
        }
    }
    // A tel URI has no domain: it fits any.
    for (const auto& dcsf : all) {
        if (dcsf.domains.empty() || at == std::string::npos) {
            return dcsf.uri;
        }
    }
    return std::nullopt;
}

std::vector<DcsfClient::Dcsf> DcsfClient::known(bool again) {
    {
        const std::scoped_lock lock(mutex_);
        if (!again && !cache_.empty() && std::chrono::steady_clock::now() < cached_until_) {
            return cache_;
        }
    }
    http2::ClientRequest req;
    req.method = "GET";
    req.url = settings_.nrf_base +
              "/nnrf-disc/v1/nf-instances?target-nf-type=DCSF&requester-nf-type=IMS_AS";
    req.timeout = settings_.answer_time;
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status != 200) {
        spdlog::warn("imsas: the NRF gives no list of DCSFs: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return {};
    }
    auto found = read(json::parse(resp->body, nullptr, false));
    const std::scoped_lock lock(mutex_);
    cache_ = found;
    cached_until_ = std::chrono::steady_clock::now() + kCacheTime;
    return found;
}

bool DcsfClient::notify(const std::string& user, const json& notification) {
    for (const bool again : {false, true}) {
        const auto uri = settings_.notification_uri.empty()
                             ? pick(known(again), user)
                             : std::optional(settings_.notification_uri);
        if (!uri) {
            spdlog::warn("imsas: no DCSF for this user's data channels");
            return false;
        }
        http2::ClientRequest req;
        req.method = "POST";
        req.url = *uri;
        req.headers.emplace("content-type", "application/json");
        // TS 29.500 5.2.2.2: the DCSF finds this instance by it, for its instructions.
        req.headers.emplace("user-agent", "IMS_AS-" + settings_.instance);
        req.body = notification.dump();
        req.timeout = settings_.answer_time;
        const auto resp = client_.send(req);
        if (resp.has_value()) {
            if (resp->status != 204) {
                spdlog::info("imsas: the DCSF does not take the data channels of session {}: "
                             "HTTP {}",
                             notification.value("sessionId", ""),
                             resp->status);
            }
            return resp->status == 204;
        }
        spdlog::warn("imsas: DCSF {}: {}", *uri, resp.error());
        if (!settings_.notification_uri.empty()) {
            break; // there is no other
        }
    }
    return false;
}

} // namespace imsas
