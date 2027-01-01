#include "overload.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/nrf_heartbeat.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "clients.hpp"
#include "declarations.hpp"

namespace ees {

using nlohmann::json;
using namespace std::chrono_literals;

tl::expected<OverloadSettings, std::string> parse_overload(const json& setting) {
    OverloadSettings out;
    try {
        for (const auto& [name, unused] : setting.items()) {
            if (name != "enabled" && name != "dnn") {
                return tl::make_unexpected(name + " is not known");
            }
        }
        out.enabled = setting.at("enabled").get<bool>();
        out.dnn = setting.at("dnn").get<std::string>();
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    if (out.enabled && out.dnn.empty()) {
        return tl::make_unexpected("dnn is needed");
    }
    return out;
}

std::vector<Mover> choose_movers(const std::map<std::string, json>& clients,
                                 const std::vector<Registrations::Registration>& servers,
                                 const json& ees_profile,
                                 int ratio,
                                 Registrations::Clock::time_point now) {
    std::vector<Mover> out;
    std::size_t all = 0;
    for (const auto& [id, stored] : clients) {
        const auto client = client_of(stored);
        if (client.over(now)) {
            continue;
        }
        for (const auto& [application, used] : client.used.items()) {
            const auto server = std::ranges::find_if(servers, [&](const auto& one) {
                return one.profile.at("easId") == used.at("easId") &&
                       one.profile.at("endPt") == used.at("endPt");
            });
            if (server == servers.end()) {
                continue;
            }
            ++all;
            const auto ways =
                used.value("ways", common_ways(client.content, ees_profile, server->profile));
            if (client.content.contains("ueId") &&
                std::ranges::find(ways, "SOURCE_EES_EXECUTED") != ways.end()) {
                out.push_back({.client_id = id, .ac_id = application, .server_id = server->id});
            }
        }
    }
    const auto share = static_cast<std::size_t>(std::clamp(ratio, 0, 100));
    out.resize(std::min(out.size(), (all * share + 99) / 100));
    return out;
}

OverloadWatch::OverloadWatch(Settings settings, const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), client_(tls),
      token_(client_, settings_.nrf_base + "/oauth2/token", settings_.instance_id, "eecs-ae", "AF"),
      thread_([this](const std::stop_token& stop) {
          client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
          run(stop);
      }) {}

std::optional<sbi_core::http2::ClientResponse>
OverloadWatch::call(const char* method, const std::string& url, const std::string& body) {
    const auto token = token_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("ees: no token for the overload of the ECS: {}", token.error());
        return std::nullopt;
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
    if (!resp.has_value()) {
        spdlog::warn("ees: no answer of the ECS: {}", resp.error());
        return std::nullopt;
    }
    return *resp;
}

bool OverloadWatch::ask() {
    const auto body =
        json{
            {"requestorId", settings_.ees_id},
            {"events", json::array({"EDN_OVERLOAD"})},
            {"ednInfo", {{"dnn", settings_.dnn}}},
            {"notifUri", settings_.callback},
            {"expTime", sbi_core::format_rfc3339(Registrations::Clock::now() + settings_.lifetime)}}
            .dump();
    if (!subscription_.empty()) {
        const auto resp = call("PUT", subscription_, body);
        if (!resp.has_value() || resp->status != 404) {
            return resp.has_value() && resp->status / 100 == 2;
        }
        subscription_.clear(); // the ECS has forgotten it
    }
    const auto resp = call("POST", settings_.ecs_base + "/eecs-ae/v1/subscriptions", body);
    if (!resp.has_value()) {
        return false;
    }
    if (resp->status != 201 || !resp->headers.contains("location")) {
        // Also while this EES is not registered there yet.
        spdlog::warn("ees: the ECS does not tell of an overload: HTTP {}", resp->status);
        return false;
    }
    const auto& at = resp->headers.find("location")->second;
    subscription_ = at.starts_with("/") ? settings_.ecs_base + at : at;
    spdlog::info("ees: the ECS tells when {} is overloaded", settings_.dnn);
    return true;
}

void OverloadWatch::run(const std::stop_token& stop) {
    auto next = std::chrono::milliseconds(2000); // the registration at the ECS comes first
    while (sbi_core::nrf::sleep_unless_stopped(stop, next)) {
        next = ask() ? std::chrono::milliseconds(settings_.lifetime) / 2 : 5s;
    }
    if (!subscription_.empty()) {
        call("DELETE", subscription_, "");
    }
}

} // namespace ees
