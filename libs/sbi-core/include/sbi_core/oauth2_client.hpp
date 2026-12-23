#pragma once

#include "sbi_core/http2_client.hpp"

#include <array>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tl/expected.hpp>

// OAuth2 client-credentials flow against NRF's Nnrf_AccessToken service
// (specs/5G_APIs-REL-19/TS29510_Nnrf_AccessToken.yaml, POST /oauth2/token). Request/response field
// names below are transcribed from that file's AccessTokenReq/AccessTokenRsp schemas, not invented.
//
// Fields modeled: grant_type, nfInstanceId, scope, targetNfType on the request (targetNfType added
// in Phase 2 -- NRF's JWT `aud` claim needs it, see AccessTokenClaims.aud in
// TS29510_Nnrf_AccessToken.yaml); access_token, token_type, expires_in on the response.
// AccessTokenReq has more optional fields (requesterPlmn, requesterSnssaiList, ...) that further
// NF-to-NF token requests will need; those are added when the NF procedures that populate them are
// implemented, per CLAUDE.md's "no speculative abstraction" rule.

namespace sbi_core {

struct OAuth2Token {
    std::string access_token;
    std::string token_type;
    std::chrono::steady_clock::time_point expires_at;
};

// AccessTokenErr.error values, transcribed from TS29510_Nnrf_AccessToken.yaml (REL-19)
// components.schemas.AccessTokenErr (lines 441-459); TS 29.510 Table 6.3.4.2.2-2 lists the same six
// for a 400/401 refusal (from IETF RFC 6749 clause 5.2).
inline constexpr std::array<std::string_view, 6> kAccessTokenErrCodes{
    "invalid_request",
    "invalid_client",
    "invalid_grant",
    "unauthorized_client",
    "unsupported_grant_type",
    "invalid_scope",
};

bool is_access_token_err_code(std::string_view error);

// A readable account of a non-200 answer to POST /oauth2/token, per TS 29.510 Table 6.3.4.2.2-2:
//  - 400/401 with AccessTokenErr: "AccessTokenErr <error>: <error_description> (<error_uri>)"; an
//    `error` outside kAccessTokenErrCodes is shown and marked "(not a TS 29.510 AccessTokenErr
//    value)".
//  - 400 with ProblemDetails (SCP/SEPP-originated only) and 403 with ProblemDetails (cause
//    MISSING_PARAMETER, invalidParams naming the missing requester information): "ProblemDetails
//    <status> <cause>: <detail> [invalidParams: <param>, ...]".
//  - Anything else, or a body neither shape parses as: the status and the raw body, marked
//    non-conformant where the table names a body the answer did not carry.
std::string describe_token_refusal(long status, const std::string& body);

class OAuth2Client {
public:
    // nrf_token_endpoint e.g. "http://127.0.0.1:7777/oauth2/token"
    OAuth2Client(http2::Client& http_client,
                 std::string nrf_token_endpoint,
                 std::string nf_instance_id,
                 std::string scope,
                 std::string target_nf_type);

    // Returns a cached token if still valid (with a small safety margin), otherwise fetches a new
    // one synchronously.
    tl::expected<std::string, std::string> get_bearer_token();

    ~OAuth2Client();
    OAuth2Client(const OAuth2Client&) = delete;
    OAuth2Client& operator=(const OAuth2Client&) = delete;

private:
    tl::expected<OAuth2Token, std::string> fetch_token();

    http2::Client& http_client_;
    std::string nrf_token_endpoint_;
    std::string nf_instance_id_;
    std::string scope_;
    std::string target_nf_type_;

    std::mutex mutex_;
    std::optional<OAuth2Token> cached_token_;
    std::chrono::steady_clock::time_point fetched_at_{};
    std::string refused_token_; // the one before cached_token_, if a producer refused it

    friend std::optional<std::string> replace_refused_token(const std::string& token);
    std::optional<std::string> replace(const std::string& token);
};

// ADR-0875: a producer answered 401 to `token`. If it is one that an OAuth2Client of this process
// fetched, that client fetches another, which is returned. std::nullopt: it is not of this process;
// or it is not 5 seconds old, so a new one would be refused too, and the NRF is not asked again for
// every request; or the NRF gave none.
std::optional<std::string> replace_refused_token(const std::string& token);

// ADR-0499 phase 3: the consumer side. For a request URL, the token for its API: the scope and
// producer NF type (targetNfType) come from api_catalog.hpp; one OAuth2Client per (scope, NF
// type), each caching its token until expiry. std::nullopt -- send the request without a token --
// for an API the catalog gives no NF type or no scope, the NRF's own token endpoint, or a fetch the
// NRF refused (then not retried for `retry_after`). The tokenless fallback is what lets an NF
// register before it has a token: the NRF's NFManagement API admits requests without one
// (`security: - {}`), and TS 33.501 13.4.1.1.2 makes registration the pre-requisite of a token.
// Everywhere else the producer decides (ADR-0499 phase 1).
class TokenSource {
public:
    TokenSource(http2::Client& nrf_client,
                std::string nrf_token_endpoint,
                std::string nf_instance_id,
                std::chrono::seconds retry_after = std::chrono::seconds(5));

    std::optional<std::string> token_for(const std::string& url);

    // Forgets every refusal's back-off: call it once the NF is registered, so a token the NRF
    // refused before NFRegister (TS 33.501 13.4.1.1.2) is asked for again on the next request.
    void clear_backoff();

private:
    struct Entry {
        std::unique_ptr<OAuth2Client> client;
        std::chrono::steady_clock::time_point retry_at{};
    };

    http2::Client& nrf_client_;
    std::string nrf_token_endpoint_;
    std::string nf_instance_id_;
    std::chrono::seconds retry_after_;
    std::mutex mutex_; // guards entries_ only; never held across a token fetch
    std::map<std::pair<std::string, std::string>, Entry> entries_;
};

// Installs `source` on `client`: every request sent without an Authorization header gets the
// token for its API (http2::Client::set_token_source). `source` must outlive `client`'s use.
void attach_tokens(http2::Client& client, TokenSource& source);

// Makes a TokenSource the process-wide default (http2::Client::set_default_token_source), with its
// own NRF client presenting `tls` (the NF's client certificate): every Client of the process that
// has no source of its own then sends each API's token. Call it from the NRF lifecycle, before
// registering. Not for an NF that relays other NFs' requests (SCP, SEPP): a relayed request sent
// without a token would leave with the relay's -- those use attach_tokens on their own client.
void install_default_token_source(const http2::TlsConfig& tls,
                                  std::string nrf_token_endpoint,
                                  std::string nf_instance_id);

// TokenSource::clear_backoff on the source install_default_token_source installed (no-op if none).
void clear_default_token_backoff();

} // namespace sbi_core
