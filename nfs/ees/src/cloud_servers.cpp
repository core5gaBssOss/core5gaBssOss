#include "cloud_servers.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace ees {

using nlohmann::json;

tl::expected<std::vector<CloudServer>, std::string> parse_cloud_servers(const json& set) {
    std::vector<CloudServer> out;
    try {
        for (const auto& one : set) {
            CloudServer server{.eas_id = one.at("eas_id").get<std::string>(),
                               .end_point = json::object(),
                               .base_url = one.at("base_url").get<std::string>()};
            for (const char* name : {"uri", "fqdn"}) {
                if (const auto at = one.value(name, ""); !at.empty()) {
                    server.end_point[name] = at;
                }
            }
            if (server.eas_id.empty() || server.end_point.size() != 1) {
                return tl::make_unexpected("eas_id, and one of uri and fqdn are needed");
            }
            if (!server.base_url.starts_with("https://")) {
                return tl::make_unexpected(server.eas_id + ": base_url is no https address");
            }
            if (std::ranges::any_of(out, [&](const CloudServer& other) {
                    return other.end_point == server.end_point;
                })) {
                return tl::make_unexpected(server.eas_id + ": another one has this address");
            }
            out.push_back(std::move(server));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

CloudServers::CloudServers(std::vector<CloudServer> servers,
                           json self,
                           const std::string& nrf_base,
                           const std::string& instance_id,
                           const sbi_core::http2::TlsConfig& tls)
    : servers_(std::move(servers)), self_(std::move(self)), client_(tls),
      token_(client_, nrf_base + "/oauth2/token", instance_id, "ecas-selected-ees", "AF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

const CloudServer* CloudServers::find(const json& end_point) const {
    const auto it = std::ranges::find(servers_, end_point, &CloudServer::end_point);
    return it == servers_.end() ? nullptr : &*it;
}

void CloudServers::tell(const CloudServer& server,
                        const std::string& ue_id,
                        const std::string& ac_id) {
    const auto bearer = token_.get_bearer_token();
    if (!bearer.has_value()) {
        spdlog::warn("ees: no token for the cloud server of {}: {}", server.eas_id, bearer.error());
        return;
    }
    auto body = self_;
    body["ueId"] = ue_id;
    body["easId"] = server.eas_id;
    if (!ac_id.empty()) {
        body["acId"] = ac_id;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = server.base_url + "/ecas-selected-ees/v1/declare";
    req.headers.emplace("authorization", "Bearer " + *bearer);
    req.headers.emplace("content-type", "application/json");
    req.body = body.dump();
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status / 100 != 2) {
        spdlog::warn("ees: the cloud server of {} does not take which EES a phone had: {}",
                     server.eas_id,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
    }
}

} // namespace ees
