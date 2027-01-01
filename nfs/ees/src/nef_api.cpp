#include "nef_api.hpp"

#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

namespace ees {

NefApi::NefApi(std::string nef_base,
               const std::string& nrf_base,
               const std::string& instance_id,
               std::string api,
               const sbi_core::http2::TlsConfig& tls)
    : nef_base_(std::move(nef_base)), api_(std::move(api)),
      subscriptions_(nef_base_ + "/" + api_ + "/v1/" +
                     sbi_core::uri::encode_path_segment(instance_id) + "/subscriptions"),
      client_(tls), token_(client_, nrf_base + "/oauth2/token", instance_id, api_, "NEF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

tl::expected<std::string, Refusal> NefApi::subscribe(const std::string& body) {
    const auto given = ask("POST", subscriptions_, body);
    if (!given.has_value()) {
        return tl::make_unexpected(given.error());
    }
    const auto location = given->headers.find("location");
    if (location == given->headers.end()) {
        spdlog::warn("ees: the NEF does not say where the new {} is", api_);
        return tl::make_unexpected(Refusal{.status = 503, .cause = ""});
    }
    const auto& at = location->second;
    return at.starts_with("/") ? nef_base_ + at : at;
}

tl::expected<sbi_core::http2::ClientResponse, Refusal>
NefApi::ask(const std::string& method, const std::string& url, const std::string& body) {
    const auto token = token_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("ees: no token for the NEF: {}", token.error());
        return tl::make_unexpected(Refusal{.status = 503, .cause = ""});
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.headers.emplace("authorization", "Bearer " + *token);
    if (!body.empty()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body;
    }
    auto resp = client_.send(req);
    if (resp.has_value() && resp->status / 100 == 2) {
        return *resp;
    }
    spdlog::warn("ees: {} {} at the NEF: {}",
                 method,
                 api_,
                 resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
    if (!resp.has_value()) {
        return tl::make_unexpected(Refusal{.status = 503, .cause = ""});
    }
    const auto problem = nlohmann::json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    const auto cause =
        problem.is_object() && problem.contains("cause") && problem.at("cause").is_string()
            ? problem.at("cause").get<std::string>()
            : "";
    if (method == "DELETE" && resp->status == 404) {
        return *resp; // what is gone is what was asked for
    }
    // TS 29.522 has answers with 500 that are about the request, such as PDU_SESSION_NOT_AVAILABLE.
    if (resp->status > 500 || resp->status == 429 || (resp->status == 500 && cause.empty())) {
        return tl::make_unexpected(Refusal{.status = 503, .cause = ""});
    }
    return tl::make_unexpected(Refusal{.status = 403, .cause = cause});
}

} // namespace ees
