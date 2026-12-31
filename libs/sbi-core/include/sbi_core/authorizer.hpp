#pragma once

#include "sbi_core/http2_server.hpp"
#include "sbi_core/jwt.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// Producer-side OAuth2 authorization of SBI requests, run by http2::Server before a route's
// handler (ADR-0499 phase 1; REVIEW-5ae0ef1 SBI-01/02). Rules, TS 29.500 6.7.3
// (TS_29.500_j70.txt:3066-3085) and TS 33.501 13.4.1.2:
//  - no Authorization header: accepted only when `required` is false ("based on local
//    configuration"); otherwise 401 with `WWW-Authenticate: Bearer realm="<API URI>"` and no
//    error attribute;
//  - a token that is not a Bearer token, fails the signature/expiry/issuer check, or whose `aud`
//    is neither this NF's NFType nor its NfInstanceId: 401, `error="invalid_token"`;
//  - a token missing a required AccessTokenClaims claim: 401, `error="invalid_token"`, with
//    ProblemDetails cause ACCESS_TOKEN_CLAIM_MISSING and the claims in invalidParams;
//  - a token whose `scope` lacks the API's service-level scope: 403,
//    `error="insufficient_scope"`, `scope="<required>"`.
// The required scope comes from the API's YAML (api_catalog.hpp); an apiName not in it (a
// project-owned API) requires the apiName itself, the service-name rule of TS 29.500 6.7.3.
//
// Not checked (disclosed in ADR-0499): `sub` against the client certificate (the lab PKI's
// certificates carry no NF instance ID), resource/operation-level scopes, and the optional
// producer-attribute claims (PLMN, S-NSSAI, NSI, NF set).
namespace sbi_core::http2 {

// The Authorizer's verdict on one request.
struct Authorization {
    Authorization() = default;
    // Every rejection path returns its 401/403 Response directly.
    Authorization(Response r) : rejection(std::move(r)) {} // NOLINT(google-explicit-constructor)
    Authorization(std::optional<Response> r, std::string s)
        : rejection(std::move(r)), sub(std::move(s)) {}

    // The 401/403 to answer instead of running the handler; std::nullopt when authorized.
    std::optional<Response> rejection;
    // When authorized with a token: its verified `sub` (ADR-0535). Empty otherwise.
    std::string sub;
    // The "resOwnerId" of a CAPIF token, for Request::token_owner.
    std::string owner;
};

struct AuthorizerConfig {
    // Reject requests that carry no access token. Default per the user's decision (ADR-0499).
    bool required = true;
    // This NF's own identity, the accepted `aud` values (AccessTokenClaims.aud: an NFType, or an
    // array of NfInstanceIds).
    std::string nf_type;
    std::string nf_instance_id;
    // ADR-0994: asked first. An answer is final; without one the rules above apply. An API exposing
    // function of CAPIF answers for the callers whose certificate the CAPIF core function signed.
    std::function<std::optional<Authorization>(const Request&)> first;
};

class Authorizer {
public:
    Authorizer(AuthorizerConfig config, std::shared_ptr<jwt::Verifier> verifier);

    [[nodiscard]] Authorization authorize(const Request& req) const;

    // std::nullopt: authorized, run the handler. Otherwise the 401/403 to answer instead.
    [[nodiscard]] std::optional<Response> check(const Request& req) const;

    [[nodiscard]] const std::string& nf_instance_id() const { return config_.nf_instance_id; }

    // The service-level scope a request to `path` needs ("" for a path with no apiName segment).
    [[nodiscard]] static std::string required_scope(const std::string& path);

private:
    AuthorizerConfig config_;
    std::shared_ptr<jwt::Verifier> verifier_;
};

// The token of `Authorization: Bearer <token>`; nullopt without that header or of another scheme.
[[nodiscard]] std::optional<std::string> bearer_token(const Request& req);

// A 401 or 403 with the `WWW-Authenticate` of RFC 6750 3 for this request's API.
[[nodiscard]] Response
challenge_response(int status, const Request& req, std::string_view error, std::string detail);

// The answer of a route that checks its own access token (RouteAuth::None: served without one, a
// presented one must verify) when that token fails: the Authorizer's own 401, with
// `WWW-Authenticate: Bearer realm="<API URI>", error="invalid_token"` (RFC 6750 3, 3.1) and no
// cause, since TS 29.500 Table 5.2.7.2-1 defines none for an invalid token (REVIEW-5ae0ef1 SBI-03).
[[nodiscard]] Response invalid_token_response(const Request& req, std::string detail);

} // namespace sbi_core::http2
