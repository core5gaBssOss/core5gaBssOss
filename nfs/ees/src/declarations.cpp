#include "declarations.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace ees {

using nlohmann::json;

namespace {

constexpr const char* kAnnouncement = "ACR_SCENARIO_SELECTION_ANNOUNCEMENT";
constexpr const char* kSelection = "ACR_SCENARIO_SELECTION_REQUEST";
constexpr const char* kCommon = "EAS_SELECTION";

} // namespace

std::optional<std::string> declaration_error(const json& request) {
    for (const char* name : {"eecId", "acId"}) {
        if (request.at(name).get<std::string>().empty()) {
            return std::string(name) + " is empty";
        }
    }
    if (request.at("selEasIds").size() != 1 ||
        request.value("selEasEndPoints", json::array()).size() > 1) {
        return "selEasIds, selEasEndPoints: bundles of servers are not supported";
    }
    const auto type = request.value("reqType", "");
    if (!type.empty() && type != kAnnouncement && type != kSelection && type != kCommon) {
        return "reqType: " + type + " is not supported";
    }
    // The notes of table 6.6.5.2.2-1. "selAcrScenarios" may be in a request for a selection too:
    // 5.7.2.2.2 b).
    const auto only = [&](const char* name, const char* of) {
        return request.contains(name) && type != of;
    };
    if (request.contains("selAcrScenarios") && type != kAnnouncement && type != kSelection) {
        return std::string("selAcrScenarios is for ") + kAnnouncement;
    }
    if (type == kAnnouncement &&
        !(request.contains("selAcrScenarios") && request.contains("selEasEndPoints"))) {
        return std::string(kAnnouncement) + " needs selAcrScenarios and selEasEndPoints";
    }
    for (const char* name : {"acProf", "eecSvcContSupp"}) {
        if (only(name, kSelection)) {
            return std::string(name) + " is for " + kSelection;
        }
    }
    for (const char* name : {"appGrpId", "eesList"}) {
        if (only(name, kCommon)) {
            return std::string(name) + " is for " + kCommon;
        }
    }
    return std::nullopt;
}

const Registrations::Registration*
selected(const json& request, const std::vector<Registrations::Registration>& servers) {
    const auto ids = request.at("selEasIds");
    const auto places = request.value("selEasEndPoints", json::array());
    const auto it = std::ranges::find_if(servers, [&](const auto& server) {
        const auto& profile = server.profile;
        return profile.at("easId") == ids.at(0) &&
               (places.empty() || profile.at("endPt") == places.at(0)) &&
               profile.value("statusVal", profile.value("status", "")) != "DISABLED";
    });
    return it == servers.end() ? nullptr : &*it;
}

json common_ways(const json& request, const json& ees_profile, const json& server_profile) {
    const auto none = json::array();
    const auto has = [](const json& list, const json& one) {
        return std::ranges::find(list, one) != list.end();
    };
    const auto here = ees_profile.value("svcContSupp", none);
    const auto there = server_profile.value("svcContSupp", none);
    const auto application = request.value("acProf", json::object()).value("acSvcContSupp", none);
    const auto wished = request.value("selAcrScenarios", none);
    auto out = json::array();
    // "If this attribute is not present, then the EEC does not support service continuity."
    for (const auto& way : request.value("eecSvcContSupp", none)) {
        if (has(here, way) && has(there, way) && (application.empty() || has(application, way)) &&
            (wished.empty() || has(wished, way))) {
            out.push_back(way);
        }
    }
    return out;
}

CommonServers::CommonServers(Settings settings,
                             ue_tracking::Resources& mine,
                             const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), mine_(mine), client_(tls),
      token_(
          client_, settings_.nrf_base + "/oauth2/token", settings_.instance_id, "eecs-eim", "AF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(3)); // a phone waits
}

std::optional<sbi_core::http2::ClientResponse>
CommonServers::call(const char* method, const std::string& url, const std::string& body) {
    const auto token = token_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("ees: no token for the common servers of the ECS: {}", token.error());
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
        spdlog::warn("ees: no answer of the ECS about a common server: {}", resp.error());
        return std::nullopt;
    }
    return *resp;
}

tl::expected<json, std::string> CommonServers::settle(const std::string& group,
                                                      const Registrations::Registration& server) {
    // The ECS refuses a second one in one step, so two phones that are first together agree.
    const json binding{{"appGroupId", group},
                       {"easId", server.profile.at("easId")},
                       {"easEndpoints", {server.profile.at("endPt")}},
                       {"eesEndpoint", {{"uri", settings_.self_base}}}};
    const auto resp = call("POST",
                           settings_.ecs_base + "/eecs-eim/v1/bindings",
                           json{{"requestorId", settings_.ees_id}, {"binding", binding}}.dump());
    if (!resp.has_value()) {
        return tl::make_unexpected("the ECS does not answer");
    }
    const auto answer = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    if (resp->status == 403 && answer.is_object() &&
        answer.value("cause", json()) == "EXISTING_COMMON_EAS" && answer.contains("easEndpoints") &&
        answer.at("easEndpoints").is_array() && !answer.at("easEndpoints").empty()) {
        return answer;
    }
    const auto location = resp->headers.find("location");
    if (resp->status != 201 || location == resp->headers.end()) {
        return tl::make_unexpected("the ECS answers HTTP " + std::to_string(resp->status));
    }
    const auto uri = location->second.starts_with("/") ? settings_.ecs_base + location->second
                                                       : location->second;
    if (!mine_.add({{"uri", uri}, {"registration", server.id}}).has_value()) {
        call("DELETE", uri, ""); // nobody would take it away later
        return tl::make_unexpected("too many common servers");
    }
    return binding;
}

void CommonServers::clean(const Registrations& servers) {
    for (const auto& [id, stored] : mine_.all()) {
        if (servers.get(stored.at("registration").get<std::string>()).has_value()) {
            continue;
        }
        const auto resp = call("DELETE", stored.at("uri").get<std::string>(), "");
        if (resp.has_value() && (resp->status / 100 == 2 || resp->status == 404)) {
            mine_.remove(id);
        }
    }
}

} // namespace ees
