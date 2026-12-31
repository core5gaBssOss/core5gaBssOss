#include "identities.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

namespace ees {

using nlohmann::json;

Identities::Identities(std::string nef_base,
                       const std::string& nrf_base,
                       const std::string& instance_id,
                       const sbi_core::http2::TlsConfig& tls)
    : nef_base_(std::move(nef_base)), client_(tls),
      token_(client_, nrf_base + "/oauth2/token", instance_id, "3gpp-ueid", "NEF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

tl::expected<std::string, int> Identities::of(const json& address, const std::string& eas_id) {
    if (nef_base_.empty()) {
        return tl::make_unexpected(404);
    }
    const auto token = token_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("ees: no token for the NEF: {}", token.error());
        return tl::make_unexpected(503);
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = nef_base_ + "/3gpp-ueid/v1/retrieve";
    req.headers.emplace("authorization", "Bearer " + *token);
    req.headers.emplace("content-type", "application/json");
    req.body = json{{"afId", eas_id}, {"ueIpAddr", address}}.dump();
    const auto resp = client_.send(req);
    if (resp.has_value() && resp->status == 200) {
        const auto body = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
        const auto id = body.is_object() ? body.find("externalId") : body.end();
        if (id != body.end() && id->is_string()) {
            return "extid-" + id->get<std::string>();
        }
    }
    if (resp.has_value() && resp->status == 404) {
        return tl::make_unexpected(404);
    }
    spdlog::warn("ees: the NEF does not say who a phone is: {}",
                 resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
    return tl::make_unexpected(resp.has_value() && resp->status == 403 ? 403 : 503);
}

} // namespace ees
