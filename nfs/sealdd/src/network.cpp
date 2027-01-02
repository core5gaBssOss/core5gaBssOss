#include "network.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

namespace sealdd {

using nlohmann::json;

namespace {

constexpr const char* kUnicast = "/ss-nra/v1/unicast-subscriptions";
constexpr const char* kBackground = "/ss-nra/v1/bdt-policy-configs";

std::int64_t end_of(const json& subscription) {
    const auto until = sbi_core::parse_rfc3339(subscription.value("duration", ""));
    return until
               ? std::chrono::duration_cast<std::chrono::seconds>(until->time_since_epoch()).count()
               : 0;
}

} // namespace

Partner::Partner(const std::string& nrf_base,
                 const std::string& instance_id,
                 const std::string& scope,
                 const sbi_core::http2::TlsConfig& tls)
    : scope_(scope), client_(tls),
      token_(client_, nrf_base + "/oauth2/token", instance_id, scope, "AF") {
    client_.set_timeouts(std::chrono::seconds(3), std::chrono::seconds(10));
}

std::optional<sbi_core::http2::ClientResponse>
Partner::ask(const std::string& method, const std::string& url, const json& body) {
    sbi_core::http2::ClientRequest out;
    out.method = method;
    out.url = url;
    if (const auto token = token_.get_bearer_token()) {
        out.headers.emplace("authorization", "Bearer " + *token);
    } else {
        spdlog::warn("sealdd: no access token for {}: {}", scope_, token.error());
    }
    if (!body.is_null()) {
        out.headers.emplace("content-type", "application/json");
        out.body = body.dump();
    }
    const auto resp = client_.send(out);
    if (!resp) {
        spdlog::warn("sealdd: {} does not answer: {}", url, resp.error());
        return std::nullopt;
    }
    return *resp;
}

Network::Network(Settings settings, Partner& seal) : settings_(std::move(settings)), seal_(seal) {}

Connections::Needs::Ordered Network::order(const Connection& one, const std::string& quality) {
    const auto resp = seal_.ask("POST",
                                settings_.seal_base + kUnicast,
                                {{"valTgtUe", one.user},
                                 {"uniQosReq", quality},
                                 {"notifUri", settings_.callback_base + kCallback + "/quality"}});
    if (!resp || resp->status != 201) {
        spdlog::warn("sealdd: the quality {} was not given: {}",
                     quality,
                     resp ? std::to_string(resp->status) : "no answer");
        return {};
    }
    const auto at = resp->headers.find("location");
    return {.id = at == resp->headers.end() ? "" : at->second,
            .until = end_of(json::parse(resp->body, nullptr, false))};
}

Connections::Needs::Ordered Network::longer(const Connection& one) {
    const auto resp = seal_.ask("PUT",
                                one.quality_id,
                                {{"valTgtUe", one.user},
                                 {"uniQosReq", one.quality},
                                 {"notifUri", settings_.callback_base + kCallback + "/quality"}});
    if (!resp || resp->status != 200) {
        return order(one, one.quality);
    }
    return {.id = one.quality_id, .until = end_of(json::parse(resp->body, nullptr, false))};
}

void Network::end(const std::string& uri) {
    const auto resp = seal_.ask("DELETE", uri, nullptr);
    if (!resp || (resp->status >= 300 && resp->status != 404)) {
        spdlog::warn("sealdd: an order at the network resource server was not ended");
    }
}

std::optional<Refusal>
Network::check(const Services& services, const std::string& caller, const json& content) {
    const auto own = mine(services, caller, {content.at("valServiceId").get<std::string>()});
    if (own.empty()) {
        return Refusal{
            .status = 403, .why = "the caller does not act for this service", .where = ""};
    }
    if (content.contains("valUeIds") == content.contains("valGroupId")) {
        return bad("it is for users or for a group", "/valUeIds");
    }
    for (const auto& id : content.value("valUeIds", json::array())) {
        if (own.front()->find({{"valUeId", id}}) == nullptr) {
            return Refusal{.status = 403, .why = "it is no user of this service", .where = ""};
        }
    }
    if (!content.at("notifUri").get<std::string>().starts_with("https://")) {
        return bad("it must be an https URI", "/notifUri");
    }
    if (content.value("policyGuidances", json::array()).size() > 1) {
        return Refusal{.status = 403, .why = "only one guidance is possible", .where = ""};
    }
    if (content.contains("area") && content.at("area").contains("nwAreaInfo")) {
        return Refusal{
            .status = 403, .why = "an area is possible by geography, not by cells", .where = ""};
    }
    return std::nullopt;
}

tl::expected<Network::Background, Refusal>
Network::background(const json& content, const std::string& key, const std::string& uri) {
    json wanted{{"valServId", content.at("valServiceId")},
                {"dataVolUe", content.at("dataVolume")},
                {"desiredGeoArea", content.value("area", json::object())},
                {"notifUri", settings_.callback_base + kCallback + "/background/" + key}};
    for (const char* who : {"valUeIds", "valGroupId"}) {
        if (content.contains(who)) {
            wanted[who] = content.at(who);
        }
    }
    if (content.contains("timeWnd")) {
        wanted["desiredTimeWindow"] = content.at("timeWnd");
    } else {
        const auto now = Clock::now();
        wanted["desiredTimeWindow"] = {
            {"startTime", sbi_core::format_rfc3339(now)},
            {"stopTime", sbi_core::format_rfc3339(now + settings_.window)}};
    }
    if (const auto& guidances = content.value("policyGuidances", json::array());
        !guidances.empty()) {
        wanted["policyGuidance"] = guidances.front();
    }
    const auto resp = uri.empty() ? seal_.ask("POST", settings_.seal_base + kBackground, wanted)
                                  : seal_.ask("PUT", uri, wanted);
    if (!resp) {
        return tl::make_unexpected(Refusal{
            .status = 503, .why = "the network resource server does not answer", .where = ""});
    }
    const auto made = json::parse(resp->body, nullptr, false);
    const auto at = resp->headers.find("location");
    if (resp->status >= 300 || !made.is_object() || (uri.empty() && at == resp->headers.end())) {
        const bool ours = resp->status == 400 || resp->status == 403;
        return tl::make_unexpected(
            Refusal{.status = ours ? static_cast<int>(resp->status) : 503,
                    .why = made.is_object() ? made.value("detail", "the network does not give it")
                                            : "the network does not give it",
                    .where = ""});
    }
    return Background{.uri = uri.empty() ? at->second : uri,
                      .window = made.value("grantTimeWindow", wanted.at("desiredTimeWindow"))};
}

} // namespace sealdd
