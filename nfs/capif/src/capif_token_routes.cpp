// ADR-0993 and ADR-0995: the access tokens of CAPIF_Security_API (TS 29.222 5.6.2.3, TS 33.122
// 6.5.2.3), those a resource owner stands behind (RNAA, 6.5.3) and those of an interconnection
// (6.13.3.3); what a resource owner allows; the operator's own view.
//
// CAPIF-8, between the resource owner function and this CCF, "is not specified in the current
// release" (TS 23.222 6.2.3 NOTE 3), nor are the authorization endpoint (TS 33.122 C.3.1 NOTE 1)
// and how the resource owner is authenticated (6.5.3.1 NOTE 2). The paths /capif-resource-owner/v1
// and /capif-operations/v1 are this project's own.

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/uuid.hpp"

#include <nlohmann/json.hpp>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <utility>

#include "TS29222_AEF_Security_API.hpp"
#include "capif_access_routes.hpp"
#include "capif_http.hpp"
#include "capif_logic.hpp"

namespace capif {

namespace {

namespace http2 = sbi_core::http2;
using nlohmann::json;

const std::string kSecRoot = "/capif-security/v1";
const std::string kOwnerRoot = "/capif-resource-owner/v1";
const std::string kOperationRoot = "/capif-operations/v1";

using Grant = sbi_gen::OAuthGrantType;

// AccessTokenErr (TS 29.222 table 8.5.4.2.9-1, RFC 6749 5.2)
http2::Response token_error(const char* error, const std::string& why) {
    auto r = json_response(400, json{{"error", error}, {"error_description", why}});
    r.headers.emplace("cache-control", "no-store");
    return r;
}

// GenericPublicSubscriptionIdentifier, TS 29.571: "msisdn-<digits>" or "extid-<user>@<domain>".
bool is_gpsi(const std::string& text) {
    if (text.starts_with("msisdn-")) {
        return text.size() >= 12 && text.size() <= 22 &&
               text.find_first_not_of("0123456789", 7) == std::string::npos;
    }
    const auto at = text.find('@');
    return text.starts_with("extid-") && at != std::string::npos && at > 6 &&
           at + 1 < text.size() && text.find('@', at + 1) == std::string::npos;
}

std::string random_code() {
    std::array<unsigned char, 32> raw{};
    if (RAND_bytes(raw.data(), static_cast<int>(raw.size())) != 1) {
        throw std::runtime_error("no random numbers");
    }
    static constexpr const char* kHex = "0123456789abcdef";
    std::string out;
    for (const auto b : raw) {
        out += kHex[b >> 4U];
        out += kHex[b & 0xFU];
    }
    return out;
}

bool same(const std::string& a, const std::string& b) {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

// RFC 3986 2.3: the unreserved characters as they are.
std::string escaped(const std::string& text) {
    static constexpr const char* kHex = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) != 0 || c == '-' || c == '.' || c == '_' || c == '~') {
            out += c;
        } else {
            out += '%';
            out += kHex[u >> 4U];
            out += kHex[u & 0xFU];
        }
    }
    return out;
}

// The API invoker keeps only the service APIs with levels when it may ask for levels.
bool has_levels(const Scope& scope) {
    return std::ranges::any_of(scope, [](const auto& section) {
        return std::ranges::any_of(section.second,
                                   [](const auto& entry) { return !entry.second.empty(); });
    });
}

} // namespace

// ---- Access tokens -----------------------------------------------------------------------------

std::set<std::string> AccessApis::grants_at(const std::string& aef_id, const json& context) {
    std::set<std::string> out;
    const auto security = context.at("security").get<sbi_gen::ServiceSecurity>();
    for (const auto& info : security.securityInfo) {
        // "aefId", or the AEF of its interface: found by what this API invoker is allowed.
        std::vector<sbi_gen::ServiceAPIDescription> apis;
        for (auto& p : published()) {
            apis.push_back(std::move(p.api));
        }
        if (choose(info, apis, settings_.security_methods).aef_id == aef_id) {
            for (const auto& g : info.grantType.value_or(std::vector<Grant>{})) {
                out.insert(g.value);
            }
        }
    }
    return out;
}

http2::Response
AccessApis::issue(const std::string& invoker_id, const Scope& granted, const std::string& owner) {
    const auto scope = format_scope(granted);
    std::vector<std::string> aefs;
    for (const auto& [aef, names] : granted) {
        aefs.push_back(aef);
    }
    // Claims: "iss" is the API invoker (TS 29.222 table 8.5.4.2.8-1), "client_id" as TS 33.122
    // C.2.2, "resOwnerId" with RNAA. "sub", "aud" (the AEFs, RFC 7519), "iat" and "jti" are more
    // than required; "jti" so that each token can be revoked by itself.
    json claims{{"iss", invoker_id},
                {"client_id", invoker_id},
                {"aud", aefs},
                {"jti", sbi_core::generate_uuid_v4()}};
    if (!owner.empty()) {
        claims["resOwnerId"] = {{"gpsi", owner}};
    }
    const auto token =
        tokens_.issue(invoker_id, settings_.ccf_id, scope, settings_.token_validity, claims);
    if (!owner.empty()) {
        store_.add_owner_token(owner, invoker_id, token.token, settings_.token_validity);
    }
    const json answer{{"access_token", token.token},
                      {"token_type", "Bearer"},
                      {"expires_in", token.expires_in.count()},
                      {"scope", scope}};
    auto r = json_response(200, json(answer.get<sbi_gen::AccessTokenRsp_CAPIF_Security_API>()));
    r.headers.emplace("cache-control", "no-store"); // RFC 6749 5.1
    return r;
}

// Obtain_Authorization (5.6.2.3), GetOAuthIndAPIInv: the OAuth 2.0 token endpoint.
http2::Response AccessApis::token(const http2::Request& req) {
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
    // "resOwnerId" is an object, and TS 29.222 does not say how a form carries it: both ways that
    // OpenAPI knows are taken, its JSON text and its property as a field of its own.
    std::string owner = field("gpsi").value_or("");
    if (const auto text = field("resOwnerId")) {
        const auto object = json::parse(*text, nullptr, false);
        owner = object.is_object() ? object.value("gpsi", "") : std::string{};
        if (owner.empty()) {
            return token_error("invalid_request", R"(resOwnerId is not of the form {"gpsi": ...})");
        }
    }
    if (!owner.empty() && !is_gpsi(owner)) {
        return token_error("invalid_request", "the resource owner is not a GPSI");
    }
    const auto* peer = others_.by_certificate(req.peer_cert_cn);
    // The certificate of the TLS connection is the client's credential (TS 33.122 6.5.2.3 steps 1
    // and 3); this CCF gave no onboarding secret, so none can be right.
    if (*client != id || (peer == nullptr && req.peer_cert_cn != id) || field("client_secret")) {
        return token_error("invalid_client", "not the API invoker of this certificate");
    }
    if (*grant != "client_credentials" && *grant != "authorization_code") {
        return token_error("unsupported_grant_type", "client_credentials or authorization_code");
    }
    if (peer != nullptr) {
        if (*grant != "client_credentials") {
            return token_error("unsupported_grant_type", "client_credentials over CAPIF-6");
        }
        return token_for_peer(*peer, id, field("scope"), owner);
    }
    const auto context = store_.security_context(id);
    if (!context) {
        return token_error("unauthorized_client",
                           "no security context: negotiate the security method first");
    }
    const auto features = context->at("security").value("supportedFeatures", "0");
    auto granted = scope_of(id, *context, true);

    std::optional<Scope> want;
    if (const auto asked = field("scope")) {
        want = parse_scope(*asked);
        if (!want || (has_levels(*want) && !has_feature(features, kFeatureSecurityExt1))) {
            return token_error("invalid_scope", "not of the form 3gpp#aefId:apiName");
        }
        // All that was asked for, or nothing: the API invoker is not left to find out which part
        // is missing.
        if (!covers(granted, *want)) {
            return token_error("invalid_scope", "a service API of it is not allowed");
        }
        granted = *want;
    }

    // The AEFs of a peer: it issues the token (TS 33.122 6.13.3.3), and "scope" is required then.
    std::map<std::string, const Peer*> of_peer;
    for (const auto& p : published()) {
        if (const auto* at = others_.by_domain(p.domain)) {
            for (const auto& profile :
                 p.api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
                of_peer[profile.aefId] = at;
            }
        }
    }
    if (want) {
        std::set<const Peer*> where;
        for (const auto& [aef, names] : granted) {
            const auto p = of_peer.find(aef);
            where.insert(p == of_peer.end() ? nullptr : p->second);
        }
        if (where.size() > 1) {
            return token_error("invalid_scope",
                               "the API exposing functions are of several CAPIF core functions: "
                               "ask for a token of each");
        }
        if (const auto* there = where.empty() ? nullptr : *where.begin()) {
            if (*grant != "client_credentials") {
                return token_error("unsupported_grant_type",
                                   "client_credentials for a service API of another CAPIF core "
                                   "function");
            }
            auto text = "grant_type=client_credentials&client_id=" + escaped(id) +
                        "&scope=" + escaped(format_scope(granted));
            if (!owner.empty()) {
                text += "&resOwnerId=" + escaped(json{{"gpsi", owner}}.dump());
            }
            const auto answer = others_.send(*there,
                                             "POST",
                                             kSecRoot + "/securities/" + id + "/token",
                                             text,
                                             "application/x-www-form-urlencoded");
            if (!answer || (answer->status != 200 && answer->status != 400)) {
                spdlog::warn("capif: no access token from {}: {}",
                             there->ccf_id,
                             answer ? "status " + std::to_string(answer->status) : answer.error());
                return http2::problem_response(504,
                                               "Gateway Timeout",
                                               "the CAPIF core function " + there->ccf_id +
                                                   " did not answer",
                                               "TARGET_NF_NOT_REACHABLE");
            }
            auto r = json_response(static_cast<int>(answer->status),
                                   json::parse(answer->body, nullptr, false));
            r.headers.emplace("cache-control", "no-store");
            return r;
        }
    } else {
        std::erase_if(granted, [&of_peer](const auto& g) { return of_peer.contains(g.first); });
    }

    // RNAA (TS 33.122 6.5.3.2 and 6.5.3.3).
    std::string flow;
    if (*grant == "authorization_code") {
        const auto code = field("authCode");
        const auto kept = code ? store_.take_code(*code) : std::nullopt;
        if (!kept || kept->value("clientId", "") != id) {
            return token_error("invalid_grant",
                               "the authorization code is not good, or not any "
                               "more");
        }
        const auto redirect = field("redirect_uri");
        if (redirect && *redirect != kept->value("redirectUri", "")) {
            return token_error("invalid_grant", "another redirect_uri than the code was given to");
        }
        if (owner.empty()) {
            return token_error("invalid_request",
                               "resOwnerId is needed with an authorization code");
        }
        if (owner != kept->value("gpsi", "")) {
            return token_error("invalid_grant", "the code is of another resource owner");
        }
        const auto challenge = kept->value("codeChallenge", "");
        const auto verifier = field("code_verifier");
        if (verifier.has_value() == challenge.empty() ||
            (verifier && !same(code_challenge(*verifier), challenge))) {
            return token_error("invalid_grant", "code_verifier does not match (RFC 7636 4.6)");
        }
        flow = challenge.empty() ? Grant::AUTHORIZATION_CODE : Grant::AUTHORIZATION_CODE_WITH_PKCE;
        granted = common(granted, parse_scope(kept->value("scope", "")).value_or(Scope{}));
    } else if (!owner.empty()) {
        flow = Grant::CLIENT_CREDENTIALS;
        const auto all = store_.consents(owner);
        const auto consent = all.find(id);
        const auto doc = consent == all.end() ? json() : json::parse(consent->second);
        const auto until = doc.is_object() && doc.contains("expires")
                               ? sbi_core::parse_rfc3339(doc.at("expires").get<std::string>())
                               : std::nullopt;
        if (doc.is_null() || (until && *until <= std::chrono::system_clock::now())) {
            return token_error("unauthorized_client", "the resource owner has not allowed this");
        }
        granted = common(granted, parse_scope(doc.value("scope", "")).value_or(Scope{}));
    }
    if (!flow.empty()) {
        if (!has_feature(features, kFeatureRnaa)) {
            return token_error("invalid_request", "a resource owner needs the feature RNAA");
        }
        std::erase_if(granted,
                      [&](const auto& g) { return !grants_at(g.first, *context).contains(flow); });
        if (want && granted != *want) {
            return token_error("invalid_scope",
                               "the resource owner has not allowed all of it, or the flow " + flow +
                                   " was not negotiated");
        }
    }
    if (granted.empty()) {
        return token_error("invalid_scope", "no service API is allowed with OAuth");
    }
    return issue(id, granted, owner);
}

// ---- Interconnection ---------------------------------------------------------------------------

Scope AccessApis::open_to(const Peer& peer, const std::string& invoker_id, const Scope& scope) {
    const auto revoked = store_.revoked(invoker_id);
    Scope here;
    for (const auto& p : published()) {
        // Only what is this CCF's own: a peer's service APIs are that peer's to allow.
        if (others_.by_domain(p.domain) != nullptr || !shared_with(p.api, peer) ||
            revoked.contains(p.api.apiId.value_or(""))) {
            continue;
        }
        for (const auto& profile : p.api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
            here[profile.aefId].try_emplace(p.api.apiName);
        }
    }
    return common(scope, here);
}

http2::Response AccessApis::token_for_peer(const Peer& peer,
                                           const std::string& invoker_id,
                                           const std::optional<std::string>& scope,
                                           const std::string& owner) {
    // Who is onboarded here comes here itself.
    if (store_.invoker(invoker_id)) {
        return token_error("invalid_client", "not an API invoker of " + peer.ccf_id);
    }
    if (const auto known = store_.foreign_invoker(invoker_id);
        known && known->value("ccfId", "") != peer.ccf_id) {
        return token_error("invalid_client", "an API invoker of another CAPIF core function");
    }
    if (!owner.empty()) {
        return token_error("unauthorized_client",
                           "a resource owner's authorization is not taken "
                           "over CAPIF-6");
    }
    const auto want = scope ? parse_scope(*scope) : std::nullopt;
    if (!want) {
        return token_error("invalid_scope", "scope is required in an interconnection");
    }
    if (open_to(peer, invoker_id, *want) != *want) {
        return token_error("invalid_scope", "a service API of it is not shared, or is revoked");
    }
    auto all = *want;
    if (const auto known = store_.foreign_invoker(invoker_id)) {
        for (const auto& [aef, apis] : parse_scope(known->value("scope", "")).value_or(Scope{})) {
            for (const auto& [name, levels] : apis) {
                all[aef].try_emplace(name);
            }
        }
    }
    for (auto& [aef, apis] : all) {
        for (auto& [name, levels] : apis) {
            levels.clear(); // the token has them
        }
    }
    store_.set_foreign_invoker(
        invoker_id,
        json{{"apiInvokerId", invoker_id}, {"ccfId", peer.ccf_id}, {"scope", format_scope(all)}});
    return issue(invoker_id, *want, "");
}

std::optional<json> AccessApis::info_from_peers(const std::string& invoker_id,
                                                const std::string& aef_id) {
    auto known = store_.foreign_invoker(invoker_id);
    for (const auto& peer : others_.peers()) {
        if (known && known->value("ccfId", "") != peer.ccf_id) {
            continue;
        }
        const auto r = others_.send(peer,
                                    "GET",
                                    kSecRoot + "/trustedInvokers/" + invoker_id +
                                        "?authenticationInfo=true&authorizationInfo=true");
        json out;
        if (r && r->status == 200) {
            out = json::parse(r->body, nullptr, false);
        } else if (r && r->status == 404) {
            if (known) {
                store_.delete_foreign_invoker(invoker_id);
                known = std::nullopt;
            }
            continue;
        } else {
            spdlog::warn("capif: {} did not tell about {}: {}",
                         peer.ccf_id,
                         invoker_id,
                         r ? "status " + std::to_string(r->status) : r.error());
            if (!known) {
                continue;
            }
            // It has a token of this CCF: what was allowed with it holds while the peer is away.
            out = {{"securityInfo",
                    json::array({{{"aefId", aef_id},
                                  {"prefSecurityMethods", json::array({"OAUTH"})},
                                  {"selSecurityMethod", "OAUTH"},
                                  {"authorizationInfo", known->value("scope", "")}}})},
                   {"notificationDestination", peer.base_url}};
        }
        auto mine = json::array();
        for (auto info : out.value("securityInfo", json::array())) {
            auto scope = parse_scope(info.value("authorizationInfo", ""));
            if (info.value("aefId", "") != aef_id || !scope) {
                continue;
            }
            std::erase_if(*scope, [&aef_id](const auto& s) { return s.first != aef_id; });
            info["authorizationInfo"] = format_scope(open_to(peer, invoker_id, *scope));
            mine.push_back(std::move(info));
        }
        if (mine.empty()) {
            continue;
        }
        if (!known) {
            // So that a revocation finds the way to the peer, also of one that uses PKI.
            std::string scope = mine[0].value("authorizationInfo", "");
            store_.set_foreign_invoker(
                invoker_id,
                json{{"apiInvokerId", invoker_id}, {"ccfId", peer.ccf_id}, {"scope", scope}});
        }
        out["securityInfo"] = mine;
        return std::optional<json>(std::in_place, std::move(out));
    }
    return std::nullopt;
}

// ---- What a resource owner allows (CAPIF-8, this project's own API) ----------------------------

bool AccessApis::withdraw(const std::string& gpsi, const std::string& invoker_id) {
    const bool allowed = store_.delete_consent(gpsi, invoker_id);
    const auto tokens = store_.take_owner_tokens(gpsi, invoker_id);
    if (!allowed && tokens.empty()) {
        return false;
    }
    // TS 33.122 6.5.3.4 steps 3 to 7: the AEFs and the API invoker are told which token it is.
    const auto context = store_.security_context(invoker_id);
    const auto all = published();
    for (const auto& token : tokens) {
        const auto body = token.substr(token.find('.') + 1);
        const auto claims = claims_of(body.substr(0, body.find('.')));
        for (const auto& [aef, names] : parse_scope(claims.value("scope", "")).value_or(Scope{})) {
            sbi_gen::SecurityNotification n;
            n.apiInvokerId = invoker_id;
            n.aefId = aef;
            n.cause.value = sbi_gen::Cause_CAPIF_Security_API::AUTHORIZATION_ISSUE;
            std::optional<std::string> root;
            for (const auto& p : all) {
                if (names.contains(p.api.apiName) && aef_root(p.api, aef)) {
                    n.apiIds.push_back(*p.api.apiId);
                    root = aef_root(p.api, aef);
                }
            }
            if (!root) {
                continue;
            }
            n.accessToken = token;
            sbi_gen::RevokeAuthorizationReq ask;
            ask.revokeInfo = n;
            ask.supportedFeatures = "0";
            aefs_.add([url = *root + "/aef-security/v1/revoke-authorization",
                       text = json(ask).dump()](Outbox& out) { out.send(url, text); });
            if (context) {
                const auto security = context->at("security").get<sbi_gen::ServiceSecurity>();
                if (!has_feature(security.supportedFeatures.value_or("0"), kFeatureSecurityExt1)) {
                    n.accessToken = std::nullopt;
                }
                notices_.add([url = std::string(security.notificationDestination),
                              text = json(n).dump()](Outbox& out) { out.send(url, text); });
            }
        }
    }
    spdlog::info("capif: a resource owner no longer allows API invoker {}: {} access token(s) "
                 "revoked",
                 invoker_id,
                 tokens.size());
    return true;
}

void AccessApis::add_resource_owner(http2::Server& server) {
    const auto may = [this](const http2::Request& req) -> std::optional<http2::Response> {
        if (!settings_.resource_owner_functions.contains(req.peer_cert_cn) ||
            req.peer_cert_cn.empty()) {
            return not_owner("a configured resource owner function");
        }
        if (!is_gpsi(req.path_params.at("gpsi"))) {
            return invalid_ie("{gpsi}", "a GPSI");
        }
        return std::nullopt;
    };
    // The service APIs of `text` that exist; the resource owner function shows them by name.
    const auto scope_in = [](const json& body) -> std::optional<Scope> {
        const auto scope = body.find("scope");
        return body.is_object() && scope != body.end() && scope->is_string()
                   ? parse_scope(scope->get<std::string>())
                   : std::nullopt;
    };
    const auto one = kOwnerRoot + "/owners/{gpsi}/authorizations/{apiInvokerId}";

    server.add_route("PUT", one, [this, may, scope_in](const http2::Request& req) {
        count_("PutResourceOwnerAuthorization");
        if (auto r = may(req)) {
            return *r;
        }
        const auto body = json::parse(req.body, nullptr, false);
        const auto id = req.path_params.at("apiInvokerId");
        const auto scope = scope_in(body);
        if (!scope) {
            return invalid_ie("/scope", "3gpp#aefId:apiName");
        }
        if (!store_.invoker(id)) {
            return not_found("the onboarded API invoker " + id);
        }
        json doc{{"apiInvokerId", id}, {"scope", format_scope(*scope)}};
        if (body.contains("expires")) {
            if (!body.at("expires").is_string() ||
                !sbi_core::parse_rfc3339(body.at("expires").get<std::string>())) {
                return invalid_ie("/expires", "a DateTime", "OPTIONAL_IE_INCORRECT");
            }
            doc["expires"] = body.at("expires");
        }
        const auto gpsi = req.path_params.at("gpsi");
        const auto all = store_.consents(gpsi);
        const auto before = all.find(id);
        if (before != all.end() &&
            json::parse(before->second).value("scope", "") != format_scope(*scope)) {
            withdraw(gpsi, id); // less may be allowed now than the tokens say
        }
        store_.set_consent(gpsi, id, doc.dump());
        return json_response(200, doc);
    });
    server.add_route("GET",
                     kOwnerRoot + "/owners/{gpsi}/authorizations",
                     [this, may](const http2::Request& req) {
                         count_("GetResourceOwnerAuthorizations");
                         if (auto r = may(req)) {
                             return *r;
                         }
                         auto out = json::array();
                         for (const auto& [id, doc] : store_.consents(req.path_params.at("gpsi"))) {
                             out.push_back(json::parse(doc));
                         }
                         return json_response(200, out);
                     });
    server.add_route("DELETE", one, [this, may](const http2::Request& req) {
        count_("DeleteResourceOwnerAuthorization");
        if (auto r = may(req)) {
            return *r;
        }
        const auto id = req.path_params.at("apiInvokerId");
        if (!withdraw(req.path_params.at("gpsi"), id)) {
            return not_found("an authorization of the resource owner for " + id);
        }
        return no_content();
    });

    // The authorization response of RFC 6749 4.1.2, once the resource owner function has
    // authenticated the resource owner and got the consent: it sends the browser to "location".
    server.add_route(
        "POST",
        kOwnerRoot + "/owners/{gpsi}/codes",
        [this, may, scope_in](const http2::Request& req) {
            count_("CreateAuthorizationCode");
            if (auto r = may(req)) {
                return *r;
            }
            const auto body = json::parse(req.body, nullptr, false);
            const auto text = [&body](const char* name) {
                const auto it = body.is_object() ? body.find(name) : body.end();
                return it != body.end() && it->is_string() ? it->get<std::string>() : std::string{};
            };
            const auto client = text("clientId");
            const auto redirect = text("redirectUri");
            const auto challenge = text("codeChallenge");
            const auto scope = scope_in(body);
            if (!scope) {
                return invalid_ie("/scope", "3gpp#aefId:apiName");
            }
            if (!redirect.starts_with("https://") || redirect.find('#') != std::string::npos) {
                return invalid_ie("/redirectUri", "an https URI without a fragment");
            }
            if (!challenge.empty() &&
                (challenge.size() != 43 || text("codeChallengeMethod") != "S256")) {
                return invalid_ie("/codeChallenge", "of the method S256");
            }
            if (!store_.invoker(client)) {
                return not_found("the onboarded API invoker " + client);
            }
            const auto code = random_code();
            store_.set_code(code,
                            json{{"clientId", client},
                                 {"redirectUri", redirect},
                                 {"gpsi", req.path_params.at("gpsi")},
                                 {"scope", format_scope(*scope)},
                                 {"codeChallenge", challenge}},
                            settings_.code_validity);
            auto location =
                redirect + (redirect.find('?') == std::string::npos ? "?" : "&") + "code=" + code;
            if (const auto state = text("state"); !state.empty()) {
                location += "&state=" + escaped(state);
            }
            auto r = json_response(201, json{{"location", location}});
            r.headers.emplace("cache-control", "no-store");
            return r;
        });
}

// ---- The operator (this project's own API) -----------------------------------------------------

void AccessApis::add_operation(http2::Server& server) {
    const auto may = [this](const http2::Request& req) {
        return !req.peer_cert_cn.empty() && settings_.operators.contains(req.peer_cert_cn);
    };
    server.add_route("GET", kOperationRoot + "/overview", [this, may](const http2::Request& req) {
        count_("GetOverview");
        if (!may(req)) {
            return not_owner("a configured operator tool");
        }
        json out{{"ccfId", settings_.ccf_id},
                 {"apiInvokers", json::array()},
                 {"serviceApis", json::array()},
                 {"peers", json::array()}};
        for (const auto& doc : store_.invokers()) {
            const auto id = doc.value("apiInvokerId", "");
            auto names = json::array();
            for (const auto& a :
                 doc.value("/apiList/serviceAPIDescriptions"_json_pointer, json::array())) {
                names.push_back(a.value("apiName", ""));
            }
            out["apiInvokers"].push_back(
                {{"apiInvokerId", id},
                 {"apiInvokerInformation", doc.value("apiInvokerInformation", "")},
                 {"apis", names},
                 {"revokedApiIds", store_.revoked(id)}});
        }
        for (const auto& p : published()) {
            auto aefs = json::array();
            for (const auto& profile :
                 p.api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
                aefs.push_back(profile.aefId);
            }
            out["serviceApis"].push_back({{"apiId", p.api.apiId.value_or("")},
                                          {"apiName", p.api.apiName},
                                          {"providerDomain", p.domain},
                                          {"aefIds", aefs}});
        }
        for (const auto& peer : others_.peers()) {
            out["peers"].push_back({{"ccfId", peer.ccf_id},
                                    {"sharedServiceApis", store_.shared_at(peer.ccf_id).size()}});
        }
        return json_response(200, out);
    });
    // A revocation stays until the operator takes it back: negotiating anew does not.
    server.add_route("DELETE",
                     kOperationRoot + "/revocations/{apiInvokerId}/{apiId}",
                     [this, may](const http2::Request& req) {
                         count_("DeleteRevocation");
                         if (!may(req)) {
                             return not_owner("a configured operator tool");
                         }
                         const auto id = req.path_params.at("apiInvokerId");
                         if (!store_.restore_revoked(id, req.path_params.at("apiId"))) {
                             return not_found("this revocation of " + id);
                         }
                         invoker_event(sbi_gen::CAPIFEvent::API_INVOKER_UPDATED, id);
                         return no_content();
                     });
}

} // namespace capif
