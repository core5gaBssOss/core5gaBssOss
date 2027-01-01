#include "contexts.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <set>
#include <utility>

#include "TS24558_Eecs_ServiceProvisioning_grp.hpp"
#include "TS29558_Eees_EECContextRelocation.hpp"

namespace ees {

using nlohmann::json;

namespace {

// Whether a SessionContexts names this server. Without one everything is meant.
bool named(const json& wanted, const json& used) {
    if (wanted.is_null()) {
        return true;
    }
    return std::ranges::any_of(wanted.at("sessCntxs"), [&](const json& one) {
        return one.at("easId") == used.at("easId") && one.at("endPt") == used.at("endPt") &&
               (!one.contains("acId") || one.at("acId") == used.at("acId"));
    });
}

} // namespace

tl::expected<std::vector<Peer>, std::string> parse_peers(const json& setting) {
    std::vector<Peer> out;
    std::set<std::string> names;
    try {
        for (const auto& one : setting) {
            Peer peer{.ees_id = one.at("ees_id").get<std::string>(),
                      .base_url = one.at("base_url").get<std::string>(),
                      .caller = one.value("caller", "")};
            if (peer.ees_id.empty() || !names.insert(peer.ees_id).second) {
                return tl::make_unexpected("ees_id is empty or there twice");
            }
            if (!peer.base_url.starts_with("https://")) {
                return tl::make_unexpected(peer.ees_id + ": base_url is no https address");
            }
            out.push_back(std::move(peer));
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

const Peer*
peer_of(const std::vector<Peer>& peers, const std::string& ees_id, const std::string& caller) {
    const auto it = std::ranges::find_if(peers, [&](const Peer& peer) {
        return !caller.empty() && peer.caller == caller && peer.ees_id == ees_id;
    });
    return it == peers.end() ? nullptr : &*it;
}

json context_of(const Client& client, const json& subscriptions, const json& wanted) {
    const auto& content = client.content;
    json out{{"eecId", content.at("eecId")}, {"cntxId", client.context_id}};
    for (const auto& [from, to] : {std::pair{"ueId", "ueId"},
                                   std::pair{"acProfs", "acProfs"},
                                   std::pair{"ueMobilityReq", "ueMobSuppInd"}}) {
        if (content.contains(from)) {
            out[to] = content.at(from);
        }
    }
    if (out.contains("acProfs") && out.at("acProfs").empty()) {
        out.erase("acProfs");
    }
    const auto ways = content.value("eecSvcContSupp", json::array());
    out["eecSrvContSupp"]["srvContSupp"] = !ways.empty();
    if (!ways.empty()) {
        out["eecSrvContSupp"]["acrScenarios"] = ways;
    }
    if (!subscriptions.empty()) {
        out["e1Subs"] = subscriptions;
    }
    for (const auto& [application, used] : client.used.items()) {
        json one{{"acId", application}, {"easId", used.at("easId")}, {"endPt", used.at("endPt")}};
        if (used.contains("ways")) {
            one["acrList"] = used.at("ways");
        }
        if (used.contains("group")) {
            one["appGrpId"] = used.at("group");
        }
        if (named(wanted, one)) {
            out["sessCntxs"]["sessCntxs"].push_back(std::move(one));
        }
    }
    return out;
}

void take_context(Client& client, const json& context) {
    client.content = {{"eecId", context.at("eecId")}};
    for (const auto& [from, to] : {std::pair{"ueId", "ueId"},
                                   std::pair{"acProfs", "acProfs"},
                                   std::pair{"ueMobSuppInd", "ueMobilityReq"}}) {
        if (context.contains(from)) {
            client.content[to] = context.at(from);
        }
    }
    const auto support = context.value("eecSrvContSupp", json::object());
    if (support.value("srvContSupp", false) && support.contains("acrScenarios")) {
        client.content["eecSvcContSupp"] = support.at("acrScenarios");
    }
    for (const auto& one : context.value("/sessCntxs/sessCntxs"_json_pointer, json::array())) {
        if (!one.contains("acId")) {
            continue; // whose it is nobody could say later
        }
        json used{{"easId", one.at("easId")}, {"endPt", one.at("endPt")}};
        if (one.contains("acrList")) {
            used["ways"] = one.at("acrList");
        }
        if (one.contains("appGrpId")) {
            used["group"] = one.at("appGrpId");
        }
        client.used[one.at("acId").get<std::string>()] = std::move(used);
    }
}

bool forget_sessions(Client& client, const json& wanted) {
    auto left = json::object();
    for (const auto& [application, used] : client.used.items()) {
        if (!named(wanted,
                   {{"acId", application},
                    {"easId", used.at("easId")},
                    {"endPt", used.at("endPt")}})) {
            left[application] = used;
        }
    }
    client.used = std::move(left);
    return client.used.empty();
}

Contexts::Contexts(std::vector<Peer> peers,
                   std::string own_ees_id,
                   const std::string& nrf_base,
                   const std::string& instance_id,
                   const sbi_core::http2::TlsConfig& tls)
    : peers_(std::move(peers)), own_ees_id_(std::move(own_ees_id)), client_(tls),
      token_(client_, nrf_base + "/oauth2/token", instance_id, "eees-eeccontextreloc", "AF"),
      sites_token_(
          client_, nrf_base + "/oauth2/token", instance_id, "eecs-targeteesdiscovery", "AF"),
      servers_token_(client_, nrf_base + "/oauth2/token", instance_id, "eees-easdiscovery", "AF"),
      details_token_(client_, nrf_base + "/oauth2/token", instance_id, "eees-acr-param", "AF") {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(2)); // a phone waits
}

std::optional<sbi_core::http2::ClientResponse> Contexts::send(sbi_core::http2::ClientRequest req,
                                                              sbi_core::OAuth2Client& token,
                                                              const std::string& whom) {
    const auto bearer = token.get_bearer_token();
    if (!bearer.has_value()) {
        spdlog::warn("ees: no token for {}: {}", whom, bearer.error());
        return std::nullopt;
    }
    req.headers.emplace("authorization", "Bearer " + *bearer);
    if (!req.body.empty()) {
        req.headers.emplace("content-type", "application/json");
    }
    auto resp = client_.send(req);
    if (!resp.has_value() || resp->status / 100 != 2) {
        spdlog::warn("ees: {} does not help a client to move: {}",
                     whom,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return std::nullopt;
    }
    return *resp;
}

std::optional<sbi_core::http2::ClientResponse> Contexts::call(const char* method,
                                                              const std::string& ees_id,
                                                              const std::string& path,
                                                              const std::string& body,
                                                              sbi_core::OAuth2Client& token) {
    const auto peer = std::ranges::find(peers_, ees_id, &Peer::ees_id);
    if (peer == peers_.end()) {
        spdlog::info("ees: the EES {} of a client is not one of the peers", ees_id);
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = peer->base_url + path;
    req.body = body;
    return send(std::move(req), token, "the EES " + ees_id);
}

void Contexts::send_details(const std::string& ees_id, json details) {
    details["requestorId"] = own_ees_id_;
    call("POST", ees_id, "/eees-acr-param/v1/send-acrparamsinfo", details.dump(), details_token_);
}

std::optional<Contexts::Next> Contexts::next_server(const std::string& ecs_base,
                                                    const std::string& eas_id,
                                                    const std::string& ue_id) {
    using sbi_core::uri::encode_query_value;
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = ecs_base +
              "/eecs-targeteesdiscovery/v1/ees-profiles?ees-id=" + encode_query_value(own_ees_id_) +
              "&eas-id=" + encode_query_value(eas_id) + "&ue-id=" + encode_query_value(ue_id);
    const auto sites = send(std::move(req), sites_token_, "the ECS");
    if (!sites.has_value()) {
        return std::nullopt;
    }
    // TS 23.558 8.8.3.2 step 3: the source EES asks, and it runs the move itself.
    const json wanted{{"requestorId", {{"eesId", own_ees_id_}}},
                      {"ueId", ue_id},
                      {"easDiscoveryFilter", {{"easChars", {{{"easId", eas_id}}}}}},
                      {"eesSvcContinuity", {"SOURCE_EES_EXECUTED"}}};
    try {
        const json found = json::parse(sites->body).get<sbi_gen::ECSServProvResp>();
        for (const auto& network : found.at("ednCnfgInfo")) {
            for (const auto& site : network.at("eess")) {
                const auto id = site.at("eesId").get<std::string>();
                const auto servers = call("POST",
                                          id,
                                          "/eees-easdiscovery/v1/eas-profiles/request-discovery",
                                          wanted.dump(),
                                          servers_token_);
                if (!servers.has_value() || servers->status == 204) {
                    continue;
                }
                const json there = json::parse(servers->body).get<sbi_gen::EasDiscoveryResp>();
                return Next{.ees_id = id, .server = there.at("discoveredEas").at(0).at("eas")};
            }
        }
    } catch (const json::exception& e) {
        spdlog::warn("ees: the answer about the next site is wrong: {}", e.what());
    }
    return std::nullopt;
}

std::optional<json> Contexts::pull(const std::string& ees_id, const std::string& context_id) {
    const auto resp = call("GET",
                           ees_id,
                           "/eees-eeccontextreloc/v1/eec-contexts?ees-id=" +
                               sbi_core::uri::encode_query_value(own_ees_id_) +
                               "&eec-cntx-id=" + sbi_core::uri::encode_query_value(context_id),
                           "",
                           token_);
    if (!resp.has_value()) {
        return std::nullopt;
    }
    try {
        // Its type, so that a wrong one is refused here.
        return json(json::parse(resp->body).get<sbi_gen::EECContext>());
    } catch (const json::exception& e) {
        spdlog::warn("ees: the context from the EES {} is wrong: {}", ees_id, e.what());
        return std::nullopt;
    }
}

std::optional<json>
Contexts::push(const std::string& ees_id, const json& context, const json& target_server) {
    const auto resp = call("POST",
                           ees_id,
                           "/eees-eeccontextreloc/v1/eec-contexts",
                           json{{"eesId", own_ees_id_},
                                {"eecCntx", context},
                                {"tgtEas", target_server},
                                {"acrScenariosSelReq", true}}
                               .dump(),
                           token_);
    if (!resp.has_value()) {
        return std::nullopt;
    }
    try {
        return resp->status == 204
                   ? json::object()
                   : json(json::parse(resp->body).get<sbi_gen::EECContextPushRes>());
    } catch (const json::exception& e) {
        spdlog::warn("ees: the answer of the EES {} is wrong: {}", ees_id, e.what());
        return std::nullopt;
    }
}

} // namespace ees
