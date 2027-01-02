#include "servers.hpp"

#include <algorithm>

namespace mmtel {

using nlohmann::json;

bool is_caller(const Server& server, const std::set<std::string>& names) {
    return server.caller != "localhost" && names.contains(server.caller);
}

tl::expected<Servers, std::string> parse_servers(const json& setting) {
    Servers out;
    try {
        for (const auto& one : setting) {
            const auto id = one.at("server_id").get<std::string>();
            Server server{.caller = one.at("caller").get<std::string>(),
                          .calls = one.at("calls").get<bool>(),
                          .applications = one.at("applications").get<bool>(),
                          .identity = one.at("identity").get<std::string>(),
                          .event_uri = one.at("event_uri").get<std::string>(),
                          .endpoint = nullptr};
            if (id.empty() || server.caller.empty()) {
                return tl::unexpected("server_id and caller must not be empty");
            }
            if (!server.event_uri.empty() && !server.event_uri.starts_with("https://")) {
                return tl::unexpected(id + ": event_uri is empty or https");
            }
            const auto& end = one.at("data_channel_end");
            if (const auto address = end.at("address").get<std::string>(); !address.empty()) {
                const auto fingerprint = end.at("fingerprint").get<std::string>();
                const auto port = end.at("port").get<std::int64_t>();
                const auto sctp = end.at("sctp_port").get<std::int64_t>();
                if (!fingerprint.starts_with("SHA-") || port < 1 || port > 65535 || sctp < 1 ||
                    sctp > 65535) {
                    return tl::unexpected(id + ": data_channel_end needs a port, an sctp_port and "
                                               "a fingerprint like \"SHA-256 AB:CD:..\"");
                }
                const bool v6 = address.contains(':');
                server.endpoint = {{"ip", {{v6 ? "ipv6Addr" : "ipv4Addr", address}}},
                                   {"portNumber", port},
                                   {"sctpPort", sctp},
                                   {"fingerprints", json::array({fingerprint})},
                                   {"securitySetup", "PASSIVE"}};
            }
            if (!out.emplace(id, std::move(server)).second) {
                return tl::unexpected(id + " is there twice");
            }
        }
    } catch (const json::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    return out;
}

} // namespace mmtel
