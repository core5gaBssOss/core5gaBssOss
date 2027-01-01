#include "capif_access_routes.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "TS29222_AEF_Security_API.hpp"
#include "TS29222_CAPIF_API_Invoker_Management_API.hpp"
#include "TS29222_CAPIF_API_Provider_Management_API.hpp"
#include "TS29222_CAPIF_Auditing_API.hpp"
#include "TS29222_CAPIF_Open_Discover_Service_API.hpp"
#include "TS29222_CAPIF_Routing_Info_API.hpp"
#include "capif_http.hpp"
#include "capif_logic.hpp"

namespace capif {

namespace {

const std::string kSecRoot = "/capif-security/v1";
const std::string kEventsRoot = "/capif-events/v1";
const std::string kLogRoot = "/api-invocation-logs/v1";
const std::string kAuditRoot = "/logs/v1";
const std::string kPolicyRoot = "/access-control-policy/v1";
const std::string kRoutingRoot = "/capif-routing-info/v1";
const std::string kOpenRoot = "/open-api-disc/v1";

using Role = sbi_gen::ApiProviderFuncRole;
using E = sbi_gen::CAPIFEvent;

std::optional<std::string> param(const http2::Request& req, const char* name) {
    const auto it = req.query_params.find(name);
    if (it == req.query_params.end()) {
        return std::nullopt;
    }
    return it->second;
}

http2::Response bad_param(const char* name, const std::string& why, const char* cause) {
    return http2::problem_response(400,
                                   "Bad Request",
                                   std::string(name) + ": " + why,
                                   cause,
                                   {sbi_core::invalid_query_param(name, why)});
}

http2::Response forbidden(const std::string& why) {
    return http2::problem_response(403, "Forbidden", why, std::nullopt);
}

// RFC 6749 5.2, AccessTokenErr.
std::vector<std::string> strings(const std::set<std::string>& s) {
    return {s.begin(), s.end()};
}

// TS 33.122 6.1 and 6.6: what the CCF sends goes over TLS only.
bool https(const std::string& uri) {
    return uri.starts_with("https://") && uri.size() > 8;
}

// The parts of a subscription this CCF honours (Enhanced_event_report); nullopt when it is fine.
std::optional<http2::Response> settle_subscription(sbi_gen::EventSubscription_CAPIF_Events_API& s,
                                                   const EventSubscriber& who,
                                                   const std::string& features) {
    if (s.events.empty()) {
        return invalid_ie("/events", "at least one event");
    }
    for (std::size_t i = 0; i < s.events.size(); ++i) {
        const auto at = "/events/" + std::to_string(i);
        const auto& e = s.events[i].value;
        if (e == E::API_INVOKER_ONBOARDING_CRITERIA_FAILED ||
            e == E::SERVICE_API_ONBOARDED_BY_API_INVOKERS_COUNT ||
            e == E::SERVICE_API_DISCOVERY_BY_API_INVOKERS_COUNT) {
            return invalid_ie(at, "needs the feature CAPIF_Ext1, which this CCF does not have");
        }
        if (!may_subscribe(who, e)) {
            return forbidden(who.id + " may not subscribe to " + e);
        }
    }
    if (!https(s.notificationDestination)) {
        return invalid_ie("/notificationDestination", "an https URI");
    }
    s.requestTestNotification = std::nullopt;
    s.websockNotifConfig = std::nullopt;
    if (!has_feature(features, kFeatureEnhancedEventReport)) {
        s.eventFilters = std::nullopt;
        s.eventReq = std::nullopt;
        return std::nullopt;
    }
    if (s.eventFilters && s.eventFilters->size() != s.events.size()) {
        return invalid_ie(
            "/eventFilters", "one entry for each entry of events", "OPTIONAL_IE_INCORRECT");
    }
    if (s.eventReq) {
        // Reports are sent when the event happens; what else ReportingInformation can ask for is
        // refused or, where it is an option, taken out of the answer.
        json have = *s.eventReq;
        if (have.value("notifMethod", "ON_EVENT_DETECTION") == "PERIODIC") {
            return invalid_ie("/eventReq/notifMethod",
                              "this CCF reports an event when it happens",
                              "OPTIONAL_IE_INCORRECT");
        }
        if (s.eventReq->monDur && !sbi_core::parse_rfc3339(*s.eventReq->monDur)) {
            return invalid_ie("/eventReq/monDur", "a DateTime", "OPTIONAL_IE_INCORRECT");
        }
        s.eventReq = json(patch_members(have, {"notifMethod", "maxReportNbr", "monDur"}))
                         .get<sbi_gen::ReportingInformation>();
    }
    return std::nullopt;
}

} // namespace

AccessApis::AccessApis(CapifStore& store,
                       sbi_core::jwt::Issuer& tokens,
                       Outbox& notices,
                       Outbox& aefs,
                       Interconnect& others,
                       AccessSettings settings,
                       Count count)
    : store_(store), tokens_(tokens), notices_(notices), aefs_(aefs), others_(others),
      settings_(std::move(settings)), count_(std::move(count)) {}

void AccessApis::add_routes(http2::Server& mutual, http2::Server& open) {
    add_security(mutual);
    add_events(mutual);
    add_logs(mutual);
    add_policies_and_routing(mutual);
    add_resource_owner(mutual);
    add_operation(mutual);
    add_open_discovery(open);
}

// ---- Who asks, and what is published -----------------------------------------------------------

std::optional<AccessApis::Function> AccessApis::function_of(const std::string& id) {
    if (id.empty()) {
        return std::nullopt;
    }
    const auto domain = store_.domain_of_function(id);
    const auto doc = domain ? store_.provider_domain(*domain) : std::nullopt;
    if (!doc || !doc->is_object()) {
        return std::nullopt;
    }
    for (const auto& f : doc->value("apiProvFuncs", json::array())) {
        if (f.value("apiProvFuncId", "") == id) {
            return Function{*domain, f.value("apiProvFuncRole", "")};
        }
    }
    return std::nullopt;
}

std::optional<AccessApis::Function> AccessApis::caller(const http2::Request& req,
                                                       const std::set<std::string>& roles) {
    auto f = function_of(req.peer_cert_cn);
    if (!f || !roles.contains(f->role)) {
        return std::nullopt;
    }
    return f;
}

std::string AccessApis::domain_of_publisher(const std::string& apf_id) {
    if (const auto* peer = others_.by_ccf_id(apf_id)) {
        return domain_of(*peer);
    }
    return store_.domain_of_function(apf_id).value_or("");
}

std::vector<AccessApis::PublishedApi> AccessApis::published() {
    std::vector<PublishedApi> out;
    for (const auto& doc : store_.service_apis()) {
        try {
            out.push_back({doc.at("api").get<sbi_gen::ServiceAPIDescription>(),
                           domain_of_publisher(doc.value("apfId", ""))});
        } catch (const json::exception&) {
            spdlog::warn("capif: a stored service API does not parse; skipped");
        }
    }
    return out;
}

std::optional<AccessApis::PublishedApi> AccessApis::published(const std::string& api_id) {
    const auto doc = store_.service_api(api_id);
    if (!doc || !doc->is_object()) {
        return std::nullopt;
    }
    try {
        return PublishedApi{doc->at("api").get<sbi_gen::ServiceAPIDescription>(),
                            domain_of_publisher(doc->value("apfId", ""))};
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

std::optional<std::vector<sbi_gen::ServiceAPIDescription>>
AccessApis::allowed(const std::string& invoker_id) {
    const auto doc = store_.invoker(invoker_id);
    if (!doc || !doc->is_object()) {
        return std::nullopt;
    }
    std::vector<sbi_gen::ServiceAPIDescription> out;
    // As it is published now: the list in the invoker's own document is from its onboarding.
    for (const auto& a :
         doc->value("/apiList/serviceAPIDescriptions"_json_pointer, json::array())) {
        if (auto p = published(a.value("apiId", ""))) {
            out.push_back(std::move(p->api));
        }
    }
    return out;
}

Scope AccessApis::scope_of(const std::string& invoker_id, const json& context, bool tokens_only) {
    Scope out;
    const auto apis = allowed(invoker_id);
    if (!apis) {
        return out;
    }
    const auto revoked = store_.revoked(invoker_id);
    const auto security = context.at("security").get<sbi_gen::ServiceSecurity>();
    for (const auto& info : security.securityInfo) {
        const auto now = choose(info, *apis, settings_.security_methods);
        if (!now.method || (tokens_only && now.method != sbi_gen::SecurityMethod::OAUTH)) {
            continue;
        }
        for (const auto& api : *apis) {
            if (now.api_ids.contains(*api.apiId) && !revoked.contains(*api.apiId)) {
                out[now.aef_id].try_emplace(api.apiName);
            }
        }
    }
    return out;
}

// ---- CAPIF_Security_API ------------------------------------------------------------------------

http2::Response
AccessApis::set_context(const std::string& invoker_id, const http2::Request& req, bool create) {
    if (req.peer_cert_cn != invoker_id) {
        return not_owner("the API invoker " + invoker_id);
    }
    if (auto r = wrong_media_type(req, kJson)) {
        return *r;
    }
    http2::Response err;
    auto body = http2::parse_json_body<sbi_gen::ServiceSecurity>(req, err);
    if (!body) {
        return err;
    }
    const auto apis = allowed(invoker_id);
    if (!apis) {
        return not_found("the onboarded API invoker " + invoker_id);
    }
    const auto before = store_.security_context(invoker_id);
    if (!create && !before) {
        return not_found("the security context of " + invoker_id);
    }
    if (body->securityInfo.empty()) {
        return invalid_ie("/securityInfo", "at least one entry");
    }
    if (!https(body->notificationDestination)) {
        return invalid_ie("/notificationDestination", "an https URI");
    }
    const auto features = negotiate_features(body->supportedFeatures, kSecurityFeatures);
    for (std::size_t i = 0; i < body->securityInfo.size(); ++i) {
        auto& info = body->securityInfo[i];
        const auto at = "/securityInfo/" + std::to_string(i);
        if (info.aefId.has_value() == info.interfaceDetails.has_value()) {
            return invalid_ie(at, "either aefId or interfaceDetails (TS 29.222 8.5.4.2.3 NOTE)");
        }
        if (info.prefSecurityMethods.empty()) {
            return invalid_ie(at + "/prefSecurityMethods", "at least one security method");
        }
        if (!has_feature(features, kFeatureSecurityInfoPerApi)) {
            info.apiId = std::nullopt;
        }
        info.authenticationInfo = std::nullopt;
        info.authorizationInfo = std::nullopt;
        info.selSecurityMethod = std::nullopt;
        const auto c = choose(info, *apis, settings_.security_methods);
        if (c.method) {
            info.selSecurityMethod = sbi_gen::SecurityMethod{*c.method};
        }
        // RNAA (TS 33.122 6.5.3.1): of the flows the API invoker has, those the AEF has too.
        if (info.grantType) {
            std::erase_if(*info.grantType,
                          [&c](const auto& g) { return !c.grants.contains(g.value); });
            if (!has_feature(features, kFeatureRnaa) || info.grantType->empty() ||
                c.method != sbi_gen::SecurityMethod::OAUTH) {
                info.grantType = std::nullopt;
            }
        }
    }
    body->requestTestNotification = std::nullopt;
    body->websockNotifConfig = std::nullopt;
    if (body->supportedFeatures) {
        body->supportedFeatures = features;
    }
    // A new negotiation does not give back what was revoked (CapifStore::revoked): that was the
    // AEF's decision.
    store_.set_security_context(invoker_id, json{{"security", json(*body)}});
    auto r = json_response(create ? 201 : 200, json(*body));
    if (create) {
        r.headers.emplace("location",
                          settings_.api_root + kSecRoot + "/trustedInvokers/" + invoker_id);
    }
    return r;
}

void AccessApis::revoke(const std::string& invoker_id,
                        const json& context,
                        const std::set<std::string>& api_ids,
                        const std::string& cause,
                        const std::string& asked_by,
                        bool tell_invoker) {
    const auto security = context.at("security").get<sbi_gen::ServiceSecurity>();
    std::vector<sbi_gen::ServiceAPIDescription> apis;
    for (const auto& id : api_ids) {
        if (auto p = published(id)) {
            apis.push_back(std::move(p->api));
        }
    }
    // The AEFs of the context where one of these service APIs is, with those service APIs.
    std::map<std::string, std::set<std::string>> at_aef;
    for (const auto& info : security.securityInfo) {
        const auto c = choose(info, apis, settings_.security_methods);
        at_aef[c.aef_id].insert(c.api_ids.begin(), c.api_ids.end());
    }
    for (const auto& [aef, ids] : at_aef) {
        if (ids.empty()) {
            continue;
        }
        sbi_gen::SecurityNotification n;
        n.apiInvokerId = invoker_id;
        n.aefId = aef;
        n.apiIds = strings(ids);
        n.cause.value = cause;
        if (tell_invoker) {
            notices_.add([url = std::string(security.notificationDestination),
                          body = json(n).dump()](Outbox& out) { out.send(url, body); });
        }
        if (aef == asked_by) {
            continue;
        }
        const auto api = std::ranges::find_if(
            apis, [&ids = ids](const auto& a) { return ids.contains(a.apiId.value_or("")); });
        const auto here = published(api == apis.end() ? "" : api->apiId.value_or(""));
        if (const auto* peer = others_.by_domain(here ? here->domain : "")) {
            // Its own CAPIF core function tells it.
            if (peer->cert_cn != asked_by) {
                aefs_.add(
                    [this, peer, path = kSecRoot + "/trustedInvokers/" + invoker_id](Outbox&) {
                        const auto r = others_.send(*peer, "DELETE", path);
                        if (!r || (r->status != 204 && r->status != 404)) {
                            spdlog::warn("capif: {} was not told of a revocation: {}",
                                         peer->ccf_id,
                                         r ? "status " + std::to_string(r->status) : r.error());
                        }
                    });
            }
            continue;
        }
        const auto root = api == apis.end() ? std::nullopt : aef_root(*api, aef);
        if (!root) {
            spdlog::warn("capif: AEF {} has no address: not told that {} is revoked, its tokens "
                         "end by themselves",
                         aef,
                         invoker_id);
            continue;
        }
        sbi_gen::RevokeAuthorizationReq ask;
        ask.revokeInfo = n;
        ask.supportedFeatures = "0";
        aefs_.add([url = *root + "/aef-security/v1/revoke-authorization",
                   body = json(ask).dump()](Outbox& out) { out.send(url, body); });
    }
    invoker_event(E::API_INVOKER_AUTHORIZATION_REVOKED, invoker_id);
    spdlog::info("capif: {} service API(s) revoked from API invoker {} ({})",
                 api_ids.size(),
                 invoker_id,
                 cause);
}

void AccessApis::add_security(http2::Server& server) {
    const auto resource = kSecRoot + "/trustedInvokers/{apiInvokerId}";

    // Obtain_Security_Method (5.6.2.2), CreateSecIndTrustedAPIInv, UpdateSecContIndAPIInv
    server.add_route("PUT", resource, [this](const http2::Request& req) {
        count_("CreateSecIndTrustedAPIInv");
        return set_context(req.path_params.at("apiInvokerId"), req, true);
    });
    server.add_route("POST", resource + "/update", [this](const http2::Request& req) {
        count_("UpdateSecContIndAPIInv");
        return set_context(req.path_params.at("apiInvokerId"), req, false);
    });

    // Obtain_API_Invoker_Info (5.6.2.4), GetSecIndTrustedAPIInv: an AEF, about itself.
    server.add_route("GET", resource, [this](const http2::Request& req) {
        count_("GetSecIndTrustedAPIInv");
        const auto id = req.path_params.at("apiInvokerId");
        // A peer CAPIF core function asks for its AEFs (TS 23.222 8.25.3.10).
        const auto* peer = others_.by_certificate(req.peer_cert_cn);
        if (peer == nullptr && !caller(req, {Role::AEF})) {
            return not_owner("a registered API exposing function");
        }
        const auto context = store_.security_context(id);
        const auto apis = allowed(id);
        if (!context || !apis) {
            if (peer == nullptr && !apis) {
                if (const auto info = info_from_peers(id, req.peer_cert_cn)) {
                    return json_response(200, *info);
                }
            }
            return not_found("the security context of " + id);
        }
        std::set<std::string> asks{req.peer_cert_cn};
        if (peer != nullptr) {
            asks.clear();
            for (const auto& p : published()) {
                if (p.domain == domain_of(*peer)) {
                    for (const auto& profile :
                         p.api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
                        asks.insert(profile.aefId);
                    }
                }
            }
        }
        const auto wants_it = [&req](const char* name) { return param(req, name) == "true"; };
        auto out = context->at("security").get<sbi_gen::ServiceSecurity>();
        const auto scope = scope_of(id, *context, false);
        std::vector<sbi_gen::SecurityInformation> mine;
        for (auto& info : out.securityInfo) {
            const auto aef = choose(info, *apis, settings_.security_methods).aef_id;
            if (!asks.contains(aef)) {
                continue;
            }
            info.aefId = aef; // also of one that was asked for by its interface
            info.interfaceDetails = std::nullopt;
            if (wants_it("authenticationInfo")) {
                // TS 33.122 6.5.2.2 and 6.5.2.3: "may return API invoker's root CA certificate".
                info.authenticationInfo = settings_.ca_cert_pem;
            }
            if (wants_it("authorizationInfo")) {
                // The YAML has a string without a format: the scope this API invoker has here.
                const auto here = scope.find(aef);
                info.authorizationInfo = here == scope.end()
                                             ? std::string{}
                                             : format_scope(Scope{{here->first, here->second}});
            }
            mine.push_back(std::move(info));
        }
        if (mine.empty()) {
            return not_found("a security context of " + id + " at this API exposing function");
        }
        out.securityInfo = std::move(mine);
        return json_response(200, json(out));
    });

    // Revoke_Authorization (5.6.2.5): of every service API, DeleteSecIndTrustedAPIInv. It is
    // served to a function of the domain that exposes all of them; one that exposes some of them
    // revokes those (below).
    server.add_route("DELETE", resource, [this](const http2::Request& req) {
        count_("DeleteSecIndTrustedAPIInv");
        const auto id = req.path_params.at("apiInvokerId");
        auto who = caller(req, {Role::AEF, Role::AMF});
        const auto* peer = others_.by_certificate(req.peer_cert_cn);
        if (peer != nullptr) {
            who = Function{domain_of(*peer), Role::AEF}; // TS 23.222 8.25.3.8
        }
        if (!who) {
            return not_owner("a registered API exposing or management function");
        }
        // A peer's API invoker that has access here.
        if (const auto foreign = store_.foreign_invoker(id); foreign && !allowed(id)) {
            const auto of = foreign->value("ccfId", "");
            if (peer == nullptr || of != peer->ccf_id) {
                return forbidden("an API invoker of " + of +
                                 ": revoke the service APIs of this domain by /delete");
            }
            store_.delete_foreign_invoker(id);
            store_.delete_revoked(id);
            for (const auto& p : published()) {
                for (const auto& profile :
                     p.api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
                    const auto scope = parse_scope(foreign->value("scope", ""));
                    const auto at = scope ? scope->find(profile.aefId) : Scope::const_iterator{};
                    const auto root = aef_root(p.api, profile.aefId);
                    if (!scope || at == scope->end() || !at->second.contains(p.api.apiName) ||
                        !root) {
                        continue;
                    }
                    sbi_gen::RevokeAuthorizationReq ask;
                    ask.revokeInfo.apiInvokerId = id;
                    ask.revokeInfo.aefId = profile.aefId;
                    ask.revokeInfo.apiIds = {*p.api.apiId};
                    ask.revokeInfo.cause.value =
                        sbi_gen::Cause_CAPIF_Security_API::UNEXPECTED_REASON;
                    ask.supportedFeatures = "0";
                    aefs_.add([url = *root + "/aef-security/v1/revoke-authorization",
                               body = json(ask).dump()](Outbox& out) { out.send(url, body); });
                }
            }
            return no_content();
        }
        const auto context = store_.security_context(id);
        const auto apis = allowed(id);
        if (!context || !apis) {
            return not_found("the security context of " + id);
        }
        std::set<std::string> ids;
        const auto security = context->at("security").get<sbi_gen::ServiceSecurity>();
        for (const auto& info : security.securityInfo) {
            const auto c = choose(info, *apis, settings_.security_methods);
            const bool others_api = std::ranges::any_of(c.api_ids, [&](const auto& api_id) {
                const auto p = published(api_id);
                return p && p->domain != who->domain;
            });
            if (others_api) {
                return forbidden("the security context also has service APIs of another API "
                                 "provider domain: revoke those of this domain by /delete");
            }
            ids.insert(c.api_ids.begin(), c.api_ids.end());
        }
        store_.add_revoked(id, ids);
        store_.delete_security_context(id);
        revoke(id,
               *context,
               ids,
               sbi_gen::Cause_CAPIF_Security_API::UNEXPECTED_REASON,
               req.peer_cert_cn,
               true);
        return no_content();
    });

    // Revoke_Authorization of some service APIs, DeleteAuthIndAPIInvForAPIs.
    server.add_route("POST", resource + "/delete", [this](const http2::Request& req) {
        count_("DeleteAuthIndAPIInvForAPIs");
        const auto id = req.path_params.at("apiInvokerId");
        auto who = caller(req, {Role::AEF, Role::AMF});
        const auto* peer = others_.by_certificate(req.peer_cert_cn);
        if (peer != nullptr) {
            who = Function{domain_of(*peer), Role::AEF}; // TS 23.222 8.25.3.8
        }
        if (!who) {
            return not_owner("a registered API exposing or management function");
        }
        if (auto r = wrong_media_type(req, kJson)) {
            return *r;
        }
        http2::Response err;
        const auto body = http2::parse_json_body<sbi_gen::SecurityNotification>(req, err);
        if (!body) {
            return err;
        }
        if (body->apiInvokerId != id) {
            return invalid_ie("/apiInvokerId", "shall be " + id);
        }
        if (body->apiIds.empty()) {
            return invalid_ie("/apiIds", "at least one service API");
        }
        for (std::size_t i = 0; i < body->apiIds.size(); ++i) {
            const auto api = published(body->apiIds[i]);
            if (!api || api->domain != who->domain) {
                return invalid_ie("/apiIds/" + std::to_string(i),
                                  "not a service API that this API provider domain published");
            }
        }
        const std::set<std::string> now(body->apiIds.begin(), body->apiIds.end());
        const auto context = store_.security_context(id);
        if (!context || !allowed(id)) {
            const auto foreign = store_.foreign_invoker(id);
            const auto* home = foreign ? others_.by_ccf_id(foreign->value("ccfId", "")) : nullptr;
            if (home == nullptr) {
                return not_found("the security context of " + id);
            }
            // The API invoker is onboarded at a peer: that one tells it (8.25.3.8 steps 4 to 6).
            store_.add_revoked(id, now);
            std::vector<std::string> theirs;
            for (const auto& api_id : now) {
                if (const auto there = others_.id_at(*home, api_id)) {
                    theirs.push_back(*there);
                }
            }
            if (!theirs.empty()) {
                aefs_.add([this,
                           home,
                           path = kSecRoot + "/trustedInvokers/" + id + "/delete",
                           text = json{{"apiInvokerId", id},
                                       {"apiIds", theirs},
                                       {"cause", body->cause.value}}
                                      .dump()](Outbox&) {
                    const auto r = others_.send(*home, "POST", path, text);
                    if (!r || r->status != 204) {
                        spdlog::warn("capif: {} was not told of a revocation: {}",
                                     home->ccf_id,
                                     r ? "status " + std::to_string(r->status) : r.error());
                    }
                });
            }
            auto infos = json::array();
            for (const auto& [aef, names] :
                 parse_scope(foreign->value("scope", "")).value_or(Scope{})) {
                infos.push_back({{"aefId", aef}, {"prefSecurityMethods", json::array({"OAUTH"})}});
            }
            revoke(id,
                   json{{"security", {{"securityInfo", infos}, {"notificationDestination", ""}}}},
                   now,
                   body->cause.value,
                   req.peer_cert_cn,
                   false);
            return no_content();
        }
        store_.add_revoked(id, now);
        revoke(id, *context, now, body->cause.value, req.peer_cert_cn, true);
        return no_content();
    });

    // Obtain_Authorization (5.6.2.3), GetOAuthIndAPIInv: the OAuth 2.0 token endpoint.
    server.add_route("POST",
                     kSecRoot + "/securities/{securityId}/token",
                     [this](const http2::Request& req) { return token(req); });
}

void AccessApis::offboarded(const std::string& invoker_id, const std::set<std::string>& api_ids) {
    if (const auto context = store_.security_context(invoker_id)) {
        store_.delete_security_context(invoker_id);
        revoke(invoker_id,
               *context,
               api_ids,
               sbi_gen::Cause_CAPIF_Security_API::UNEXPECTED_REASON,
               "",
               false);
    }
    store_.delete_revoked(invoker_id);
    // Its own subscriptions end with it.
    for (const auto& s : store_.event_subscriptions()) {
        if (s.value("subscriber", "") == invoker_id) {
            store_.delete_event_subscription(s.at("id").get<std::string>());
        }
    }
    invoker_event(E::API_INVOKER_OFFBOARDED, invoker_id);
}

void AccessApis::domain_gone(const std::string& provider_domain) {
    for (const auto& s : store_.event_subscriptions()) {
        if (s.value("domain", "") == provider_domain) {
            store_.delete_event_subscription(s.at("id").get<std::string>());
        }
    }
}

// ---- CAPIF_Events_API --------------------------------------------------------------------------

void AccessApis::tell(Event event) {
    notices_.add([this, event = std::move(event)](Outbox& out) {
        for (const auto& doc : store_.event_subscriptions()) {
            const auto id = doc.at("id").get<std::string>();
            const EventSubscriber who{doc.value("subscriber", ""), doc.value("domain", "")};
            const auto sub =
                doc.at("subscription").get<sbi_gen::EventSubscription_CAPIF_Events_API>();
            if (sub.eventReq && sub.eventReq->monDur) {
                const auto end = sbi_core::parse_rfc3339(*sub.eventReq->monDur);
                if (end && *end <= std::chrono::system_clock::now()) {
                    store_.delete_event_subscription(id);
                    continue;
                }
            }
            if (!wants(who,
                       sub.events,
                       sub.eventFilters.value_or(std::vector<sbi_gen::CAPIFEventFilter>{}),
                       event)) {
                continue;
            }
            sbi_gen::EventNotification_CAPIF_Events_API n;
            n.subscriptionId = id;
            n.events.value = event.type;
            const auto features = sub.supportedFeatures.value_or("0");
            if (has_feature(features, kFeatureEnhancedEventReport)) {
                auto detail = event.detail;
                if (event.type != E::SERVICE_API_UPDATE &&
                    !has_feature(features, kFeatureApiStatusMonitoring)) {
                    detail.serviceAPIDescriptions = std::nullopt;
                }
                n.eventDetail = std::move(detail);
            }
            out.send(sub.notificationDestination, json(n).dump());
            if (!sub.eventReq) {
                continue;
            }
            const json req = *sub.eventReq;
            const auto limit = req.value("notifMethod", "") == "ONE_TIME"
                                   ? std::int64_t{1}
                                   : req.value("maxReportNbr", std::int64_t{0});
            if (limit > 0 && store_.count_event_report(id) >= limit) {
                store_.delete_event_subscription(id);
            }
        }
    });
}

void AccessApis::api_event(const std::string& type,
                           const sbi_gen::ServiceAPIDescription& api,
                           const std::string& provider_domain) {
    Event e;
    e.type = type;
    e.api_id = api.apiId.value_or("");
    e.provider_domain = provider_domain;
    if (type != E::SERVICE_API_UPDATE) {
        e.detail.apiIds = std::vector<std::string>{e.api_id};
    }
    e.detail.serviceAPIDescriptions = std::vector<sbi_gen::ServiceAPIDescription>{for_invoker(api)};
    tell(std::move(e));
}

void AccessApis::invoker_event(const std::string& type, const std::string& invoker_id) {
    Event e;
    e.type = type;
    e.invoker_id = invoker_id;
    e.detail.apiInvokerIds = std::vector<std::string>{invoker_id};
    tell(std::move(e));
}

void AccessApis::add_events(http2::Server& server) {
    const auto collection = kEventsRoot + "/{subscriberId}/subscriptions";
    const auto resource = collection + "/{subscriptionId}";

    // The subscriber: the function or the API invoker of the certificate, and it alone.
    const auto subscriber = [this](const http2::Request& req) -> std::optional<EventSubscriber> {
        const auto id = req.path_params.at("subscriberId");
        if (id.empty() || req.peer_cert_cn != id) {
            return std::nullopt;
        }
        if (const auto f = function_of(id)) {
            return EventSubscriber{id, f->domain};
        }
        if (store_.invoker(id)) {
            return EventSubscriber{id, ""};
        }
        return std::nullopt;
    };
    const auto mine = [this](const http2::Request& req) -> std::optional<json> {
        auto doc = store_.event_subscription(req.path_params.at("subscriptionId"));
        if (!doc || doc->value("subscriber", "") != req.path_params.at("subscriberId")) {
            return std::nullopt;
        }
        return doc;
    };
    // Takes `next` in place of the subscription, after the same checks as a new one.
    const auto replace = [this](const std::string& id,
                                const EventSubscriber& who,
                                sbi_gen::EventSubscription_CAPIF_Events_API next,
                                const json& before) {
        const auto features =
            before.at("subscription").value("supportedFeatures", std::string("0"));
        if (auto r = settle_subscription(next, who, features)) {
            return *r;
        }
        next.supportedFeatures = features;
        json doc = before;
        doc["subscription"] = json(next);
        if (!store_.replace_event_subscription(id, doc)) {
            return not_found("event subscription " + id);
        }
        return json_response(200, json(next));
    };

    // Subscribe_Event (5.4.2.2)
    server.add_route("POST", collection, [this, subscriber](const http2::Request& req) {
        count_("CreateIndCAPIFEventsSubscription");
        const auto who = subscriber(req);
        if (!who) {
            return not_owner("the subscriber " + req.path_params.at("subscriberId"));
        }
        if (auto r = wrong_media_type(req, kJson)) {
            return *r;
        }
        http2::Response err;
        auto body = http2::parse_json_body<sbi_gen::EventSubscription_CAPIF_Events_API>(req, err);
        if (!body) {
            return err;
        }
        const auto features = negotiate_features(body->supportedFeatures, kEventFeatures);
        if (auto r = settle_subscription(*body, *who, features)) {
            return *r;
        }
        body->supportedFeatures = features;
        const auto id = sbi_core::generate_uuid_v4();
        if (!store_.create_event_subscription(id,
                                              json{{"subscriber", who->id},
                                                   {"domain", who->provider_domain},
                                                   {"subscription", json(*body)}},
                                              settings_.max_event_subscriptions)) {
            return store_full("event subscriptions");
        }
        auto r = json_response(201, json(*body));
        r.headers.emplace(
            "location", settings_.api_root + kEventsRoot + "/" + who->id + "/subscriptions/" + id);
        return r;
    });

    // Update_Event_Subscription (5.4.2.5)
    server.add_route("PUT", resource, [this, subscriber, mine, replace](const http2::Request& req) {
        count_("UpdateIndCAPIFEventsSubscription");
        const auto who = subscriber(req);
        if (!who) {
            return not_owner("the subscriber " + req.path_params.at("subscriberId"));
        }
        if (auto r = wrong_media_type(req, kJson)) {
            return *r;
        }
        http2::Response err;
        auto body = http2::parse_json_body<sbi_gen::EventSubscription_CAPIF_Events_API>(req, err);
        if (!body) {
            return err;
        }
        const auto id = req.path_params.at("subscriptionId");
        const auto before = mine(req);
        if (!before) {
            return not_found("event subscription " + id);
        }
        return replace(id, *who, std::move(*body), *before);
    });
    server.add_route(
        "PATCH", resource, [this, subscriber, mine, replace](const http2::Request& req) {
            count_("ModifyIndCAPIFEventsSubscription");
            const auto who = subscriber(req);
            if (!who) {
                return not_owner("the subscriber " + req.path_params.at("subscriberId"));
            }
            if (auto r = wrong_media_type(req, kMergePatch)) {
                return *r;
            }
            http2::Response err;
            if (!http2::parse_json_body<sbi_gen::EventSubscriptionPatch>(req, err)) {
                return err;
            }
            const auto id = req.path_params.at("subscriptionId");
            const auto before = mine(req);
            if (!before) {
                return not_found("event subscription " + id);
            }
            json merged = before->at("subscription");
            merged.merge_patch(
                patch_members(json::parse(req.body),
                              {"events", "eventFilters", "eventReq", "notificationDestination"}));
            try {
                return replace(
                    id, *who, merged.get<sbi_gen::EventSubscription_CAPIF_Events_API>(), *before);
            } catch (const json::exception& e) {
                return http2::problem_response(400,
                                               "Bad Request",
                                               std::string("the patched resource is invalid: ") +
                                                   e.what(),
                                               http2::dto_error_cause(e));
            }
        });

    // Unsubscribe_Event (5.4.2.3)
    server.add_route("DELETE", resource, [this, subscriber, mine](const http2::Request& req) {
        count_("DeleteIndCAPIFEventsSubscription");
        if (!subscriber(req)) {
            return not_owner("the subscriber " + req.path_params.at("subscriberId"));
        }
        const auto id = req.path_params.at("subscriptionId");
        if (!mine(req) || !store_.delete_event_subscription(id)) {
            return not_found("event subscription " + id);
        }
        return no_content();
    });
}

// ---- CAPIF_Logging_API_Invocation_API and CAPIF_Auditing_API -----------------------------------

void AccessApis::add_logs(http2::Server& server) {
    // Log_API_Invocation (5.8.2.2), CreateLogEntServAPIInv
    server.add_route("POST", kLogRoot + "/{aefId}/logs", [this](const http2::Request& req) {
        count_("CreateLogEntServAPIInv");
        const auto aef = req.path_params.at("aefId");
        const auto who = caller(req, {Role::AEF});
        if (!who || req.peer_cert_cn != aef) {
            return not_owner("the API exposing function " + aef);
        }
        if (auto r = wrong_media_type(req, kJson)) {
            return *r;
        }
        http2::Response err;
        auto body = http2::parse_json_body<sbi_gen::InvocationLog>(req, err);
        if (!body) {
            return err;
        }
        if (body->aefId != aef) {
            return invalid_ie("/aefId", "shall be " + aef);
        }
        if (body->logs.empty()) {
            return invalid_ie("/logs", "at least one entry");
        }
        for (std::size_t i = 0; i < body->logs.size(); ++i) {
            const auto api = published(body->logs[i].apiId);
            if (!api || api->domain != who->domain) {
                return invalid_ie("/logs/" + std::to_string(i) + "/apiId",
                                  "not a service API of this API provider domain");
            }
        }
        const auto id = sbi_core::generate_uuid_v4();
        store_.add_log(json{{"id", id}, {"domain", who->domain}, {"log", json(*body)}},
                       settings_.max_invocation_logs);
        // One event for each service API and outcome in it.
        std::map<std::pair<std::string, bool>, sbi_gen::InvocationLog> groups;
        for (const auto& l : body->logs) {
            auto& g = groups[{l.apiId, l.result.starts_with("2")}];
            g.aefId = body->aefId;
            g.apiInvokerId = body->apiInvokerId;
            g.logs.push_back(l);
        }
        for (auto& [key, log] : groups) {
            Event e;
            e.type =
                key.second ? E::SERVICE_API_INVOCATION_SUCCESS : E::SERVICE_API_INVOCATION_FAILURE;
            e.api_id = key.first;
            e.invoker_id = body->apiInvokerId;
            e.aef_id = aef;
            e.provider_domain = who->domain;
            e.detail.invocationLogs = std::vector<sbi_gen::InvocationLog>{std::move(log)};
            tell(std::move(e));
        }
        if (body->supportedFeatures) {
            body->supportedFeatures = "0"; // table 8.7.6-1's SliceBasedAPIExposure is not here
        }
        auto r = json_response(201, json(*body));
        r.headers.emplace("location", settings_.api_root + kLogRoot + "/" + aef + "/logs/" + id);
        return r;
    });

    // Query_API_Invocation_Log (5.9.2.2), GET /apiInvocationLogs: an API management function gets
    // the calls of its own domain's service APIs, and of those that "log_readers" lets it read.
    server.add_route("GET", kAuditRoot + "/apiInvocationLogs", [this](const http2::Request& req) {
        count_("GetInvocationLogs");
        const auto who = caller(req, {Role::AMF});
        if (!who) {
            return not_owner("a registered API management function");
        }
        for (const char* p : {"src-interface", "dest-interface", "net-slice-info"}) {
            if (param(req, p)) {
                return bad_param(p, "not supported by this CCF", "OPTIONAL_QUERY_PARAM_INCORRECT");
            }
        }
        LogQuery q;
        for (const auto& [name, to] :
             {std::pair{"time-range-start", &q.from}, std::pair{"time-range-end", &q.to}}) {
            if (const auto text = param(req, name)) {
                *to = sbi_core::parse_rfc3339(*text);
                if (!*to) {
                    return bad_param(name, "a DateTime", "OPTIONAL_QUERY_PARAM_INCORRECT");
                }
            }
        }
        q.aef_id = param(req, "aef-id");
        q.api_invoker_id = param(req, "api-invoker-id");
        q.api_id = param(req, "api-id");
        q.api_name = param(req, "api-name");
        q.api_version = param(req, "api-version");
        q.protocol = param(req, "protocol");
        q.operation = param(req, "operation");
        q.result = param(req, "result");
        q.resource_name = param(req, "resource-name");
        const auto features = negotiate_features(param(req, "supported-features"), kAuditFeatures);

        const auto reader = settings_.log_readers.find(who->domain);
        const auto may_read = [&](const std::string& domain) {
            return domain == who->domain ||
                   (reader != settings_.log_readers.end() &&
                    (reader->second.contains(domain) || reader->second.contains("*")));
        };
        // One InvocationLog for each API exposing function and API invoker.
        std::map<std::pair<std::string, std::string>, sbi_gen::InvocationLog> found;
        constexpr long long kPage = 1000;
        for (long long at = 0;; at += kPage) {
            const auto page = store_.logs(at, kPage);
            for (const auto& doc : page) {
                if (!doc.is_object() || !may_read(doc.value("domain", ""))) {
                    continue;
                }
                auto m = matching(doc.at("log").get<sbi_gen::InvocationLog>(), q);
                if (!m) {
                    continue;
                }
                auto [it, fresh] = found.try_emplace({m->aefId, m->apiInvokerId}, *m);
                if (!fresh) {
                    it->second.logs.insert(it->second.logs.end(), m->logs.begin(), m->logs.end());
                }
            }
            if (static_cast<long long>(page.size()) < kPage) {
                break;
            }
        }
        if (found.empty()) {
            return not_found("a log of an API invocation with these properties");
        }
        json out;
        if (has_feature(features, kFeatureEnQueryInvokeLog)) {
            out["multipleInvocationLogs"] = json::array();
            for (const auto& [key, log] : found) {
                out["multipleInvocationLogs"].push_back(json(log));
            }
        } else if (found.size() == 1) {
            out = json(found.begin()->second);
        } else {
            // Table 8.8.4.4.1-1: without the feature the answer holds one InvocationLog, of one
            // AEF and one API invoker. A part of what was found would look like all of it.
            return bad_param("supported-features",
                             "several API exposing functions or API invokers match: ask for the "
                             "feature EnQueryInvokeLog, or name them",
                             "OPTIONAL_QUERY_PARAM_INCORRECT");
        }
        if (param(req, "supported-features")) {
            out["supportedFeatures"] = features;
        }
        return json_response(200, out);
    });
}

// ---- CAPIF_Access_Control_Policy_API and CAPIF_Routing_Info_API --------------------------------

std::vector<sbi_gen::ApiInvokerPolicy> AccessApis::policies_of(const PublishedApi& api) {
    std::vector<sbi_gen::ApiInvokerPolicy> out;
    for (const auto& doc : store_.invokers()) {
        const auto id = doc.value("apiInvokerId", "");
        const auto list = doc.value("/apiList/serviceAPIDescriptions"_json_pointer, json::array());
        const bool has_it = std::ranges::any_of(
            list, [&](const auto& a) { return a.value("apiId", "") == api.api.apiId; });
        if (!has_it) {
            continue;
        }
        if (auto p = policy_of(settings_.policies, api.api.apiName, id)) {
            out.push_back(std::move(*p));
        }
    }
    for (const auto& doc : store_.foreign_invokers()) {
        const auto scope = parse_scope(doc.value("scope", ""));
        const auto id = doc.value("apiInvokerId", "");
        const bool has_it = scope && std::ranges::any_of(*scope, [&](const auto& section) {
                                return section.second.contains(api.api.apiName);
                            });
        if (auto p = has_it ? policy_of(settings_.policies, api.api.apiName, id) : std::nullopt) {
            out.push_back(std::move(*p));
        }
    }
    return out;
}

void AccessApis::tell_policies() {
    for (const auto& api : published()) {
        json rules = json::array();
        for (const auto& r : settings_.policies) {
            if (r.api_name == "*" || r.api_name == api.api.apiName) {
                rules.push_back(json{
                    {"api", r.api_name}, {"invoker", r.api_invoker_id}, {"p", json(r.policy)}});
            }
        }
        const auto id = api.api.apiId.value_or("");
        const auto now = rules.dump();
        const auto told = store_.told_policy(id);
        if (told == now || (!told && rules.empty())) {
            continue;
        }
        store_.set_told_policy(id, now);
        Event e;
        e.type =
            rules.empty() ? E::ACCESS_CONTROL_POLICY_UNAVAILABLE : E::ACCESS_CONTROL_POLICY_UPDATE;
        e.api_id = id;
        e.provider_domain = api.domain;
        sbi_gen::AccessControlPolicyListExt list;
        list.apiId = id;
        if (auto p = policies_of(api); !p.empty()) {
            list.apiInvokerPolicies = std::move(p);
        }
        e.detail.accCtrlPolList = std::move(list);
        tell(std::move(e));
    }
}

void AccessApis::api_gone(const sbi_gen::ServiceAPIDescription& api,
                          const std::string& provider_domain) {
    store_.delete_told_policy(api.apiId.value_or(""));
    api_event(E::SERVICE_API_UNAVAILABLE, api, provider_domain);
}

void AccessApis::add_policies_and_routing(http2::Server& server) {
    // The service API {serviceApiId} when the caller is the AEF "aef-id" and exposes it.
    const auto exposed = [this](const http2::Request& req,
                                PublishedApi& out) -> std::optional<http2::Response> {
        const auto aef = param(req, "aef-id");
        if (!aef) {
            return bad_param("aef-id", "missing", "MANDATORY_QUERY_PARAM_MISSING");
        }
        const auto who = caller(req, {Role::AEF});
        if (!who || req.peer_cert_cn != *aef) {
            return not_owner("the API exposing function " + *aef);
        }
        const auto id = req.path_params.at("serviceApiId");
        auto api = published(id);
        if (!api || api->domain != who->domain) {
            return not_found("the service API " + id + " of this API provider domain");
        }
        out = std::move(*api);
        return std::nullopt;
    };

    // Obtain_Access_Control_Policy (5.10.2.2)
    server.add_route("GET",
                     kPolicyRoot + "/accessControlPolicyList/{serviceApiId}",
                     [this, exposed](const http2::Request& req) {
                         count_("GetAccessControlPolicyList");
                         PublishedApi api;
                         if (auto r = exposed(req, api)) {
                             return *r;
                         }
                         sbi_gen::AccessControlPolicyList out;
                         std::vector<sbi_gen::ApiInvokerPolicy> list;
                         if (const auto invoker = param(req, "api-invoker-id")) {
                             if (auto p =
                                     policy_of(settings_.policies, api.api.apiName, *invoker)) {
                                 list.push_back(std::move(*p));
                             }
                         } else {
                             list = policies_of(api);
                         }
                         if (!list.empty()) {
                             out.apiInvokerPolicies = std::move(list);
                         }
                         return json_response(200, json(out));
                     });

    // Obtain_Routing_Info (5.12.2.2): one rule for each AEF profile published. The profiles name
    // no ranges of source addresses, so a rule takes every source (table 8.10.4.2.3-1 NOTE).
    server.add_route("GET",
                     kRoutingRoot + "/service-apis/{serviceApiId}",
                     [this, exposed](const http2::Request& req) {
                         count_("GetRoutingInfo");
                         PublishedApi api;
                         if (auto r = exposed(req, api)) {
                             return *r;
                         }
                         sbi_gen::RoutingInfo out;
                         for (auto& p :
                              api.api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
                             sbi_gen::RoutingRule rule;
                             rule.aefProfile = p;
                             out.routingRules.push_back(std::move(rule));
                         }
                         if (out.routingRules.empty()) {
                             return not_found("an AEF profile of the service API");
                         }
                         return json_response(200, json(out));
                     });
}

// ---- CAPIF_Open_Discover_Service_API -----------------------------------------------------------

void AccessApis::add_open_discovery(http2::Server& server) {
    // Open_Discover_Service_API (5.13.2.2), GetServAPIs. TS 29.222 8.11.8 leaves its security open;
    // here everybody may ask who reaches the listener that API invokers onboard at. It tells which
    // service APIs there are and not where: an OpenAefProfile has no address.
    server.add_route(
        "GET",
        kOpenRoot + "/service-apis",
        [this](const http2::Request& req) {
            count_("GetServAPIs");
            for (const char* p :
                 {"api-versions", "api-supported-features", "service-kpis", "res-ops"}) {
                if (param(req, p)) {
                    return bad_param(
                        p, "not supported by this CCF", "OPTIONAL_QUERY_PARAM_INCORRECT");
                }
            }
            const auto list = [&req](const char* name) {
                const auto text = param(req, name);
                return text ? http2::split_form_array(*text) : std::vector<std::string>{};
            };
            const auto in = [](const std::vector<std::string>& wanted, const std::string& value) {
                return wanted.empty() || std::ranges::find(wanted, value) != wanted.end();
            };
            const auto names = list("api-names");
            const auto ids = list("api-ids");
            const auto cats = list("api-cats");
            const auto providers = list("api-prov-names");
            const auto protocols = list("protocols");
            DiscoverQuery q;
            q.comm_type = param(req, "comm-type");
            q.data_format = param(req, "data-format");
            json found = json::array();
            for (const auto& p : published()) {
                const auto& api = p.api;
                if (!in(names, api.apiName) || !in(ids, api.apiId.value_or("")) ||
                    !in(cats, api.serviceAPICategory.value_or("")) ||
                    !in(providers, api.apiProvName.value_or("")) || !matches(api, q)) {
                    continue;
                }
                json profiles = json::array();
                bool protocol_ok = protocols.empty();
                for (const auto& a : api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
                    protocol_ok = protocol_ok || (a.protocol && in(protocols, a.protocol->value));
                    profiles.push_back(patch_members(
                        json(a), {"aefId", "versions", "protocol", "dataFormat", "aefLocation"}));
                }
                if (!protocol_ok) {
                    continue;
                }
                json one = patch_members(json(api),
                                         {"apiName",
                                          "apiId",
                                          "apiStatus",
                                          "description",
                                          "serviceAPICategory",
                                          "apiSuppFeats",
                                          "apiProvName"});
                if (!profiles.empty()) {
                    one["aefProfiles"] = std::move(profiles);
                }
                found.push_back(std::move(one));
            }
            json out{{"discApis", std::move(found)}};
            if (param(req, "supported-features")) {
                out["suppFeat"] = "0"; // table 8.11.7-1 defines none
            }
            return json_response(200, json(out.get<sbi_gen::OpenDiscoveryResp>()));
        },
        http2::RouteAuth::None);
}

} // namespace capif
