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
http2::Response token_error(const char* error, const std::string& why) {
    auto r = json_response(400, json{{"error", error}, {"error_description", why}});
    r.headers.emplace("cache-control", "no-store");
    return r;
}

std::vector<std::string> strings(const std::set<std::string>& s) {
    return {s.begin(), s.end()};
}

std::set<std::string> revoked_in(const json& context) {
    return context.value("revoked", std::set<std::string>{});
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
                       AccessSettings settings,
                       Count count)
    : store_(store), tokens_(tokens), notices_(notices), aefs_(aefs),
      settings_(std::move(settings)), count_(std::move(count)) {}

void AccessApis::add_routes(http2::Server& mutual, http2::Server& open) {
    add_security(mutual);
    add_events(mutual);
    add_logs(mutual);
    add_policies_and_routing(mutual);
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

std::vector<AccessApis::PublishedApi> AccessApis::published() {
    std::vector<PublishedApi> out;
    for (const auto& doc : store_.service_apis()) {
        try {
            out.push_back({doc.at("api").get<sbi_gen::ServiceAPIDescription>(),
                           store_.domain_of_function(doc.value("apfId", "")).value_or("")});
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
                            store_.domain_of_function(doc->value("apfId", "")).value_or("")};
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
    for (const auto& a : doc->value("/apiList/serviceAPIDescriptions"_json_pointer, json::array())) {
        if (auto p = published(a.value("apiId", ""))) {
            out.push_back(std::move(p->api));
        }
    }
    return out;
}

Scope AccessApis::scope_of(const std::string& invoker_id, const json& context) {
    Scope out;
    const auto apis = allowed(invoker_id);
    if (!apis) {
        return out;
    }
    const auto revoked = revoked_in(context);
    const auto security = context.at("security").get<sbi_gen::ServiceSecurity>();
    for (const auto& info : security.securityInfo) {
        const auto now = choose(info, *apis, settings_.security_methods);
        if (now.method != sbi_gen::SecurityMethod::OAUTH) {
            continue;
        }
        for (const auto& api : *apis) {
            if (now.api_ids.contains(*api.apiId) && !revoked.contains(*api.apiId)) {
                out[now.aef_id].insert(api.apiName);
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
        info.grantType = std::nullopt; // RNAA
        info.selSecurityMethod = std::nullopt;
        if (const auto c = choose(info, *apis, settings_.security_methods); c.method) {
            info.selSecurityMethod = sbi_gen::SecurityMethod{*c.method};
        }
    }
    body->requestTestNotification = std::nullopt;
    body->websockNotifConfig = std::nullopt;
    if (body->supportedFeatures) {
        body->supportedFeatures = features;
    }
    // A new negotiation does not give back what was revoked: that was the AEF's decision.
    const auto revoked = before ? revoked_in(*before) : std::set<std::string>{};
    store_.set_security_context(invoker_id,
                                json{{"security", json(*body)}, {"revoked", revoked}});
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
        if (!caller(req, {Role::AEF})) {
            return not_owner("a registered API exposing function");
        }
        const auto context = store_.security_context(id);
        const auto apis = allowed(id);
        if (!context || !apis) {
            return not_found("the security context of " + id);
        }
        const auto wants_it = [&req](const char* name) { return param(req, name) == "true"; };
        auto out = context->at("security").get<sbi_gen::ServiceSecurity>();
        const auto scope = scope_of(id, *context);
        std::vector<sbi_gen::SecurityInformation> mine;
        for (auto& info : out.securityInfo) {
            if (choose(info, *apis, settings_.security_methods).aef_id != req.peer_cert_cn) {
                continue;
            }
            if (wants_it("authenticationInfo")) {
                // TS 33.122 6.5.2.2 and 6.5.2.3: "may return API invoker's root CA certificate".
                info.authenticationInfo = settings_.ca_cert_pem;
            }
            if (wants_it("authorizationInfo")) {
                // The YAML has a string without a format: the scope this API invoker has here.
                const auto here = scope.find(req.peer_cert_cn);
                info.authorizationInfo =
                    here == scope.end() ? std::string{}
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
        const auto who = caller(req, {Role::AEF, Role::AMF});
        if (!who) {
            return not_owner("a registered API exposing or management function");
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
            const auto f = function_of(c.aef_id);
            if (f && f->domain != who->domain) {
                return forbidden("the security context also has service APIs of another API "
                                 "provider domain: revoke those of this domain by /delete");
            }
            ids.insert(c.api_ids.begin(), c.api_ids.end());
        }
        store_.delete_security_context(id);
        revoke(id, *context, ids, sbi_gen::Cause_CAPIF_Security_API::UNEXPECTED_REASON,
               req.peer_cert_cn, true);
        return no_content();
    });

    // Revoke_Authorization of some service APIs, DeleteAuthIndAPIInvForAPIs.
    server.add_route("POST", resource + "/delete", [this](const http2::Request& req) {
        count_("DeleteAuthIndAPIInvForAPIs");
        const auto id = req.path_params.at("apiInvokerId");
        const auto who = caller(req, {Role::AEF, Role::AMF});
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
        auto context = store_.security_context(id);
        if (!context) {
            return not_found("the security context of " + id);
        }
        auto revoked = revoked_in(*context);
        const std::set<std::string> now(body->apiIds.begin(), body->apiIds.end());
        revoked.insert(now.begin(), now.end());
        (*context)["revoked"] = revoked;
        store_.set_security_context(id, *context);
        revoke(id, *context, now, body->cause.value, req.peer_cert_cn, true);
        return no_content();
    });

    // Obtain_Authorization (5.6.2.3), GetOAuthIndAPIInv: the OAuth 2.0 token endpoint.
    server.add_route(
        "POST", kSecRoot + "/securities/{securityId}/token", [this](const http2::Request& req) {
            count_("GetOAuthIndAPIInv");
            const auto id = req.path_params.at("securityId");
            if (auto r = wrong_media_type(req, "application/x-www-form-urlencoded")) {
                return *r;
            }
            const auto form = http2::parse_form(req.body);
            for (const auto& [name, value] : form) {
                if (form.count(name) > 1) { // RFC 6749 3.2
                    return token_error("invalid_request", name + " is there more than once");
                }
            }
            const auto field = [&form](const char* name) -> std::optional<std::string> {
                const auto it = form.find(name);
                return it == form.end() ? std::nullopt : std::optional(it->second);
            };
            const auto grant = field("grant_type");
            const auto client = field("client_id");
            if (!grant || !client) {
                return token_error("invalid_request", "grant_type and client_id are needed");
            }
            // The certificate of the TLS connection is the client's credential (TS 33.122 6.5.2.3
            // steps 1 and 3); this CCF gave no onboarding secret, so none can be right.
            if (*client != id || req.peer_cert_cn != id || field("client_secret")) {
                return token_error("invalid_client", "not the API invoker of this certificate");
            }
            if (*grant != "client_credentials") {
                return token_error("unsupported_grant_type", "client_credentials only (no RNAA)");
            }
            if (field("resOwnerId")) {
                return token_error("invalid_request", "resOwnerId needs the feature RNAA");
            }
            const auto context = store_.security_context(id);
            if (!context) {
                return token_error("unauthorized_client",
                                   "no security context: negotiate the security method first");
            }
            auto granted = scope_of(id, *context);
            if (const auto asked = field("scope")) {
                const auto want = parse_scope(*asked);
                if (!want) {
                    return token_error("invalid_scope", "not of the form 3gpp#aefId:apiName");
                }
                // All that was asked for, or nothing: the API invoker is not left to find out
                // which part is missing.
                for (const auto& [aef, names] : *want) {
                    const auto have = granted.find(aef);
                    if (have == granted.end() ||
                        !std::ranges::includes(have->second, names)) {
                        return token_error("invalid_scope",
                                           "a service API of it is not allowed at " + aef);
                    }
                }
                granted = *want;
            }
            if (granted.empty()) {
                return token_error("invalid_scope", "no service API is allowed with OAuth");
            }
            const auto scope = format_scope(granted);
            std::vector<std::string> aefs;
            for (const auto& [aef, names] : granted) {
                aefs.push_back(aef);
            }
            // Claims: "iss" is the API invoker (TS 29.222 table 8.5.4.2.8-1), "client_id" as TS
            // 33.122 C.2.2. "sub", "aud" (the AEFs, RFC 7519) and "iat" are more than required.
            const auto token = tokens_.issue(id,
                                             settings_.ccf_id,
                                             scope,
                                             settings_.token_validity,
                                             json{{"iss", id}, {"client_id", id}, {"aud", aefs}});
            sbi_gen::AccessTokenRsp_CAPIF_Security_API out;
            json answer{{"access_token", token.token},
                        {"token_type", "Bearer"},
                        {"expires_in", token.expires_in.count()},
                        {"scope", scope}};
            out = answer.get<sbi_gen::AccessTokenRsp_CAPIF_Security_API>();
            auto r = json_response(200, json(out));
            r.headers.emplace("cache-control", "no-store"); // RFC 6749 5.1
            return r;
        });
}

void AccessApis::offboarded(const std::string& invoker_id) {
    // allowed() needs the API invoker, which is gone: the AEFs come from its context.
    if (const auto context = store_.security_context(invoker_id)) {
        std::set<std::string> ids;
        for (const auto& p : published()) {
            ids.insert(p.api.apiId.value_or(""));
        }
        store_.delete_security_context(invoker_id);
        revoke(invoker_id, *context, ids, sbi_gen::Cause_CAPIF_Security_API::UNEXPECTED_REASON, "",
               false);
    }
    // Its own subscriptions end with it.
    for (const auto& s : store_.event_subscriptions()) {
        if (s.value("subscriber", "") == invoker_id) {
            store_.delete_event_subscription(s.at("id").get<std::string>());
        }
    }
    invoker_event(E::API_INVOKER_OFFBOARDED, invoker_id);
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
    e.detail.serviceAPIDescriptions =
        std::vector<sbi_gen::ServiceAPIDescription>{for_invoker(api)};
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
        r.headers.emplace("location",
                          settings_.api_root + kEventsRoot + "/" + who->id + "/subscriptions/" +
                              id);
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
                return replace(id,
                               *who,
                               merged.get<sbi_gen::EventSubscription_CAPIF_Events_API>(),
                               *before);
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
            e.type = key.second ? E::SERVICE_API_INVOCATION_SUCCESS
                                : E::SERVICE_API_INVOCATION_FAILURE;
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
        r.headers.emplace("location",
                          settings_.api_root + kLogRoot + "/" + aef + "/logs/" + id);
        return r;
    });

    // Query_API_Invocation_Log (5.9.2.2), GET /apiInvocationLogs: an API management function gets
    // the calls of its own domain's service APIs.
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
        for (const auto& [name, to] : {std::pair{"time-range-start", &q.from},
                                       std::pair{"time-range-end", &q.to}}) {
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

        // One InvocationLog for each API exposing function and API invoker.
        std::map<std::pair<std::string, std::string>, sbi_gen::InvocationLog> found;
        constexpr long long kPage = 1000;
        for (long long at = 0;; at += kPage) {
            const auto page = store_.logs(at, kPage);
            for (const auto& doc : page) {
                if (!doc.is_object() || doc.value("domain", "") != who->domain) {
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
    return out;
}

void AccessApis::tell_policies() {
    for (const auto& api : published()) {
        json rules = json::array();
        for (const auto& r : settings_.policies) {
            if (r.api_name == "*" || r.api_name == api.api.apiName) {
                rules.push_back(
                    json{{"api", r.api_name}, {"invoker", r.api_invoker_id}, {"p", json(r.policy)}});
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
        e.type = rules.empty() ? E::ACCESS_CONTROL_POLICY_UNAVAILABLE
                               : E::ACCESS_CONTROL_POLICY_UPDATE;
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
                         for (auto& p : api.api.aefProfiles.value_or(
                                  std::vector<sbi_gen::AefProfile>{})) {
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
                for (const auto& a :
                     api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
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
