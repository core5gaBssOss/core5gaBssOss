#include "nef_client.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

namespace seal {

using nlohmann::json;

NefClient::NefClient(const Settings& settings,
                     const std::string& api,
                     std::string thing,
                     const sbi_core::http2::TlsConfig& tls)
    : base_(settings.nef_base),
      mine_(base_ + "/" + api + "/v1/" + sbi_core::uri::encode_path_segment(settings.af_id) + "/"),
      thing_(std::move(thing)), client_(tls),
      token_(client_, settings.nrf_base + "/oauth2/token", settings.instance_id, api, "NEF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

tl::expected<sbi_core::http2::ClientResponse, Refusal>
NefClient::send(const std::string& method, const std::string& url, const json& body) {
    const Refusal no_network{.status = 503, .why = "the network made no " + thing_, .where = ""};
    const std::lock_guard lock(mutex_);
    const auto bearer = token_.get_bearer_token();
    if (!bearer.has_value()) {
        spdlog::warn("seal: no token for the NEF: {}", bearer.error());
        return tl::make_unexpected(no_network);
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.headers.emplace("authorization", "Bearer " + *bearer);
    if (!body.is_null()) {
        req.headers.emplace("content-type",
                            method == "PATCH" ? "application/merge-patch+json"
                                              : "application/json");
        req.body = body.dump();
    }
    auto resp = client_.send(req);
    if (resp.has_value() && resp->status >= 200 && resp->status < 300) {
        return *std::move(resp);
    }
    spdlog::warn("seal: the NEF did not take {} of a {}: {}",
                 method,
                 thing_,
                 resp ? std::to_string(resp->status) + " " + resp->body : resp.error());
    if (resp.has_value() && (resp->status == 403 || resp->status == 404)) {
        return tl::make_unexpected(Refusal{.status = static_cast<int>(resp->status),
                                           .why = "the network refused the " + thing_,
                                           .where = ""});
    }
    return tl::make_unexpected(no_network);
}

bool NefClient::remove(const std::string& uri) {
    const auto removed = send("DELETE", uri, json());
    return removed.has_value() || removed.error().status == 404;
}

tl::expected<std::string, Refusal>
NefClient::create(const std::string& name, const json& body, json* answer) {
    const auto made = send("POST", mine_ + name, body);
    if (!made.has_value()) {
        return tl::make_unexpected(made.error());
    }
    const auto at = made->headers.find("location");
    if (at == made->headers.end()) {
        return tl::make_unexpected(
            Refusal{.status = 503, .why = "the network named no " + thing_, .where = ""});
    }
    if (answer != nullptr) {
        *answer = json::parse(made->body, nullptr, false);
        if (!answer->is_object()) {
            *answer = json::object();
        }
    }
    return at->second.starts_with("/") ? base_ + at->second : at->second;
}

} // namespace seal
