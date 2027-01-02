#include "nef_lan.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

namespace seal {

using nlohmann::json;

NefLan::NefLan(Settings settings, const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)),
      subscriptions_(settings_.nef_base + "/3gpp-5glan-pp/v1/" +
                     sbi_core::uri::encode_path_segment(settings_.af_id) + "/subscriptions"),
      client_(tls), token_(client_,
                           settings_.nrf_base + "/oauth2/token",
                           settings_.instance_id,
                           "3gpp-5glan-pp",
                           "NEF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

tl::expected<sbi_core::http2::ClientResponse, Refusal>
NefLan::send(const std::string& method, const std::string& url, const json& body) {
    const auto bearer = token_.get_bearer_token();
    if (!bearer.has_value()) {
        spdlog::warn("seal: no token for the NEF: {}", bearer.error());
        return tl::make_unexpected(
            Refusal{.status = 503, .why = "the network made no 5G LAN group", .where = ""});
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
    spdlog::warn("seal: the NEF did not take {} of a 5G LAN group: {}",
                 method,
                 resp ? std::to_string(resp->status) + " " + resp->body : resp.error());
    if (resp.has_value() && (resp->status == 403 || resp->status == 404)) {
        return tl::make_unexpected(Refusal{.status = static_cast<int>(resp->status),
                                           .why = "the network refused the 5G LAN group",
                                           .where = ""});
    }
    return tl::make_unexpected(
        Refusal{.status = 503, .why = "the network made no 5G LAN group", .where = ""});
}

tl::expected<std::string, Refusal> NefLan::create(const json& params) {
    const auto made = send("POST", subscriptions_, {{"5gLanParams", params}, {"suppFeat", "0"}});
    if (!made.has_value()) {
        return tl::make_unexpected(made.error());
    }
    const auto at = made->headers.find("location");
    if (at == made->headers.end()) {
        return tl::make_unexpected(
            Refusal{.status = 503, .why = "the network named no 5G LAN group", .where = ""});
    }
    return at->second.starts_with("/") ? settings_.nef_base + at->second : at->second;
}

tl::expected<std::string, Refusal> NefLan::change(const std::string& uri, const json& params) {
    const auto changed = send("PATCH", uri, {{"5gLanParams", params}});
    if (changed.has_value()) {
        return uri;
    }
    return changed.error().status == 404 ? create(params) : tl::make_unexpected(changed.error());
}

tl::expected<void, Refusal> NefLan::remove(const std::string& uri, const json& params) {
    auto removed = send("DELETE", uri, json());
    if (!removed.has_value() && removed.error().status == 404) {
        const auto again = create(params);
        if (!again.has_value()) {
            return tl::make_unexpected(again.error());
        }
        removed = send("DELETE", *again, json());
    }
    return removed.has_value() ? tl::expected<void, Refusal>{}
                               : tl::make_unexpected(removed.error());
}

} // namespace seal
