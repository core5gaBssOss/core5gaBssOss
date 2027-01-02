#include "moves.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace sealdd {

using nlohmann::json;

namespace {

json bandwidth(const Connection& one) {
    return {{"minUlBdw", one.least.up},
            {"minDlBdw", one.least.down},
            {"maxUlBdw", one.most.up},
            {"maxDlBdw", one.most.down}};
}

} // namespace

Moves::Moves(Connections& connections, Policies& policies, Partner& others, Lead lead)
    : connections_(connections), policies_(policies), others_(others), lead_(std::move(lead)) {}

json Moves::context_of(const Connection& one) {
    json phone{{"sddFlowId", std::to_string(one.flow)},
               {"valServiceId", one.service},
               {"valServerId", one.owner},
               {"valServEndPoint", conn_info(one.host, one.port)},
               {"ddClientConnInfo", conn_info(one.phone, 0)},
               {"valTgtUe", one.user}};
    json server{{"valServerId", one.owner},
                {"valServiceId", one.service},
                {"valTargetId", one.user},
                {"valServerConnInfo", conn_info(one.host, one.port)},
                {"ddServerConnInfo", conn_info(one.from, one.from_port)}};
    if (one.until != 0) {
        const auto now =
            std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch())
                .count();
        phone["comLifetime"] = std::max<std::int64_t>(one.until - now, 0);
    }
    if (one.most.up + one.most.down > 0) {
        phone["valUsersBdw"] = bandwidth(one);
        server["valUsersBdw"] = bandwidth(one);
    }
    if (one.total.up + one.total.down > 0) {
        server["valServerBdw"] = {{"totalUlBdw", one.total.up}, {"totalDlBdw", one.total.down}};
    }
    if (!one.quality.empty()) {
        server["qosInfo"] = {{"qosReference", one.quality}};
    }
    json out{{"uuContext", std::move(phone)}, {"sContext", std::move(server)}};
    if (one.tcp) { // its TransportProtocol has no UDP; without it, it is that
        out["trLayerContext"] = {{"transProtoc", "TCP"}};
    }
    return out;
}

tl::expected<Connection, Refusal> Moves::read_context(const json& context) {
    const auto& phone = context.at("uuContext");
    const auto& server = context.at("sContext");
    Connection out;
    const auto flow = phone.at("sddFlowId").get<std::string>();
    const auto number =
        flow.size() <= 5 && std::ranges::all_of(flow, [](char c) { return c >= '0' && c <= '9'; })
            ? std::stoi("0" + flow)
            : 0;
    if (number < 1 || number > 65535) {
        return tl::make_unexpected(bad("it must be 1 to 65535", "/ddContext/uuContext/sddFlowId"));
    }
    out.flow = static_cast<std::uint16_t>(number);
    out.service = phone.value("valServiceId", server.value("valServiceId", ""));
    out.owner = server.at("valServerId");
    out.user = phone.value("valTgtUe", server.value("valTargetId", json::object()));
    const auto& at = phone.value("ddClientConnInfo", json::object());
    out.phone = at.value("ipv4Addr", at.value("ipv6Addr", ""));
    if (out.service.empty() || out.user.empty() || out.phone.empty()) {
        return tl::make_unexpected(
            bad("the service, the user and the address of the phone are needed",
                "/ddContext/uuContext"));
    }
    if (const auto lifetime = phone.value("comLifetime", std::int64_t{0}); lifetime > 0) {
        out.until =
            std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch())
                .count() +
            lifetime;
    }
    const auto& limits = server.value("valUsersBdw", phone.value("valUsersBdw", json()));
    if (limits.is_object()) {
        out.least = {.up = limits.at("minUlBdw"), .down = limits.at("minDlBdw")};
        out.most = {.up = limits.at("maxUlBdw"), .down = limits.at("maxDlBdw")};
    }
    if (server.contains("valServerBdw")) {
        out.total = {.up = server.at("valServerBdw").at("totalUlBdw"),
                     .down = server.at("valServerBdw").at("totalDlBdw")};
    }
    out.quality = server.value("/qosInfo/qosReference"_json_pointer, std::string{});
    out.tcp = context.contains("trLayerContext");
    out.state = "REACHABLE";
    return out;
}

bool Moves::move(const Services& services, const std::string& owner, const std::string& service) {
    bool all = true;
    bool any = false;
    for (const auto& one : connections_.all()) {
        if (one.owner != owner || (!service.empty() && one.service != service)) {
            continue;
        }
        any = true;
        const auto about = services.find(one.service);
        if (about == services.end() || about->second.next_server.empty()) {
            spdlog::warn("sealdd: service {} has no next server", one.service);
            all = false;
            continue;
        }
        const auto resp = others_.ask("POST",
                                      about->second.next_server + "/sdd-ddc/v1/contexts",
                                      {{"ddContext", context_of(one)}});
        const auto answer =
            resp && resp->status == 201 ? json::parse(resp->body, nullptr, false) : json::object();
        const auto there = answer.is_object() && answer.contains("endPoint")
                               ? read_conn_info(answer.at("endPoint"))
                               : std::nullopt;
        // The phone keeps what it has until it has taken the new one.
        if (!there || !lead_(one, *there)) {
            spdlog::warn("sealdd: a connection of {} stays here: {}",
                         one.service,
                         !resp    ? "the other server does not answer"
                         : !there ? "the other server does not take it"
                                  : "the phone did not take the new address");
            all = false;
            continue;
        }
        connections_.release(one.gpsi, one.flow);
    }
    return any && all;
}

std::optional<json>
Moves::pulled(const Services& services, const std::string& server_base, bool with_policies) {
    const std::lock_guard lock(mutex_);
    const auto all = connections_.all();
    std::erase_if(pulled_, [&](const std::string& id) {
        return std::ranges::find(all, id, &Connection::id) == all.end();
    });
    for (const auto& one : all) {
        const auto about = services.find(one.service);
        if (about == services.end() || about->second.next_server != server_base ||
            !pulled_.insert(one.id).second) {
            continue;
        }
        json out{{"ddContext", context_of(one)}};
        const auto* user = about->second.by_gpsi(one.gpsi);
        if (with_policies && user != nullptr) {
            if (auto policies = policies_.configs_of(one.service, *user); !policies.empty()) {
                out["policies"] = std::move(policies);
            }
        }
        return out;
    }
    return std::nullopt;
}

} // namespace sealdd
