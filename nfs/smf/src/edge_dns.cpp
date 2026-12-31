#include "edge_dns.hpp"

#include <spdlog/spdlog.h>

#include <utility>

#include "ue_ip_pool.hpp"

namespace smf::edge {

using nlohmann::json;

EdgeDns::EdgeDns(Settings settings,
                 const std::string& nrf_base_url,
                 const std::string& smf_instance_id,
                 sbi_core::http2::TlsConfig tls)
    : settings_(std::make_shared<const Settings>(std::move(settings))), client_(std::move(tls)),
      oauth_(
          client_, nrf_base_url + "/oauth2/token", smf_instance_id, "neasdf-dnscontext", "EASDF") {}

std::optional<EdgeDns::Context> EdgeDns::create(const json& data) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("smf: no token for the EASDF: {}", token.error());
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    const auto base_url = settings()->easdf_base_url;
    req.url = base_url + "/neasdf-dnscontext/v1/dns-contexts";
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace("authorization", "Bearer " + *token);
    req.body = data.dump();
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status != 201) {
        spdlog::warn("smf: the EASDF made no DNS context: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) + " " + resp->body
                                      : resp.error());
        return std::nullopt;
    }
    Context out;
    const auto body = json::parse(resp->body, nullptr, false);
    const auto address = body.is_object()
                             ? UeIpPool::parse(body.value("easdfIpv4Addr", std::string{}))
                             : std::nullopt;
    if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
        out.uri = it->second.starts_with("/") ? base_url + it->second : it->second;
    }
    if (out.uri.empty() || !address.has_value()) {
        spdlog::warn("smf: the EASDF's answer has no Location or no IPv4 address");
        if (!out.uri.empty()) {
            remove(out.uri);
        }
        return std::nullopt;
    }
    out.dns_server = *address;
    return out;
}

void EdgeDns::let_through(const std::string& context_uri, const Site& site) {
    if (!worker_.try_post([this, context_uri, body = edge::let_through(site).dump()] {
            send("PATCH", context_uri, body, "application/json-patch+json");
        })) {
        spdlog::error("smf: too many requests for the EASDF wait, one is lost");
    }
}

void EdgeDns::remove(const std::string& context_uri) {
    if (!worker_.try_post([this, context_uri] { send("DELETE", context_uri, "", ""); })) {
        spdlog::error("smf: too many requests for the EASDF wait, {} stays there", context_uri);
    }
}

bool EdgeDns::patch(const std::string& context_uri, const json& changes) {
    return send("PATCH", context_uri, changes.dump(), "application/json-patch+json");
}

bool EdgeDns::send(const std::string& method,
                   const std::string& uri,
                   const std::string& body,
                   const std::string& content_type) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("smf: no token for the EASDF: {}", token.error());
        return false;
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = uri;
    req.headers.emplace("authorization", "Bearer " + *token);
    if (!body.empty()) {
        req.headers.emplace("content-type", content_type);
        req.body = body;
    }
    const auto resp = client_.send(req);
    if (!resp.has_value() || (resp->status != 204 && resp->status != 200)) {
        spdlog::warn("smf: {} {}: {}",
                     method,
                     uri,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return false;
    }
    return true;
}

} // namespace smf::edge
