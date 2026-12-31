#include "qos_sessions.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

namespace ees {

using nlohmann::json;

std::optional<std::string> qos_error(const json& session) {
    for (const char* name : {"ueId", "intGrpId", "extGrpId"}) {
        if (session.contains(name)) {
            return std::string(name) + " is not supported, only the address of a phone";
        }
    }
    for (const char* name : {"trafFilterInfo", "maxbrUl", "maxbrDl"}) {
        if (session.contains(name)) {
            return std::string(name) + " is not supported";
        }
    }
    if (session.contains("ueIpv4Addr") == session.contains("ueIpv6Addr")) {
        return "exactly one of ueIpv4Addr and ueIpv6Addr is needed";
    }
    if (session.value("qosReference", "").empty()) {
        return "qosReference is needed";
    }
    if (session.at("ipFlows").empty()) {
        return "ipFlows is empty";
    }
    const auto uri = session.value("notificationDestination", "");
    if (uri.empty() ? session.contains("events") : !uri.starts_with("https://")) {
        return "notificationDestination: an https URI is needed";
    }
    return std::nullopt;
}

std::optional<std::string> qos_fixed(const json& before, const json& wanted) {
    for (const char* name : {"easId",
                             "ueId",
                             "ueIpv4Addr",
                             "ueIpv6Addr",
                             "ipDomain",
                             "intGrpId",
                             "extGrpId",
                             "dnn",
                             "snssai"}) { // 5.6.2.3.2
        if (before.value(name, json()) != wanted.value(name, json())) {
            return name;
        }
    }
    return std::nullopt;
}

json qos_for_core(const json& session, const std::string& callback) {
    json out{{"notificationDestination", callback}};
    for (const auto& [here, there] : {std::pair{"ueIpv4Addr", "ueIpv4Addr"},
                                      std::pair{"ueIpv6Addr", "ueIpv6Addr"},
                                      std::pair{"ipDomain", "ipDomain"},
                                      std::pair{"dnn", "dnn"},
                                      std::pair{"snssai", "snssai"},
                                      std::pair{"qosReference", "qosReference"},
                                      std::pair{"altQosReference", "altQoSReferences"},
                                      std::pair{"events", "events"},
                                      std::pair{"sponsorInformation", "sponsorInfo"},
                                      std::pair{"qosMonInfo", "qosMonInfo"},
                                      std::pair{"disUeNotif", "disUeNotif"}}) {
        if (session.contains(here)) {
            out[there] = session.at(here);
        }
    }
    int number = 0;
    for (const auto& flow : session.at("ipFlows")) {
        out["flowInfo"].push_back({{"flowId", ++number}, {"flowDescriptions", {flow}}});
    }
    return out;
}

QosSessions::QosSessions(Settings settings,
                         ue_tracking::Resources& kept,
                         const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), kept_(kept), core_(tls), servers_(tls),
      token_(core_,
             settings_.nrf_base + "/oauth2/token",
             settings_.instance_id,
             "3gpp-as-session-with-qos",
             "NEF") {
    core_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    servers_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

tl::expected<sbi_core::http2::ClientResponse, QosSessions::Refusal>
QosSessions::ask(const std::string& method, const std::string& url, const std::string& body) {
    const auto token = token_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("ees: no token for the NEF: {}", token.error());
        return tl::make_unexpected(Refusal{.status = 503, .cause = ""});
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.headers.emplace("authorization", "Bearer " + *token);
    if (!body.empty()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body;
    }
    auto resp = core_.send(req);
    if (resp.has_value() && resp->status / 100 == 2) {
        return *resp;
    }
    spdlog::warn("ees: the NEF does not {} a session with QoS: {}",
                 method == "DELETE" ? "end" : "give",
                 resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
    if (!resp.has_value() || resp->status >= 500) {
        return tl::make_unexpected(Refusal{.status = 503, .cause = ""});
    }
    const auto problem = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    const bool has_cause =
        problem.is_object() && problem.contains("cause") && problem.at("cause").is_string();
    return tl::make_unexpected(
        Refusal{.status = 403, .cause = has_cause ? problem.at("cause").get<std::string>() : ""});
}

tl::expected<std::string, QosSessions::Refusal> QosSessions::add(const std::string& owner,
                                                                 const json& session) {
    if (settings_.nef_base.empty()) {
        return tl::make_unexpected(Refusal{.status = 403, .cause = ""});
    }
    // First here: the NEF has to be told the ID.
    json stored{{"owner", owner}, {"content", session}, {"core", ""}};
    const auto id = kept_.add(stored);
    if (!id.has_value()) {
        return tl::make_unexpected(Refusal{.status = 500, .cause = "INSUFFICIENT_RESOURCES"});
    }
    const auto given =
        ask("POST",
            settings_.nef_base + "/3gpp-as-session-with-qos/v1/" +
                sbi_core::uri::encode_path_segment(settings_.instance_id) + "/subscriptions",
            qos_for_core(session, settings_.callback_base + "/" + *id).dump());
    if (!given.has_value()) {
        kept_.remove(*id);
        return tl::make_unexpected(given.error());
    }
    const auto location = given->headers.find("location");
    if (location == given->headers.end()) {
        kept_.remove(*id);
        return tl::make_unexpected(Refusal{.status = 503, .cause = ""});
    }
    const auto& at = location->second;
    stored["core"] = at.starts_with("/") ? settings_.nef_base + at : at;
    kept_.replace(*id, stored);
    return *id;
}

std::optional<QosSessions::Refusal> QosSessions::change(const std::string& id,
                                                        const json& session) {
    auto stored = kept_.get(id);
    if (!stored.has_value()) {
        return Refusal{.status = 404, .cause = ""};
    }
    const auto given = ask("PUT",
                           stored->at("core").get<std::string>(),
                           qos_for_core(session, settings_.callback_base + "/" + id).dump());
    if (!given.has_value()) {
        return given.error();
    }
    (*stored)["content"] = session;
    return kept_.replace(id, std::move(*stored))
               ? std::nullopt
               : std::optional(Refusal{.status = 404, .cause = ""});
}

bool QosSessions::end(const std::string& id) {
    const auto stored = kept_.get(id);
    if (!stored.has_value() || !kept_.remove(id)) {
        return false;
    }
    if (!worker_.try_post([this, at = stored->at("core").get<std::string>()] {
            if (!at.empty()) {
                static_cast<void>(ask("DELETE", at, "")); // logged there
            }
        })) {
        spdlog::warn("ees: a session with QoS stays at the NEF: too much to do");
    }
    return true;
}

bool QosSessions::notified(const std::string& id, const json& notification) {
    const auto stored = kept_.get(id);
    if (!stored.has_value()) {
        return false;
    }
    const auto uri = stored->at("content").value("notificationDestination", "");
    if (uri.empty()) {
        return true;
    }
    const json news{{"sessionId", id}, {"eventReports", notification.at("eventReports")}};
    if (!worker_.try_post([this, uri, news] {
            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            req.url = uri;
            req.headers.emplace("content-type", "application/json");
            req.body = news.dump();
            const auto resp = servers_.send(req);
            if (!resp.has_value() || resp->status / 100 != 2) {
                spdlog::warn("ees: news of a session with QoS were not taken: {}",
                             resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                              : resp.error());
            }
        })) {
        spdlog::warn("ees: news of a session with QoS are lost: too much to do");
    }
    return true;
}

} // namespace ees
