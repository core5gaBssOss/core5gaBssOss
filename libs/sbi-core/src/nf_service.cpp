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

std::optional<std::string> api_root(const std::string& scheme,
                                    const std::string& fqdn,
                                    const json& end_points,
                                    const std::string& otherwise) {
    std::string host = fqdn;
    std::int64_t port = scheme == "http" ? 80 : 443; // TS 29.510 6.1.6.2.5: absent, the default
    if (end_points.is_array() && !end_points.empty() && end_points.front().is_object()) {
        const auto& point = end_points.front();
        if (const auto p = point.find("port"); p != point.end() && p->is_number_integer()) {
            port = p->get<std::int64_t>();
        }
        if (host.empty()) {
            host = text(point, "ipv4Address");
        }
        if (const auto v6 = text(point, "ipv6Address"); host.empty() && !v6.empty()) {
            host = "[" + v6 + "]";
        }
    }
    if (host.empty()) {
        host = otherwise;
    }
    if (host.empty() || scheme.empty()) {
        return std::nullopt;
    }
    return scheme + "://" + host + ":" + std::to_string(port);
}

std::optional<std::string> service_api_root(const json& profile, const json& service) {
    auto name = text(service, "fqdn");
    if (name.empty()) {
        name = text(profile, "fqdn");
    }
    std::string address;
    if (const auto all = profile.find("ipv4Addresses");
        all != profile.end() && all->is_array() && !all->empty() && all->front().is_string()) {
        address = all->front().get<std::string>();
    }
    auto root = api_root(
        text(service, "scheme"), name, service.value("ipEndPoints", json::array()), address);
    if (root) {
        *root += text(service, "apiPrefix");
    }
    return root;
}

std::optional<std::string> pcf_api_root(const json& binding) {
    return api_root(
        "https", text(binding, "pcfFqdn"), binding.value("pcfIpEndPoints", json::array()), "");
}

} // namespace sbi_core::nrf
