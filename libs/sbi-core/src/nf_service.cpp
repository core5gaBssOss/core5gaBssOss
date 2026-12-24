#include "sbi_core/nf_service.hpp"

namespace sbi_core::nrf {

using nlohmann::json;

namespace {

std::string text(const json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

} // namespace

json service_entry(const std::string& name,
                   const std::string& api_version,
                   const std::string& full_version,
                   const std::string& ipv4,
                   std::uint16_t port) {
    return {{"serviceInstanceId", name},
            {"serviceName", name},
            {"versions", {{{"apiVersionInUri", api_version}, {"apiFullVersion", full_version}}}},
            {"scheme", "https"},
            {"nfServiceStatus", "REGISTERED"},
            {"ipEndPoints", {{{"ipv4Address", ipv4}, {"transport", "TCP"}, {"port", port}}}}};
}

std::optional<std::string> service_api_root(const json& profile, const json& service) {
    const auto scheme = text(service, "scheme");
    std::string host = text(service, "fqdn");
    std::int64_t port = scheme == "http" ? 80 : 443; // TS 29.510 6.1.6.2.5: absent, the default
    if (const auto points = service.find("ipEndPoints"); points != service.end() &&
                                                         points->is_array() && !points->empty() &&
                                                         points->front().is_object()) {
        if (const auto p = points->front().find("port");
            p != points->front().end() && p->is_number_integer()) {
            port = p->get<std::int64_t>();
        }
        if (host.empty()) {
            host = text(points->front(), "ipv4Address");
        }
    }
    if (host.empty()) {
        host = text(profile, "fqdn");
    }
    if (host.empty()) {
        if (const auto all = profile.find("ipv4Addresses");
            all != profile.end() && all->is_array() && !all->empty() && all->front().is_string()) {
            host = all->front().get<std::string>();
        }
    }
    if (host.empty() || scheme.empty()) {
        return std::nullopt;
    }
    return scheme + "://" + host + ":" + std::to_string(port) + text(service, "apiPrefix");
}

} // namespace sbi_core::nrf
