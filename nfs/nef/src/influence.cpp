#include "influence.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <utility>

#include "qos_mapping.hpp"

namespace nef::influence {
namespace {

using nlohmann::json;
using sbi_core::http2::Response;
using Sub = sbi_gen::TrafficInfluSub_TrafficInfluence;

std::string address_of(const Sub& sub) {
    return sub.ipv4Addr.has_value() ? *sub.ipv4Addr : sub.ipv6Addr.value_or(std::string{});
}

std::string text(const json& object, const char* name) {
    const auto it = object.find(name);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

} // namespace

bool by_address(const Sub& sub) {
    return sub.ipv4Addr.has_value() || sub.ipv6Addr.has_value();
}

std::optional<std::string> invalid(const Sub& sub) {
    // TS29522_TrafficInfluence.yaml: exactly one of these names the traffic.
    const int traffic = (sub.afAppId ? 1 : 0) + (sub.trafficFilters ? 1 : 0) +
                        (sub.ethTrafficFilters ? 1 : 0) + (sub.trafficDataSets ? 1 : 0);
    if (traffic != 1) {
        return "exactly one of afAppId, trafficFilters, ethTrafficFilters or trafficDataSets "
               "shall be present";
    }
    // And exactly one of these the UE or UEs.
    const int target = (sub.ipv4Addr ? 1 : 0) + (sub.ipv6Addr ? 1 : 0) + (sub.macAddr ? 1 : 0) +
                       (sub.gpsi ? 1 : 0) + (sub.externalGroupId ? 1 : 0) + (sub.anyUeInd ? 1 : 0);
    if (target != 1) {
        return "exactly one of ipv4Addr, ipv6Addr, macAddr, gpsi, externalGroupId or anyUeInd "
               "shall be present";
    }
    if (sub.anyUeInd.has_value() && !*sub.anyUeInd) {
        return "anyUeInd is false and nothing else names a UE";
    }
    return std::nullopt;
}

std::string binding_query(const Sub& sub) {
    using sbi_core::uri::encode_query_value;
    // The BSF's query is by prefix for IPv6; an address is its /128.
    std::string q = sub.ipv4Addr.has_value()
                        ? "ipv4Addr=" + encode_query_value(*sub.ipv4Addr)
                        : "ipv6Prefix=" + encode_query_value(sub.ipv6Addr.value_or("") + "/128");
    if (sub.dnn.has_value()) {
        q += "&dnn=" + encode_query_value(*sub.dnn);
    }
    if (sub.snssai.has_value()) {
        q += "&snssai=" + encode_query_value(json(*sub.snssai).dump());
    }
    return q;
}

std::optional<std::string> pcf_of(const json& binding) {
    if (const auto points = binding.find("pcfIpEndPoints");
        points != binding.end() && points->is_array() && !points->empty()) {
        const auto& p = points->at(0);
        const auto port = std::to_string(p.value("port", 443));
        if (const auto v4 = text(p, "ipv4Address"); !v4.empty()) {
            return "https://" + v4 + ":" + port;
        }
        if (const auto v6 = text(p, "ipv6Address"); !v6.empty()) {
            return "https://[" + v6 + "]:" + port;
        }
    }
    if (const auto fqdn = text(binding, "pcfFqdn"); !fqdn.empty()) {
        return "https://" + fqdn;
    }
    return std::nullopt;
}

json app_session_request(const Sub& sub, const std::string& notif_uri) {
    // suppFeat 1: InfluenceOnTrafficRouting (TS 29.514 table 5.8-1).
    json out{{"notifUri", notif_uri}, {"suppFeat", "1"}};
    if (sub.ipv4Addr.has_value()) {
        out["ueIpv4"] = *sub.ipv4Addr;
    } else {
        out["ueIpv6"] = sub.ipv6Addr.value_or("");
    }
    if (sub.dnn.has_value()) {
        out["dnn"] = *sub.dnn;
    }
    if (sub.snssai.has_value()) {
        out["sliceInfo"] = *sub.snssai;
    }
    json routing = json::object();
    if (sub.trafficRoutes.has_value()) {
        routing["routeToLocs"] = *sub.trafficRoutes;
    }
    if (sub.tempValidities.has_value()) {
        routing["tempVals"] = *sub.tempValidities;
    }
    if (sub.afAppId.has_value()) {
        out["afAppId"] = *sub.afAppId;
        out["afRoutReq"] = routing;
        return out;
    }
    json component{{"medCompN", 1}, {"afRoutReq", routing}};
    if (sub.trafficFilters.has_value()) {
        for (const auto& flow : json(*sub.trafficFilters)) {
            const auto number = flow.at("flowId").get<long long>();
            component["medSubComps"][std::to_string(number)] = {
                {"fNum", number}, {"fDescs", flow.value("flowDescriptions", json::array())}};
        }
    }
    out["medComponents"]["1"] = component;
    return out;
}

json app_session_patch(const json& before, const json& after) {
    auto patch = merge_patch_between(before, after);
    const auto components = patch.find("medComponents");
    if (components == patch.end() || !components->is_object()) {
        return patch;
    }
    for (auto& [n, component] : components->items()) {
        if (!component.is_object()) {
            continue;
        }
        component["medCompN"] = std::stoll(n);
        if (const auto flows = component.find("medSubComps");
            flows != component.end() && flows->is_object()) {
            for (auto& [f, flow] : flows->items()) {
                if (flow.is_object()) {
                    flow["fNum"] = std::stoll(f);
                }
            }
        }
    }
    return patch;
}

Broker::Broker(Peers peers, sbi_core::http2::Client& client)
    : peers_(std::move(peers)), client_(client) {}

// The answer's body, with its Location in "location" and its status in "status".
tl::expected<json, Response>
Broker::ask(const std::string& method, const std::string& url, const json& body) {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    if (!body.is_null()) {
        req.headers.emplace("content-type",
                            method == "PATCH" ? "application/merge-patch+json"
                                              : "application/json");
        req.body = body.dump();
    }
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::warn("nef: {} {}: {}", method, url, resp.error());
        return tl::unexpected(
            sbi_core::http2::problem_response(504,
                                              "Gateway Timeout",
                                              "a function of the core did not answer",
                                              "TARGET_NF_NOT_REACHABLE"));
    }
    if (resp->status >= 300) {
        spdlog::warn("nef: {} {}: {} {}", method, url, resp->status, resp->body);
        const auto problem = json::parse(resp->body, nullptr, false);
        const auto cause = problem.is_object() ? text(problem, "cause") : std::string{};
        // TS 29.500 6.4.2.1 for overload and TS 29.522 4.4.7.2 for an application error: that one
        // is relayed. What only concerns the core (401, a 5xx without a cause) is not.
        if (cause.empty() || resp->status == 401 || resp->status == 429 || resp->status == 503) {
            return tl::unexpected(sbi_core::http2::problem_response(
                502,
                "Bad Gateway",
                "a function of the core answered " + std::to_string(resp->status),
                "INBOUND_SERVER_ERROR"));
        }
        return tl::unexpected(sbi_core::http2::problem_response(static_cast<int>(resp->status),
                                                                text(problem, "title"),
                                                                text(problem, "detail"),
                                                                cause));
    }
    json out{{"status", resp->status}};
    if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
        out["location"] = it->second;
    }
    out["body"] = json::parse(resp->body, nullptr, false);
    return out;
}

std::string Broker::influence_url(const std::string& key) const {
    // ADR-0606: the key is from the decoded request path.
    return peers_.udr_base_url + "/nudr-dr/v2/application-data/influenceData/" +
           sbi_core::uri::encode_path_segment(key);
}

std::optional<Broker::AtCore> Broker::at_core(const std::string& key) const {
    const std::lock_guard lock(mutex_);
    const auto it = at_core_.find(key);
    return it == at_core_.end() ? std::nullopt : std::optional(it->second);
}

std::optional<Response> Broker::remove(const std::string& key, const AtCore& what) {
    const auto gone = what.app_session.empty()
                          ? ask("DELETE", influence_url(key), nullptr)
                          : ask("POST", what.app_session + "/delete", json::object());
    return gone.has_value() || gone.error().status == 404 ? std::nullopt
                                                          : std::optional(gone.error());
}

std::optional<Response> Broker::to_pcf(const std::string& af_id,
                                       const std::string& sub_id,
                                       const std::optional<AtCore>& before,
                                       const Sub& sub) {
    const auto request =
        app_session_request(sub,
                            peers_.self_base_url + "/nnef-callback/v1/influence-notify/" +
                                sbi_core::uri::encode_path_segment(af_id) + "/" +
                                sbi_core::uri::encode_path_segment(sub_id));
    const auto ue = address_of(sub);
    AtCore now{.app_session = {}, .ue = ue, .request = request};
    if (before.has_value() && !before->app_session.empty() && before->ue == ue) {
        const auto patch = app_session_patch(before->request, request);
        if (!patch.empty()) {
            const auto changed = ask("PATCH", before->app_session, json{{"ascReqData", patch}});
            if (!changed.has_value()) {
                return changed.error();
            }
        }
        now.app_session = before->app_session;
    } else {
        auto pcf = peers_.pcf_base_url;
        if (!peers_.bsf_base_url.empty()) {
            const auto found =
                ask("GET",
                    peers_.bsf_base_url + "/nbsf-management/v1/pcfBindings?" + binding_query(sub),
                    nullptr);
            if (!found.has_value()) {
                return found.error();
            }
            const auto address = found->at("body").is_object() ? pcf_of(found->at("body"))
                                                               : std::optional<std::string>{};
            if (!address.has_value()) { // 204: no PDU session with this address
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "no PDU session has this UE address",
                                                         "PDU_SESSION_NOT_AVAILABLE");
            }
            pcf = *address;
            spdlog::info("nef: the BSF says the PCF of UE address {} is {}", ue, pcf);
        }
        const std::string collection = pcf + "/npcf-policyauthorization/v1/app-sessions";
        const auto created = ask("POST", collection, json{{"ascReqData", request}});
        if (!created.has_value()) {
            return created.error();
        }
        const auto location = text(*created, "location");
        now.app_session = collection + "/" + location.substr(location.rfind('/') + 1);
        spdlog::info(
            "nef: traffic influence for UE address {} is app session {}", ue, now.app_session);
        if (before.has_value()) {
            (void)remove(af_id + "-" + sub_id, *before);
        }
    }
    const std::lock_guard lock(mutex_);
    at_core_[af_id + "-" + sub_id] = std::move(now);
    return std::nullopt;
}

std::optional<Response>
Broker::to_udr(const std::string& key, const Sub& sub, const sbi_gen::TrafficInfluData& data) {
    json record = data;
    if (sub.anyUeInd.value_or(false)) {
        record["interGroupId"] = "AnyUE"; // TS 29.519 table 6.4.2.2-1 NOTE 5
    } else if (sub.gpsi.has_value()) {
        const auto id =
            ask("GET",
                peers_.udm_base_url + "/nudm-sdm/v2/" +
                    sbi_core::uri::encode_path_segment(*sub.gpsi) + "/id-translation-result",
                nullptr);
        if (!id.has_value()) {
            return id.error();
        }
        record["supi"] = text(id->at("body"), "supi");
    } else if (sub.externalGroupId.has_value()) {
        const auto id =
            ask("GET",
                peers_.udm_base_url + "/nudm-sdm/v2/group-data/group-identifiers?ext-group-id=" +
                    sbi_core::uri::encode_query_value(*sub.externalGroupId),
                nullptr);
        if (!id.has_value()) {
            return id.error();
        }
        record["interGroupId"] = text(id->at("body"), "intGroupId");
    } else { // macAddr
        return sbi_core::http2::problem_response(500,
                                                 "Internal Server Error",
                                                 "no PDU session has this MAC address (this core "
                                                 "has no Ethernet PDU sessions)",
                                                 "PDU_SESSION_NOT_AVAILABLE");
    }
    const auto stored = ask("PUT", influence_url(key), record);
    if (!stored.has_value()) {
        return stored.error();
    }
    spdlog::info("nef: traffic influence {} is in the UDR", key);
    return std::nullopt;
}

std::optional<Response> Broker::apply(const std::string& af_id,
                                      const std::string& sub_id,
                                      const Sub& sub,
                                      const sbi_gen::TrafficInfluData& data) {
    const auto key = af_id + "-" + sub_id;
    const auto before = at_core(key);
    if (by_address(sub)) {
        return to_pcf(af_id, sub_id, before, sub);
    }
    if (auto error = to_udr(key, sub, data)) {
        return error;
    }
    if (before.has_value() && !before->app_session.empty()) {
        (void)remove(key, *before);
    }
    const std::lock_guard lock(mutex_);
    at_core_[key] = AtCore{};
    return std::nullopt;
}

std::optional<Response> Broker::withdraw(const std::string& af_id, const std::string& sub_id) {
    const auto key = af_id + "-" + sub_id;
    if (const auto what = at_core(key)) {
        if (auto error = remove(key, *what)) {
            return error;
        }
    }
    const std::lock_guard lock(mutex_);
    at_core_.erase(key);
    return std::nullopt;
}

bool Broker::session_ended(const std::string& af_id, const std::string& sub_id) {
    const auto key = af_id + "-" + sub_id;
    const auto what = at_core(key);
    if (!what.has_value() || what->app_session.empty()) {
        return false;
    }
    (void)remove(key, *what); // TS 29.514 4.2.5.3: the AF then deletes the app session
    const std::lock_guard lock(mutex_);
    at_core_.erase(key);
    return true;
}

} // namespace nef::influence
