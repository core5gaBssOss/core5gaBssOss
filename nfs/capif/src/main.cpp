// CAPIF core function (CCF) -- TS 23.222 (stage 2), TS 29.222 (stage 3), TS 33.122 (security).
// ADR-0794, PR 1 of 3: CAPIF_API_Provider_Management_API v1.3.0 and
// CAPIF_API_Invoker_Management_API v1.4.0, the DTOs generated (tools/sbi-codegen) from
// specs/5G_APIs-REL-19/TS29222_CAPIF_API_Provider_Management_API.yaml and
// specs/5G_APIs-REL-19/TS29222_CAPIF_API_Invoker_Management_API.yaml (3GPP 5G_APIs, branch REL-19,
// commit bca84b60a37773133bcae97e5c6c0d10a93b47b6).
//
// Procedures (TS 23.222 clause -> TS 29.222 service operation -> YAML operation):
//  8.28 registering API provider domain functions -> Register_API_Provider (5.11.2.2)
//       -> CreateApiProvRegist, POST {apiRoot}/api-provider-management/v1/registrations
//  8.29 updating their registration -> Update_API_Provider (5.11.2.3)
//       -> UpdateIndApiProvDomainRegist (PUT), ModifyIndApiProvDomainRegist (PATCH, PatchUpdate)
//  8.30 deregistering them -> Deregister_API_Provider (5.11.2.4) -> DeleteIndApiProvDomainRegist
//  8.1  onboarding the API invoker -> Onboard_API_Invoker (5.5.2.2)
//       -> CreateOnboardedAPIInvoker, POST {apiRoot}/api-invoker-management/v1/onboardedInvokers
//  8.26 updating the API invoker's API list -> Update_API_Invoker_Details (5.5.2.5)
//       -> UpdateIndOnboardedAPIInvoker (PUT), ModifyIndOnboardedAPIInvoker (PATCH, PatchUpdate)
//  8.2  offboarding the API invoker -> Offboard_API_Invoker (5.5.2.3)
//       -> DeleteIndOnboardedAPIInvoker
// PR 3 (CAPIF_Events_API v1.4.0, CAPIF_Security_API v1.4.0, generated from
// specs/5G_APIs-REL-19/TS29222_CAPIF_Events_API.yaml and TS29222_CAPIF_Security_API.yaml, same
// commit):
//  8.8  subscription, unsubscription and notifications for the CAPIF events
//       -> Subscribe_Event (5.4.2.2) CreateEventSubsc, Unsubscribe_Event (5.4.2.3)
//       DeleteIndEventSubsc, Update_Event_Subscription (5.4.2.5) UpdateIndEventSubsc (PUT) and
//       ModifyIndEventSubsc (PATCH), Notify_Event (5.4.2.4, the callback to
//       notificationDestination)
//  8.10 authentication between the API invoker and the CCF / 8.14-8.16 with the AEF
//       -> Obtain_Security_Method (5.6.2.2) CreateSecIndTrustedAPIInv (PUT), the "update" custom
//       operation UpdateSecContIndAPIInv; Obtain_API_Invoker_Info (5.6.2.4) GetSecIndTrustedAPIInv
//  8.11 API invoker obtaining authorization -> Obtain_Authorization (5.6.2.3) GetOAuthIndAPIInv,
//       the token endpoint (TS 33.122 6.5.2.3, Annex C)
//  8.23.3 revoking API invoker authorization, initiated by the AEF -> Revoke_Authorization
//       (5.6.2.5) DeleteSecIndTrustedAPIInv and DeleteAuthIndAPIInvForAPIs, with the authorization
//       revoked notification (8.5.3.2) and the API_INVOKER_AUTHORIZATION_REVOKED event
//
// Security (TS 29.222 10.2, TS 33.122 6.1, 6.3, 6.6):
//  - CreateOnboardedAPIInvoker is served on its own listener with server-certificate-only TLS
//    (`onboarding_port`); the API invoker presents its onboarding credential, an OAuth 2.0 access
//    token (JWT, ES256) from an issuer the CCF is configured to trust, whose "aud" names this CCF.
//  - Every other operation is served with certificate-based mutual TLS (`port`) against a
//    configured trust bundle (the deployment's CA and the CCF's own CA). The CCF issues the API
//    invoker's and each API provider domain function's client certificate (subject CN = its ID),
//    and an operation on an individual resource is authorized by that certificate: the API invoker
//    by CN = its apiInvokerId, a provider domain by CN = the apiProvFuncId of one of its API
//    management functions (role AMF).
//  - The registration's "regSec" is a JWT checked like the onboarding credential.
//
// Not a 5GC NF (TS 23.501): the CCF does not register with the NRF (TS 29.510 NFType has no CCF
// value); API invokers and API provider domains are configured with its address (TS 33.122 6.1
// step 1: pre-provisioned enrolment information). Disclosed in ADR-0794.
//
// Disclosed simplifications (ADR-0794):
//  - the grant is decided by the CCF itself (TS 23.222 8.1.3 NOTE 1): onboarding and its update are
//    answered at once (201/200), never 202, so Notify_Onboarding_Completion is not sent;
//  - before CAPIF_Publish_Service_API (PR 2) nothing is published, so no API can be allowed: the
//    "apiList" of a response is absent and, with CAPIF_Ext1, every requested API is reported in
//    "failureReasons" with failureCode UNSPECIFIED;
//  - no "onboardingSecret" is issued; an API invoker certificate issued by a third party (TS 33.122
//    6.1 NOTE 2) is not trusted, the CCF issues its own;
//  - PR 3 (ADR-0794 PR 3): the CCF reports SERVICE_API_AVAILABLE/UNAVAILABLE/UPDATE,
//    API_INVOKER_ONBOARDED/OFFBOARDED/UPDATED/AUTHORIZATION_REVOKED and
//    API_INVOKER_ONBOARDING_CRITERIA_FAILED; not the *_COUNT events (CAPIF_Ext1 only in part),
//    invocation, access-control-policy or topology-hiding events (their APIs are not served);
//    notifications go once, without retry, to https destinations only; eventReq PERIODIC is not
//    supported; tokens are not revocable before "exp" (TS 33.122 C.6); TLS-PSK is not offered;
//    8.9 and 8.23.4 (CCF-initiated revocations) and RNAA are not implemented.

#include "sbi_core/authorizer.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "TS29222_CAPIF_API_Invoker_Management_API.hpp"
#include "TS29222_CAPIF_API_Provider_Management_API.hpp"
#include "TS29222_CAPIF_Discover_Service_API.hpp"
#include "TS29222_CAPIF_Events_API.hpp"
#include "aka_crypto/aead.hpp"
#include "aka_crypto/hex.hpp"
#include "capif_events.hpp"
#include "capif_logic.hpp"
#include "capif_security.hpp"
#include "capif_store.hpp"
#include "cert_issuer.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/redis.hpp"
#include "notifier.hpp"

namespace {

namespace http2 = sbi_core::http2;
using json = nlohmann::json;

constexpr std::string_view kProvRoot = "/api-provider-management/v1";
constexpr std::string_view kInvRoot = "/api-invoker-management/v1";
constexpr std::string_view kPubRoot = "/published-apis/v1";
constexpr std::string_view kDiscRoot = "/service-apis/v1";
constexpr std::string_view kEventsRoot = "/capif-events/v1";
constexpr std::string_view kSecRoot = "/capif-security/v1";

// A merge-patch body reduced to the members of its *Patch schema (APIProviderEnrolmentDetailsPatch,
// APIInvokerEnrolmentDetailsPatch, ServiceAPIDescriptionPatch): a member the schema does not
// define is not applied, so a PATCH cannot change what only a PUT may (ADR-0794 PR 2).
nlohmann::json patch_members(const nlohmann::json& body,
                             std::initializer_list<const char*> members) {
    nlohmann::json out = nlohmann::json::object();
    if (!body.is_object()) {
        return out;
    }
    for (const char* m : members) {
        if (const auto it = body.find(m); it != body.end()) {
            out[m] = *it;
        }
    }
    return out;
}
constexpr const char* kJson = "application/json";
constexpr const char* kMergePatch = "application/merge-patch+json";

// The request's media type, lower-cased and without parameters.
std::string media_type(const http2::Request& req) {
    const auto it = req.headers.find("content-type");
    if (it == req.headers.end()) {
        return {};
    }
    std::string type = it->second.substr(0, it->second.find(';'));
    while (!type.empty() && (type.back() == ' ' || type.back() == '\t')) {
        type.pop_back();
    }
    std::ranges::transform(
        type, type.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return type;
}

// 415 when the body is not of the media type the YAML declares for the operation (TS 29.500
// 5.2.7.2; Table 5.2.7.2-1 defines no 415 cause). A PATCH also names what it accepts.
std::optional<http2::Response> wrong_media_type(const http2::Request& req, const char* want) {
    if (media_type(req) == want) {
        return std::nullopt;
    }
    auto r = http2::problem_response(
        415, "Unsupported Media Type", std::string("this operation takes ") + want, std::nullopt);
    if (std::string_view(want) == kMergePatch) {
        r.headers.emplace("accept-patch", kMergePatch);
    }
    return r;
}

http2::Response json_response(int status, const json& body) {
    return http2::Response::json(status, body.dump());
}

http2::Response no_content() {
    http2::Response r;
    r.status = 204;
    return r;
}

http2::Response invalid_ie(const std::string& pointer,
                           const std::string& reason,
                           const char* cause = "MANDATORY_IE_INCORRECT") {
    return http2::problem_response(
        400,
        "Bad Request",
        pointer + ": " + reason,
        cause,
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), reason)});
}

// 403 for a request whose client certificate does not identify the owner of the resource. TS 29.500
// Table 5.2.7.2-1 and TS 29.222 define no cause for it.
http2::Response not_owner(const std::string& what) {
    return http2::problem_response(
        403, "Forbidden", "the client certificate does not identify " + what, std::nullopt);
}

// TS 29.500 5.2.7.2: a target resource that does not exist is 404; Table 5.2.7.2-1 has no cause for
// it (RESOURCE_URI_STRUCTURE_NOT_FOUND is for a path that matches no resource structure).
http2::Response not_found(const std::string& what) {
    return http2::problem_response(404, "Not Found", what + " does not exist", std::nullopt);
}

// TS 29.500 Table 5.2.7.2-1 / ADR-0535: a create refused by a configured store limit.
http2::Response store_full(const std::string& what) {
    return http2::problem_response(500,
                                   "Internal Server Error",
                                   "the CCF holds its limit of " + what,
                                   "INSUFFICIENT_RESOURCES");
}

// ---- Credentials (TS 33.122 6.1 steps 3-4; regSec, TS 29.222 5.11.2.2.2) -----------------------

struct TrustedIssuer {
    std::string iss;
    std::shared_ptr<sbi_core::jwt::Verifier> verifier;
};

// Checks a JWT against the configured issuers: a valid ES256 signature of one of them, its "iss",
// "exp" present and not passed, and "aud" naming this CCF. nullopt when accepted, else why not.
std::optional<std::string> check_credential(const std::string& token,
                                            const std::vector<TrustedIssuer>& issuers,
                                            const std::string& ccf_id) {
    std::string why = "no configured issuer";
    for (const auto& issuer : issuers) {
        const auto r = issuer.verifier->verify(token);
        if (!r.valid) {
            why = r.error;
            continue;
        }
        if (std::ranges::find(r.missing_claims, "exp") != r.missing_claims.end()) {
            return "the token has no exp claim";
        }
        if (std::ranges::find(r.audiences, ccf_id) == r.audiences.end()) {
            return "the token's aud does not name this CCF (" + ccf_id + ")";
        }
        return std::nullopt;
    }
    return why;
}

std::optional<std::string> bearer_token(const http2::Request& req) {
    const auto it = req.headers.find("authorization");
    if (it == req.headers.end()) {
        return std::nullopt;
    }
    constexpr std::string_view kBearer = "Bearer ";
    if (it->second.size() <= kBearer.size() ||
        !std::equal(kBearer.begin(), kBearer.end(), it->second.begin(), [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        })) {
        return std::nullopt;
    }
    return it->second.substr(kBearer.size());
}

// RFC 6750 3.1: a request without credentials gets a challenge without an error code.
http2::Response credential_missing(const std::string& api_uri) {
    auto r = http2::problem_response(
        401, "Unauthorized", "the onboarding credential (Bearer token) is missing", std::nullopt);
    r.headers.emplace("www-authenticate", "Bearer realm=\"" + api_uri + "\"");
    return r;
}

// ---- Configuration
// -------------------------------------------------------------------------------

aka_crypto::Aes256Key read_kek(const std::string& path) {
    std::ifstream in(path);
    std::string text;
    in >> text;
    const auto kek = aka_crypto::from_hex<32>(text);
    if (!kek) {
        nf_config::fatal("capif: the regSec key-encryption key " + path +
                         " is missing or not 64 hexadecimal digits");
    }
    return *kek;
}

std::string
seal_hex(const aka_crypto::Aes256Key& kek, const std::string& plaintext, const std::string& aad) {
    const std::vector<std::uint8_t> bytes(plaintext.begin(), plaintext.end());
    const auto sealed = aka_crypto::aes256gcm_seal(kek, bytes, aad);
    return sealed ? aka_crypto::to_hex(*sealed) : std::string{};
}

std::optional<std::string>
open_hex(const aka_crypto::Aes256Key& kek, const std::string& sealed_hex, const std::string& aad) {
    const auto bytes = aka_crypto::from_hex(sealed_hex);
    if (!bytes) {
        return std::nullopt;
    }
    const auto opened = aka_crypto::aes256gcm_open(kek, *bytes, aad);
    if (!opened) {
        return std::nullopt;
    }
    return std::string(opened->begin(), opened->end());
}

} // namespace

int main() {
    sbi_core::init_logging("capif");
    sbi_core::init_tracing("capif");

    const auto config = nf_config::load("capif", CONFIG_DIR);
    const auto bind = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto port = nf_config::require<unsigned short>(config, "port", "CAPIF_PORT");
    const auto onboarding_port =
        nf_config::require<unsigned short>(config, "onboarding_port", "CAPIF_ONBOARDING_PORT");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "CAPIF_METRICS_BIND_ADDRESS");
    // {apiRoot} of the mutual-TLS listener: the Location of a created resource, since every later
    // operation on it is served there (TS 29.222 10.2).
    const auto api_root = nf_config::require<std::string>(config, "api_root", "CAPIF_API_ROOT");
    // {apiRoot} of the onboarding listener, for the WWW-Authenticate realm (TS 29.500 6.7.3).
    const auto onboarding_api_root =
        nf_config::require<std::string>(config, "onboarding_api_root", "CAPIF_ONBOARDING_API_ROOT");
    const auto ccf_id = nf_config::require<std::string>(config, "ccf_id", "CAPIF_CCF_ID");
    const auto redis_url = nf_config::require<std::string>(config, "redis_url", "CAPIF_REDIS_URL");
    // Every file below is configured relative to CERTS_DIR (as the SEPP's, ADR-0529), or absolute.
    const std::string certs_dir = CERTS_DIR;
    const auto in_certs = [&certs_dir](const std::string& p) {
        return !p.empty() && p.front() == '/' ? p : certs_dir + "/" + p;
    };
    const auto trust_bundle =
        in_certs(nf_config::require<std::string>(config, "trust_bundle_path"));
    const auto ca_cert = in_certs(nf_config::require<std::string>(config, "ccf_ca_cert_path"));
    const auto ca_key = in_certs(nf_config::require<std::string>(config, "ccf_ca_key_path"));
    const auto kek_file = in_certs(nf_config::require<std::string>(config, "regsec_kek_file"));
    const auto validity =
        std::chrono::hours(nf_config::require<int>(config, "issued_cert_validity_hours"));
    const auto supported_methods_list =
        config.value("supported_security_methods", std::vector<std::string>{});
    const std::set<std::string> supported_methods(supported_methods_list.begin(),
                                                  supported_methods_list.end());
    const auto max_domains = config.value("max_provider_domains", std::size_t{1000});
    const auto max_invokers = config.value("max_api_invokers", std::size_t{10000});
    const auto max_service_apis = config.value("max_service_apis", std::size_t{10000});
    // ADR-0794 PR 3.
    const auto max_event_subscriptions =
        config.value("max_event_subscriptions", std::size_t{10000});
    const auto notification_queue = config.value("notification_queue_size", std::size_t{1000});
    const auto notification_timeout =
        std::chrono::milliseconds(config.value("notification_timeout_ms", 5000));
    const auto token_key =
        in_certs(nf_config::require<std::string>(config, "token_signing_key_path"));
    const auto token_validity =
        std::chrono::seconds(nf_config::require<int>(config, "token_validity_seconds"));
    // The CCF CA certificate: the "authenticationInfo" an AEF is given for an API invoker
    // (TS 33.122 6.5.2.2 step 2, the invoker's root CA certificate; ADR-0794 PR 3, G4).
    const auto ca_cert_pem = [&ca_cert] {
        std::ifstream in(ca_cert);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }();

    std::vector<TrustedIssuer> issuers;
    for (const auto& i : config.value("credential_issuers", json::array())) {
        const auto iss = i.at("iss").get<std::string>();
        issuers.push_back({iss,
                           std::make_shared<sbi_core::jwt::Verifier>(
                               in_certs(i.at("public_key_path").get<std::string>()), iss)});
    }
    if (issuers.empty()) {
        spdlog::warn("capif: no credential_issuers configured -- every onboarding and every "
                     "API provider registration will be refused");
    }

    const auto kek = read_kek(kek_file);
    const capif::CertIssuer cert_issuer(ca_cert, ca_key, validity);
    const capif::TokenSigner token_signer(token_key);

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("capif");
    auto ops = meter->CreateUInt64Counter(
        "capif_requests_total", "CAPIF Provider and Invoker Management requests, by operation");
    auto refused = meter->CreateUInt64Counter(
        "capif_refusals_total",
        "CAPIF Provider and Invoker Management requests refused, by reason");

    auto redis =
        nf_config::connect_redis_or_die(redis_url, "capif", nf_config::redis_auth(config, "CAPIF"));
    capif::CapifStore store(
        redis, max_domains, max_invokers, max_service_apis, max_event_subscriptions);

    const http2::TlsConfig mutual_tls{
        .cert_path = certs_dir + "/capif/cert.pem",
        .key_path = certs_dir + "/capif/key.pem",
        .ca_path = trust_bundle,
        .verify = {},
    };
    auto notifications = meter->CreateUInt64Counter(
        "capif_notifications_total",
        "CAPIF notifications (Notify_Event, authorization revoked), by outcome");
    capif::Notifier notifier(mutual_tls,
                             notification_queue,
                             notification_timeout,
                             [&notifications](const std::string& outcome) {
                                 notifications->Add(1, {{"outcome", outcome}});
                             });

    // ---- Notify_Event (TS 29.222 5.4.2.4, ADR-0794 PR 3) ----------------------------------------
    // Sends `occ` to every subscription that reports it. A subscription past its monDur is removed
    // instead; one that reaches its report limit (maxReportNbr, ONE_TIME) is removed after its
    // last report.
    const auto emit = [&store, &notifier](const capif::EventOccurrence& occ) {
        const auto now = std::chrono::system_clock::now();
        for (const auto& doc : store.event_subscriptions()) {
            const auto id = doc.value("id", std::string{});
            sbi_gen::EventSubscription_CAPIF_Events_API sub;
            try {
                sub = doc.at("sub").get<sbi_gen::EventSubscription_CAPIF_Events_API>();
            } catch (const json::exception&) {
                continue;
            }
            if (capif::expired(sub, now)) {
                store.delete_event_subscription(id);
                continue;
            }
            const auto n = capif::notification_for(sub, id, occ, doc.value("invoker", false));
            if (!n) {
                continue;
            }
            notifier.post(sub.notificationDestination, json(*n));
            const auto limit = capif::report_limit(sub);
            if (limit && store.count_report(id) >= *limit) {
                store.delete_event_subscription(id);
            }
        }
    };
    const auto api_occurrence = [](const std::string& event,
                                   const sbi_gen::ServiceAPIDescription& api) {
        capif::EventOccurrence occ;
        occ.event = event;
        if (api.apiId) {
            occ.api_ids.push_back(*api.apiId);
        }
        for (const auto& p : api.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
            occ.aef_ids.push_back(p.aefId);
        }
        if (event == sbi_gen::CAPIFEvent::SERVICE_API_UPDATE) {
            occ.apis.push_back(api);
        }
        return occ;
    };
    const auto invoker_occurrence = [](const std::string& event, const std::string& invoker_id) {
        capif::EventOccurrence occ;
        occ.event = event;
        occ.api_invoker_ids.push_back(invoker_id);
        return occ;
    };
    // API_INVOKER_ONBOARDING_CRITERIA_FAILED: the requested APIs are what an aefIds/apiIds filter
    // matches; the invoker ID only when it has one (an update).
    const auto criteria_occurrence = [](const std::vector<sbi_gen::OnboardingCriteria>& unmet,
                                        const std::optional<sbi_gen::APIList>& requested,
                                        const std::optional<std::string>& invoker_id) {
        capif::EventOccurrence occ;
        occ.event = sbi_gen::CAPIFEvent::API_INVOKER_ONBOARDING_CRITERIA_FAILED;
        occ.criteria = unmet;
        if (invoker_id) {
            occ.api_invoker_ids.push_back(*invoker_id);
        }
        if (requested && requested->serviceAPIDescriptions) {
            for (const auto& a : *requested->serviceAPIDescriptions) {
                if (a.apiId) {
                    occ.api_ids.push_back(*a.apiId);
                }
                for (const auto& p : a.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{})) {
                    occ.aef_ids.push_back(p.aefId);
                }
            }
        }
        return occ;
    };
    // Removes the event subscriptions of a subscriber that is no longer onboarded or registered.
    const auto drop_subscriptions_of = [&store](const std::vector<std::string>& subscribers) {
        for (const auto& doc : store.event_subscriptions()) {
            if (std::ranges::find(subscribers, doc.value("subscriberId", std::string{})) !=
                subscribers.end()) {
                store.delete_event_subscription(doc.value("id", std::string{}));
            }
        }
    };

    http2::TlsConfig onboarding_tls = mutual_tls;
    onboarding_tls.require_client_cert = false; // TS 29.222 10.2: server certificate only

    boost::asio::io_context ioc;
    // No Authorizer is set: the CAPIF APIs authenticate the caller by its TLS client certificate
    // (TS 33.122 6.3, 6.6), not by an NRF access token -- the CCF is outside the NRF's domain. The
    // onboarding route checks its own credential (below).
    http2::Server server(ioc, bind, port, mutual_tls);
    http2::Server onboarding_server(ioc, bind, onboarding_port, onboarding_tls);

    // ---- Provider domain functions: helpers shared by POST, PUT and PATCH ---------------------

    // Assigns identities to the functions that have none (or whose identity is not one of this
    // domain's, TS 29.222 5.11.2.3.2 2.b) and issues each a client certificate, re-using the one
    // already issued when the public key is unchanged. Functions whose public key is not accepted
    // are left out and described in the returned failure text (5.11.2.2.2 c, "failReason").
    const auto process_functions =
        [&cert_issuer](
            std::vector<sbi_gen::APIProviderFunctionDetails>& funcs,
            const std::vector<sbi_gen::APIProviderFunctionDetails>& previous) -> std::string {
        std::string failures;
        std::vector<sbi_gen::APIProviderFunctionDetails> kept;
        for (std::size_t i = 0; i < funcs.size(); ++i) {
            auto f = funcs[i];
            const sbi_gen::APIProviderFunctionDetails* old = nullptr;
            if (f.apiProvFuncId.has_value()) {
                const auto it = std::ranges::find_if(
                    previous, [&](const auto& p) { return p.apiProvFuncId == f.apiProvFuncId; });
                old = it == previous.end() ? nullptr : &*it;
            }
            if (old == nullptr) {
                f.apiProvFuncId = f.apiProvFuncRole.value + "-" + sbi_core::generate_uuid_v4();
            }
            if (old != nullptr && old->regInfo.apiProvPubKey == f.regInfo.apiProvPubKey &&
                old->regInfo.apiProvCert.has_value()) {
                f.regInfo.apiProvCert = old->regInfo.apiProvCert;
            } else {
                const auto cert = cert_issuer.issue(f.regInfo.apiProvPubKey, *f.apiProvFuncId);
                if (!cert.has_value()) {
                    failures += (failures.empty() ? "" : "; ") + std::string("apiProvFuncs/") +
                                std::to_string(i) + " (" + f.apiProvFuncRole.value +
                                "): apiProvPubKey not accepted: " + cert.error();
                    continue;
                }
                f.regInfo.apiProvCert = *cert;
            }
            kept.push_back(std::move(f));
        }
        funcs = std::move(kept);
        return failures;
    };

    const auto func_ids = [](const sbi_gen::APIProviderEnrolmentDetails& d) {
        std::vector<std::string> ids;
        for (const auto& f :
             d.apiProvFuncs.value_or(std::vector<sbi_gen::APIProviderFunctionDetails>{})) {
            if (f.apiProvFuncId) {
                ids.push_back(*f.apiProvFuncId);
            }
        }
        return ids;
    };

    // The stored document of a domain (no regSec) and the regSec opened from its sealed copy.
    const auto load_domain = [&store, &kek](const std::string& id)
        -> std::optional<std::pair<sbi_gen::APIProviderEnrolmentDetails, std::string>> {
        auto doc = store.provider_domain(id);
        const auto sealed = store.regsec_sealed(id);
        if (!doc || doc->is_discarded() || !sealed) {
            return std::nullopt;
        }
        const auto regsec = open_hex(kek, *sealed, capif::CapifStore::regsec_key(id));
        if (!regsec) {
            return std::nullopt;
        }
        (*doc)["regSec"] = *regsec;
        try {
            return std::make_pair(doc->get<sbi_gen::APIProviderEnrolmentDetails>(), *regsec);
        } catch (const json::exception&) {
            return std::nullopt;
        }
    };

    // The document stored for a domain: the resource without regSec.
    const auto stored_doc = [](const sbi_gen::APIProviderEnrolmentDetails& d) {
        json j = d;
        j.erase("regSec");
        return j;
    };

    // Whether the client certificate is one the CCF issued to an API management function of `d`.
    const auto is_domain_amf = [](const http2::Request& req,
                                  const sbi_gen::APIProviderEnrolmentDetails& d) {
        for (const auto& f :
             d.apiProvFuncs.value_or(std::vector<sbi_gen::APIProviderFunctionDetails>{})) {
            if (f.apiProvFuncRole.value == sbi_gen::ApiProviderFuncRole::AMF &&
                f.apiProvFuncId == req.peer_cert_cn && !req.peer_cert_cn.empty()) {
                return true;
            }
        }
        return false;
    };

    // ---- Register_API_Provider (TS 29.222 5.11.2.2), CreateApiProvRegist
    // -------------------------
    server.add_route(
        "POST", std::string(kProvRoot) + "/registrations", [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "CreateApiProvRegist"}});
            if (auto r = wrong_media_type(req, kJson)) {
                return *r;
            }
            http2::Response err;
            auto body = http2::parse_json_body<sbi_gen::APIProviderEnrolmentDetails>(req, err);
            if (!body) {
                return err;
            }
            if (body->apiProvDomId.has_value()) {
                return invalid_ie("/apiProvDomId",
                                  "assigned by the CCF, not present in the registration request");
            }
            if (const auto why = check_credential(body->regSec, issuers, ccf_id)) {
                refused->Add(1, {{"reason", "regSec"}});
                return http2::problem_response(
                    403, "Forbidden", "regSec not accepted: " + *why, std::nullopt);
            }
            auto funcs =
                body->apiProvFuncs.value_or(std::vector<sbi_gen::APIProviderFunctionDetails>{});
            for (std::size_t i = 0; i < funcs.size(); ++i) {
                if (funcs[i].apiProvFuncId.has_value()) {
                    return invalid_ie(
                        "/apiProvFuncs/" + std::to_string(i) + "/apiProvFuncId",
                        "assigned by the CCF, not present in the registration request");
                }
            }
            const auto failures = process_functions(funcs, {});
            sbi_gen::APIProviderEnrolmentDetails out = *body;
            out.apiProvDomId = sbi_core::generate_uuid_v4();
            if (body->apiProvFuncs.has_value()) {
                out.apiProvFuncs = funcs;
            }
            out.failReason = failures.empty() ? std::nullopt : std::optional<std::string>(failures);
            out.apiProvName = std::nullopt; // RNAA (feature 2) not supported
            if (body->suppFeat.has_value()) {
                out.suppFeat =
                    capif::negotiate_features(body->suppFeat, capif::kProviderMgmtFeatures);
            }
            json stored = stored_doc(out);
            stored.erase("failReason");
            if (!store.create_provider_domain(*out.apiProvDomId, stored, func_ids(out))) {
                refused->Add(1, {{"reason", "store_full"}});
                return store_full("API provider domains");
            }
            store.set_regsec_sealed(
                *out.apiProvDomId,
                seal_hex(kek, out.regSec, capif::CapifStore::regsec_key(*out.apiProvDomId)));
            auto r = json_response(201, json(out));
            r.headers.emplace("location",
                              api_root + std::string(kProvRoot) + "/registrations/" +
                                  *out.apiProvDomId);
            spdlog::info("capif: API provider domain {} registered ({} function(s))",
                         *out.apiProvDomId,
                         funcs.size());
            return r;
        });

    // ---- Update_API_Provider (5.11.2.3): PUT and PATCH ------------------------------------------
    // Applies a new representation `next` to the domain `id` (already authorized): identities and
    // certificates for its functions, then the stored document. Answers 200 with the resource.
    const auto apply_domain_update = [&](const std::string& id,
                                         sbi_gen::APIProviderEnrolmentDetails next,
                                         const sbi_gen::APIProviderEnrolmentDetails& previous) {
        auto funcs = next.apiProvFuncs.value_or(std::vector<sbi_gen::APIProviderFunctionDetails>{});
        const auto failures = process_functions(
            funcs,
            previous.apiProvFuncs.value_or(std::vector<sbi_gen::APIProviderFunctionDetails>{}));
        if (next.apiProvFuncs.has_value()) {
            next.apiProvFuncs = funcs;
        }
        next.apiProvDomId = id;
        next.failReason = std::nullopt;
        next.apiProvName = std::nullopt;   // RNAA (feature 2) not supported
        next.suppFeat = previous.suppFeat; // negotiated at registration (TS 29.222 7.8)
        json stored = stored_doc(next);
        if (!store.replace_provider_domain(id, stored, func_ids(next))) {
            return not_found("API provider domain registration " + id);
        }
        store.set_regsec_sealed(id, seal_hex(kek, next.regSec, capif::CapifStore::regsec_key(id)));
        next.failReason = failures.empty() ? std::nullopt : std::optional<std::string>(failures);
        return json_response(200, json(next));
    };

    server.add_route("PUT",
                     std::string(kProvRoot) + "/registrations/{registrationId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "UpdateIndApiProvDomainRegist"}});
                         const auto id = req.path_params.at("registrationId");
                         if (auto r = wrong_media_type(req, kJson)) {
                             return *r;
                         }
                         http2::Response err;
                         auto body =
                             http2::parse_json_body<sbi_gen::APIProviderEnrolmentDetails>(req, err);
                         if (!body) {
                             return err;
                         }
                         const auto current = load_domain(id);
                         if (!current) {
                             return not_found("API provider domain registration " + id);
                         }
                         if (!is_domain_amf(req, current->first)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return not_owner("an API management function of " + id);
                         }
                         // 5.11.2.3.2: "apiProvDomId" shall remain unchanged.
                         if (body->apiProvDomId != std::optional<std::string>(id)) {
                             return invalid_ie("/apiProvDomId", "shall be present and equal " + id);
                         }
                         return apply_domain_update(id, *body, current->first);
                     });

    server.add_route(
        "PATCH",
        std::string(kProvRoot) + "/registrations/{registrationId}",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "ModifyIndApiProvDomainRegist"}});
            const auto id = req.path_params.at("registrationId");
            if (auto r = wrong_media_type(req, kMergePatch)) {
                return *r;
            }
            http2::Response err;
            // The body as the YAML defines it (APIProviderEnrolmentDetailsPatch), then applied as
            // an RFC 7396 merge patch to the current representation.
            if (!http2::parse_json_body<sbi_gen::APIProviderEnrolmentDetailsPatch>(req, err)) {
                return err;
            }
            const auto current = load_domain(id);
            if (!current) {
                return not_found("API provider domain registration " + id);
            }
            if (!is_domain_amf(req, current->first)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return not_owner("an API management function of " + id);
            }
            json merged = current->first;
            merged.merge_patch(
                patch_members(json::parse(req.body), {"apiProvFuncs", "apiProvDomInfo"}));
            sbi_gen::APIProviderEnrolmentDetails next;
            try {
                next = merged.get<sbi_gen::APIProviderEnrolmentDetails>();
            } catch (const json::exception& e) {
                return http2::problem_response(400,
                                               "Bad Request",
                                               std::string("the patched resource is invalid: ") +
                                                   e.what(),
                                               http2::dto_error_cause(e));
            }
            return apply_domain_update(id, next, current->first);
        });

    // ---- Deregister_API_Provider (5.11.2.4), DeleteIndApiProvDomainRegist
    // ------------------------
    server.add_route(
        "DELETE",
        std::string(kProvRoot) + "/registrations/{registrationId}",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "DeleteIndApiProvDomainRegist"}});
            const auto id = req.path_params.at("registrationId");
            const auto current = load_domain(id);
            if (!current) {
                return not_found("API provider domain registration " + id);
            }
            if (!is_domain_amf(req, current->first)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return not_owner("an API management function of " + id);
            }
            store.delete_provider_domain(id);
            // ADR-0794 PR 2, E4: the APIs the domain's APFs published go with it,
            // each reported SERVICE_API_UNAVAILABLE (PR 3).
            std::vector<sbi_gen::ServiceAPIDescription> gone;
            for (const auto& doc : store.service_apis()) {
                const auto publisher = doc.value("apfId", "");
                const auto& funcs = current->first.apiProvFuncs;
                if (funcs && std::ranges::any_of(*funcs, [&](const auto& f) {
                        return f.apiProvFuncId == publisher;
                    })) {
                    const auto api_id = doc.at("api").value("apiId", std::string{});
                    if (store.delete_service_api(api_id)) {
                        try {
                            gone.push_back(doc.at("api").get<sbi_gen::ServiceAPIDescription>());
                        } catch (const json::exception&) {
                        }
                    }
                }
            }
            // PR 3: the domain's functions are no longer subscribers.
            drop_subscriptions_of(func_ids(current->first));
            for (const auto& api : gone) {
                emit(api_occurrence(sbi_gen::CAPIFEvent::SERVICE_API_UNAVAILABLE, api));
            }
            spdlog::info("capif: API provider domain {} deregistered", id);
            return no_content();
        });

    // ---- API invoker: helpers -------------------------------------------------------------------

    // The published service APIs (PR 2), as generated DTOs; a stored document that no longer
    // parses is skipped.
    const auto published_apis = [&store]() {
        std::vector<sbi_gen::ServiceAPIDescription> out;
        for (const auto& doc : store.service_apis()) {
            try {
                out.push_back(doc.at("api").get<sbi_gen::ServiceAPIDescription>());
            } catch (const json::exception&) {
                spdlog::warn("capif: a stored service API does not parse; skipped");
            }
        }
        return out;
    };

    // The parts of an onboarding the CCF decides (ADR-0794 PR 2, E2): the "apiList" is the
    // requested APIs that are published; with CAPIF_Ext1 every requested API that is not is
    // reported in "failureReasons" with failureCode UNSPECIFIED (no other EnrolFailCause fits an
    // API that is simply not published). Attributes of features the CCF does not support are
    // removed.
    const auto settle_invoker = [&published_apis](sbi_gen::APIInvokerEnrolmentDetails& d,
                                                  const std::optional<sbi_gen::APIList>& requested,
                                                  bool ext1) {
        d.apiList = std::nullopt;
        d.failureReasons = std::nullopt;
        if (requested && requested->serviceAPIDescriptions &&
            !requested->serviceAPIDescriptions->empty()) {
            const auto result =
                capif::allowed_apis(*requested->serviceAPIDescriptions, published_apis());
            if (!result.allowed.empty()) {
                sbi_gen::APIList list;
                list.serviceAPIDescriptions = result.allowed;
                d.apiList = std::move(list);
            }
            if (ext1 && !result.unmatched.empty()) {
                sbi_gen::EnrolFailReason r;
                r.apiName = result.unmatched;
                r.failureCode.value = sbi_gen::EnrolFailCause::UNSPECIFIED;
                d.failureReasons = std::vector<sbi_gen::EnrolFailReason>{std::move(r)};
            }
        }
        if (!ext1) {
            d.onboardingInformation.onboardingCriteria = std::nullopt;
        }
        d.onboardingInformation.onboardingSecret = std::nullopt;
        d.requestTestNotification = std::nullopt; // Notification_test_event not supported
        d.websockNotifConfig = std::nullopt;      // Notification_websocket not supported
        d.expTime = std::nullopt;                 // ExpirationTime not supported
    };

    // ---- Onboard_API_Invoker (5.5.2.2), CreateOnboardedAPIInvoker: the onboarding listener
    // -------
    const std::string onboarding_api_uri = onboarding_api_root + std::string(kInvRoot);
    onboarding_server.add_route(
        "POST",
        std::string(kInvRoot) + "/onboardedInvokers",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "CreateOnboardedAPIInvoker"}});
            const auto token = bearer_token(req);
            if (!token) {
                refused->Add(1, {{"reason", "no_credential"}});
                return credential_missing(onboarding_api_uri);
            }
            if (const auto why = check_credential(*token, issuers, ccf_id)) {
                refused->Add(1, {{"reason", "credential"}});
                return http2::invalid_token_response(req,
                                                     "onboarding credential not accepted: " + *why);
            }
            if (auto r = wrong_media_type(req, kJson)) {
                return *r;
            }
            http2::Response err;
            auto body = http2::parse_json_body<sbi_gen::APIInvokerEnrolmentDetails>(req, err);
            if (!body) {
                return err;
            }
            if (body->apiInvokerId.has_value()) {
                return invalid_ie("/apiInvokerId",
                                  "assigned by the CCF, not present in the onboarding request");
            }
            // Table 8.4.4.2.2-1: "shall be provided in the HTTP POST request".
            if (!body->supportedFeatures.has_value()) {
                return invalid_ie("/supportedFeatures",
                                  "shall be provided in the onboarding request",
                                  "MANDATORY_IE_MISSING");
            }
            const auto features =
                capif::negotiate_features(body->supportedFeatures, capif::kInvokerMgmtFeatures);
            const bool ext1 = capif::has_feature(features, capif::kFeatureCapifExt1);
            if (ext1 && body->onboardingInformation.onboardingCriteria.has_value()) {
                const auto unmet = capif::unmet_criteria(
                    *body->onboardingInformation.onboardingCriteria, supported_methods);
                if (!unmet.empty()) {
                    refused->Add(1, {{"reason", "ONBOARDING_CRI_NOT_MET"}});
                    emit(criteria_occurrence(unmet, body->apiList, std::nullopt));
                    return http2::problem_response(
                        403,
                        "Forbidden",
                        "the CCF does not support every security method the onboarding "
                        "criteria request",
                        "ONBOARDING_CRI_NOT_MET");
                }
            }
            sbi_gen::APIInvokerEnrolmentDetails out = *body;
            out.apiInvokerId = sbi_core::generate_uuid_v4();
            const auto cert =
                cert_issuer.issue(out.onboardingInformation.apiInvokerPublicKey, *out.apiInvokerId);
            if (!cert) {
                return invalid_ie("/onboardingInformation/apiInvokerPublicKey", cert.error());
            }
            out.onboardingInformation.apiInvokerCertificate = *cert;
            out.supportedFeatures = features;
            settle_invoker(out, body->apiList, ext1);
            json stored = out;
            stored.erase("failureReasons");
            if (!store.create_invoker(*out.apiInvokerId, stored)) {
                refused->Add(1, {{"reason", "store_full"}});
                return store_full("onboarded API invokers");
            }
            auto r = json_response(201, json(out));
            r.headers.emplace("location",
                              api_root + std::string(kInvRoot) + "/onboardedInvokers/" +
                                  *out.apiInvokerId);
            spdlog::info("capif: API invoker {} onboarded", *out.apiInvokerId);
            emit(invoker_occurrence(sbi_gen::CAPIFEvent::API_INVOKER_ONBOARDED, *out.apiInvokerId));
            return r;
        },
        http2::RouteAuth::None);

    // ---- Update_API_Invoker_Details (5.5.2.5): PUT and PATCH, mutual TLS ------------------------
    // Checks the 5.5.2.5.2 invariants of `next` against `current`, then stores it. 200 with it.
    const auto apply_invoker_update = [&](const std::string& id,
                                          sbi_gen::APIInvokerEnrolmentDetails next,
                                          const sbi_gen::APIInvokerEnrolmentDetails& current,
                                          const std::optional<sbi_gen::APIList>& requested) {
        if (next.apiInvokerId != std::optional<std::string>(id)) {
            return invalid_ie("/apiInvokerId", "shall remain unchanged (" + id + ")");
        }
        const auto& now = current.onboardingInformation;
        auto& upd = next.onboardingInformation;
        if (upd.apiInvokerPublicKey != now.apiInvokerPublicKey) {
            return invalid_ie("/onboardingInformation/apiInvokerPublicKey",
                              "shall remain unchanged");
        }
        if (upd.apiInvokerCertificate.has_value() &&
            !capif::constant_time_equal(*upd.apiInvokerCertificate,
                                        now.apiInvokerCertificate.value_or(""))) {
            return invalid_ie("/onboardingInformation/apiInvokerCertificate",
                              "shall remain unchanged");
        }
        if (upd.onboardingSecret.has_value()) {
            return invalid_ie("/onboardingInformation/onboardingSecret",
                              "shall remain unchanged: this CCF provided none");
        }
        upd.apiInvokerCertificate = now.apiInvokerCertificate;
        next.supportedFeatures = current.supportedFeatures;
        const bool ext1 =
            capif::has_feature(next.supportedFeatures.value_or("0"), capif::kFeatureCapifExt1);
        if (ext1 && upd.onboardingCriteria.has_value()) {
            if (const auto unmet =
                    capif::unmet_criteria(*upd.onboardingCriteria, supported_methods);
                !unmet.empty()) {
                refused->Add(1, {{"reason", "ONBOARDING_CRI_NOT_MET"}});
                emit(criteria_occurrence(unmet, requested, id));
                return http2::problem_response(403,
                                               "Forbidden",
                                               "the CCF does not support every security method "
                                               "the onboarding criteria request",
                                               "ONBOARDING_CRI_NOT_MET");
            }
        }
        settle_invoker(next, requested, ext1);
        json stored = next;
        stored.erase("failureReasons");
        if (!store.replace_invoker(id, stored)) {
            return not_found("onboarded API invoker " + id);
        }
        emit(invoker_occurrence(sbi_gen::CAPIFEvent::API_INVOKER_UPDATED, id));
        return json_response(200, json(next));
    };

    const auto load_invoker =
        [&store](const std::string& id) -> std::optional<sbi_gen::APIInvokerEnrolmentDetails> {
        const auto doc = store.invoker(id);
        if (!doc || doc->is_discarded()) {
            return std::nullopt;
        }
        try {
            return doc->get<sbi_gen::APIInvokerEnrolmentDetails>();
        } catch (const json::exception&) {
            return std::nullopt;
        }
    };

    server.add_route("PUT",
                     std::string(kInvRoot) + "/onboardedInvokers/{onboardingId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "UpdateIndOnboardedAPIInvoker"}});
                         const auto id = req.path_params.at("onboardingId");
                         if (req.peer_cert_cn != id) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return not_owner("the API invoker " + id);
                         }
                         if (auto r = wrong_media_type(req, kJson)) {
                             return *r;
                         }
                         http2::Response err;
                         auto body =
                             http2::parse_json_body<sbi_gen::APIInvokerEnrolmentDetails>(req, err);
                         if (!body) {
                             return err;
                         }
                         const auto current = load_invoker(id);
                         if (!current) {
                             return not_found("onboarded API invoker " + id);
                         }
                         return apply_invoker_update(id, *body, *current, body->apiList);
                     });

    server.add_route(
        "PATCH",
        std::string(kInvRoot) + "/onboardedInvokers/{onboardingId}",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "ModifyIndOnboardedAPIInvoker"}});
            const auto id = req.path_params.at("onboardingId");
            if (req.peer_cert_cn != id) {
                refused->Add(1, {{"reason", "not_owner"}});
                return not_owner("the API invoker " + id);
            }
            if (auto r = wrong_media_type(req, kMergePatch)) {
                return *r;
            }
            http2::Response err;
            auto patch = http2::parse_json_body<sbi_gen::APIInvokerEnrolmentDetailsPatch>(req, err);
            if (!patch) {
                return err;
            }
            const auto current = load_invoker(id);
            if (!current) {
                return not_found("onboarded API invoker " + id);
            }
            json merged = *current;
            merged.merge_patch(patch_members(json::parse(req.body),
                                             {"onboardingInformation",
                                              "notificationDestination",
                                              "apiList",
                                              "apiInvokerInformation",
                                              "expTime"}));
            sbi_gen::APIInvokerEnrolmentDetails next;
            try {
                next = merged.get<sbi_gen::APIInvokerEnrolmentDetails>();
            } catch (const json::exception& e) {
                return http2::problem_response(400,
                                               "Bad Request",
                                               std::string("the patched resource is invalid: ") +
                                                   e.what(),
                                               http2::dto_error_cause(e));
            }
            return apply_invoker_update(id, next, *current, next.apiList);
        });

    // ---- Offboard_API_Invoker (5.5.2.3), DeleteIndOnboardedAPIInvoker ---------------------------
    server.add_route("DELETE",
                     std::string(kInvRoot) + "/onboardedInvokers/{onboardingId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "DeleteIndOnboardedAPIInvoker"}});
                         const auto id = req.path_params.at("onboardingId");
                         if (req.peer_cert_cn != id) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return not_owner("the API invoker " + id);
                         }
                         if (!store.delete_invoker(id)) {
                             return not_found("onboarded API invoker " + id);
                         }
                         // PR 3: its security context and event subscriptions go with it.
                         store.delete_security_context(id);
                         drop_subscriptions_of({id});
                         spdlog::info("capif: API invoker {} offboarded", id);
                         // TS 33.122 6.8 step 7: the AEFs learn of it by this event.
                         emit(invoker_occurrence(sbi_gen::CAPIFEvent::API_INVOKER_OFFBOARDED, id));
                         return no_content();
                     });

    // ---- CAPIF_Publish_Service_API (TS 29.222 5.3, ADR-0794 PR 2) -----------------------------

    // The provider domain a function ID belongs to, and that function's role there.
    const auto function_of =
        [&store, &load_domain](
            const std::string& func_id) -> std::optional<std::pair<std::string, std::string>> {
        const auto dom = store.domain_of_function(func_id);
        if (!dom) {
            return std::nullopt;
        }
        const auto d = load_domain(*dom);
        if (!d) {
            return std::nullopt;
        }
        for (const auto& f :
             d->first.apiProvFuncs.value_or(std::vector<sbi_gen::APIProviderFunctionDetails>{})) {
            if (f.apiProvFuncId == func_id) {
                return std::make_pair(*dom, f.apiProvFuncRole.value);
            }
        }
        return std::nullopt;
    };

    // E1: the caller is the APF {apfId} -- its client certificate's CN, a registered function with
    // role APF. nullopt when it is, else the 403 to answer. On success `apf_domain` is its domain.
    const auto authorize_apf =
        [&function_of](const http2::Request& req,
                       const std::string& apf_id,
                       std::string& apf_domain) -> std::optional<http2::Response> {
        if (req.peer_cert_cn.empty() || req.peer_cert_cn != apf_id) {
            return not_owner("the API publishing function " + apf_id);
        }
        const auto f = function_of(apf_id);
        if (!f || f->second != sbi_gen::ApiProviderFuncRole::APF) {
            return http2::problem_response(403,
                                           "Forbidden",
                                           apf_id + " is not a registered API publishing function",
                                           std::nullopt);
        }
        apf_domain = f->first;
        return std::nullopt;
    };

    // E1: every AEF a published API names is a registered AEF of the APF's own domain; E5: the
    // attributes of features the CCF does not support are removed, and "apiSuppFeats" is kept only
    // with ApiSupportedFeaturePublishing. nullopt when the description is accepted.
    const auto settle_api =
        [&function_of](sbi_gen::ServiceAPIDescription& api,
                       const std::string& apf_domain,
                       const std::string& features) -> std::optional<http2::Response> {
        if (api.aefProfiles) {
            for (std::size_t i = 0; i < api.aefProfiles->size(); ++i) {
                auto& p = (*api.aefProfiles)[i];
                const auto f = function_of(p.aefId);
                if (!f || f->first != apf_domain ||
                    f->second != sbi_gen::ApiProviderFuncRole::AEF) {
                    return invalid_ie("/aefProfiles/" + std::to_string(i) + "/aefId",
                                      "not a registered API exposing function of the publishing "
                                      "function's API provider domain");
                }
                p.serviceKpis = std::nullopt; // EdgeApp_2
                p.ueIpRange = std::nullopt;   // RNAA
                p.grantTypes = std::nullopt;  // RNAA
            }
        }
        if (!capif::has_feature(features, capif::kFeatureApiSupportedFeaturePublishing)) {
            api.apiSuppFeats = std::nullopt;
        }
        api.apiStatus = std::nullopt;    // ApiStatusMonitoring
        api.apiProvName = std::nullopt;  // RNAA
        api.netSliceInfo = std::nullopt; // SliceBasedAPIExposure
        api.pubApiPath = std::nullopt;   // CAPIF-6 interconnection, not served
        api.ccfId = std::nullopt;        // CAPIF-6 interconnection, not served
        return std::nullopt;
    };

    const auto api_location = [&api_root](const std::string& apf_id, const std::string& api_id) {
        return api_root + std::string(kPubRoot) + "/" + apf_id + "/service-apis/" + api_id;
    };

    // The published API `api_id` if `apf_id` published it.
    const auto load_api =
        [&store](const std::string& apf_id,
                 const std::string& api_id) -> std::optional<sbi_gen::ServiceAPIDescription> {
        const auto doc = store.service_api(api_id);
        if (!doc || doc->is_discarded() || doc->value("apfId", "") != apf_id) {
            return std::nullopt;
        }
        try {
            return doc->at("api").get<sbi_gen::ServiceAPIDescription>();
        } catch (const json::exception&) {
            return std::nullopt;
        }
    };

    // Publish_Service_API (5.3.2.2), CreateAPFPubAPIs
    server.add_route(
        "POST", std::string(kPubRoot) + "/{apfId}/service-apis", [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "CreateAPFPubAPIs"}});
            const auto apf_id = req.path_params.at("apfId");
            std::string apf_domain;
            if (auto r = authorize_apf(req, apf_id, apf_domain)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return *r;
            }
            if (auto r = wrong_media_type(req, kJson)) {
                return *r;
            }
            http2::Response err;
            auto api = http2::parse_json_body<sbi_gen::ServiceAPIDescription>(req, err);
            if (!api) {
                return err;
            }
            // Table 8.2.4.2.2-1: "apiId" shall not be present in the POST request.
            if (api->apiId.has_value()) {
                return invalid_ie("/apiId", "assigned by the CCF, not present in the request");
            }
            const auto features =
                capif::negotiate_features(api->supportedFeatures, capif::kPublishFeatures);
            if (auto r = settle_api(*api, apf_domain, features)) {
                return *r;
            }
            api->apiId = sbi_core::generate_uuid_v4();
            if (api->supportedFeatures.has_value()) {
                api->supportedFeatures = features;
            }
            if (!store.create_service_api(*api->apiId,
                                          json{{"apfId", apf_id}, {"api", json(*api)}})) {
                refused->Add(1, {{"reason", "store_full"}});
                return store_full("published service APIs");
            }
            auto r = json_response(201, json(*api));
            r.headers.emplace("location", api_location(apf_id, *api->apiId));
            spdlog::info(
                "capif: {} published service API {} ({})", apf_id, *api->apiId, api->apiName);
            emit(api_occurrence(sbi_gen::CAPIFEvent::SERVICE_API_AVAILABLE, *api));
            return r;
        });

    // Get_Service_API (5.3.2.4), GetAPFPubAPIs
    server.add_route(
        "GET", std::string(kPubRoot) + "/{apfId}/service-apis", [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "GetAPFPubAPIs"}});
            const auto apf_id = req.path_params.at("apfId");
            std::string apf_domain;
            if (auto r = authorize_apf(req, apf_id, apf_domain)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return *r;
            }
            json out = json::array();
            for (const auto& doc : store.service_apis()) {
                if (doc.value("apfId", "") == apf_id && doc.contains("api")) {
                    out.push_back(doc.at("api"));
                }
            }
            return json_response(200, out);
        });

    // Get_Service_API (5.3.2.4), GetIndAPFPubAPI
    server.add_route("GET",
                     std::string(kPubRoot) + "/{apfId}/service-apis/{serviceApiId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "GetIndAPFPubAPI"}});
                         const auto apf_id = req.path_params.at("apfId");
                         const auto api_id = req.path_params.at("serviceApiId");
                         std::string apf_domain;
                         if (auto r = authorize_apf(req, apf_id, apf_domain)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return *r;
                         }
                         const auto api = load_api(apf_id, api_id);
                         if (!api) {
                             return not_found("published service API " + api_id);
                         }
                         return json_response(200, json(*api));
                     });

    // Update_Service_API (5.3.2.5): PUT and PATCH. Replaces the stored API with `next` after the
    // same checks as a publication; "apiId" and the negotiated features stay those of the resource.
    const auto apply_api_update = [&](const std::string& apf_id,
                                      const std::string& api_id,
                                      const std::string& apf_domain,
                                      sbi_gen::ServiceAPIDescription next,
                                      const sbi_gen::ServiceAPIDescription& current) {
        if (next.apiId.has_value() && next.apiId != current.apiId) {
            return invalid_ie("/apiId", "shall remain " + api_id);
        }
        next.apiId = api_id;
        next.supportedFeatures = current.supportedFeatures;
        if (auto r = settle_api(next, apf_domain, current.supportedFeatures.value_or("0"))) {
            return *r;
        }
        if (!store.replace_service_api(api_id, json{{"apfId", apf_id}, {"api", json(next)}})) {
            return not_found("published service API " + api_id);
        }
        emit(api_occurrence(sbi_gen::CAPIFEvent::SERVICE_API_UPDATE, next));
        return json_response(200, json(next));
    };

    server.add_route("PUT",
                     std::string(kPubRoot) + "/{apfId}/service-apis/{serviceApiId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "UpdateIndAPFPubAPI"}});
                         const auto apf_id = req.path_params.at("apfId");
                         const auto api_id = req.path_params.at("serviceApiId");
                         std::string apf_domain;
                         if (auto r = authorize_apf(req, apf_id, apf_domain)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return *r;
                         }
                         if (auto r = wrong_media_type(req, kJson)) {
                             return *r;
                         }
                         http2::Response err;
                         auto body =
                             http2::parse_json_body<sbi_gen::ServiceAPIDescription>(req, err);
                         if (!body) {
                             return err;
                         }
                         const auto current = load_api(apf_id, api_id);
                         if (!current) {
                             return not_found("published service API " + api_id);
                         }
                         return apply_api_update(apf_id, api_id, apf_domain, *body, *current);
                     });

    server.add_route(
        "PATCH",
        std::string(kPubRoot) + "/{apfId}/service-apis/{serviceApiId}",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "ModifyIndAPFPubAPI"}});
            const auto apf_id = req.path_params.at("apfId");
            const auto api_id = req.path_params.at("serviceApiId");
            std::string apf_domain;
            if (auto r = authorize_apf(req, apf_id, apf_domain)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return *r;
            }
            if (auto r = wrong_media_type(req, kMergePatch)) {
                return *r;
            }
            http2::Response err;
            if (!http2::parse_json_body<sbi_gen::ServiceAPIDescriptionPatch>(req, err)) {
                return err;
            }
            const auto current = load_api(apf_id, api_id);
            if (!current) {
                return not_found("published service API " + api_id);
            }
            json merged = *current;
            merged.merge_patch(patch_members(json::parse(req.body),
                                             {"apiStatus",
                                              "aefProfiles",
                                              "description",
                                              "shareableInfo",
                                              "serviceAPICategory",
                                              "apiSuppFeats",
                                              "pubApiPath",
                                              "ccfId"}));
            sbi_gen::ServiceAPIDescription next;
            try {
                next = merged.get<sbi_gen::ServiceAPIDescription>();
            } catch (const json::exception& e) {
                return http2::problem_response(400,
                                               "Bad Request",
                                               std::string("the patched resource is invalid: ") +
                                                   e.what(),
                                               http2::dto_error_cause(e));
            }
            return apply_api_update(apf_id, api_id, apf_domain, next, *current);
        });

    // Unpublish_Service_API (5.3.2.3), DeleteIndAPFPubAPI
    server.add_route("DELETE",
                     std::string(kPubRoot) + "/{apfId}/service-apis/{serviceApiId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "DeleteIndAPFPubAPI"}});
                         const auto apf_id = req.path_params.at("apfId");
                         const auto api_id = req.path_params.at("serviceApiId");
                         std::string apf_domain;
                         if (auto r = authorize_apf(req, apf_id, apf_domain)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return *r;
                         }
                         const auto gone = load_api(apf_id, api_id);
                         if (!gone || !store.delete_service_api(api_id)) {
                             return not_found("published service API " + api_id);
                         }
                         spdlog::info("capif: {} unpublished service API {}", apf_id, api_id);
                         emit(api_occurrence(sbi_gen::CAPIFEvent::SERVICE_API_UNAVAILABLE, *gone));
                         return no_content();
                     });

    // ---- CAPIF_Discover_Service_API (TS 29.222 5.2, ADR-0794 PR 2), GetPubServAPIs -------------
    server.add_route(
        "GET", std::string(kDiscRoot) + "/allServiceAPIs", [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "GetPubServAPIs"}});
            const auto param = [&req](const char* name) -> std::optional<std::string> {
                const auto it = req.query_params.find(name);
                if (it == req.query_params.end()) {
                    return std::nullopt;
                }
                return it->second;
            };
            // Table 8.1.2.2.3.1-1: api-invoker-id is mandatory; E3: it is the caller.
            const auto invoker_id = param("api-invoker-id");
            if (!invoker_id) {
                return http2::problem_response(
                    400,
                    "Bad Request",
                    "the api-invoker-id query parameter is missing",
                    "MANDATORY_QUERY_PARAM_MISSING",
                    {sbi_core::invalid_query_param("api-invoker-id", "missing")});
            }
            if (req.peer_cert_cn.empty() || req.peer_cert_cn != *invoker_id ||
                !store.invoker(*invoker_id)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return not_owner("the onboarded API invoker " + *invoker_id);
            }
            const auto features =
                capif::negotiate_features(param("supported-features"), capif::kDiscoverFeatures);
            capif::DiscoverQuery q;
            q.api_name = param("api-name");
            q.api_version = param("api-version");
            q.comm_type = param("comm-type");
            q.protocol = param("protocol");
            q.aef_id = param("aef-id");
            q.data_format = param("data-format");
            q.api_cat = param("api-cat");
            if (capif::has_feature(features, capif::kFeatureApiSupportedFeatureQuery)) {
                q.api_supported_features = param("api-supported-features");
                if (q.api_supported_features && !q.api_name) {
                    return http2::problem_response(
                        400,
                        "Bad Request",
                        "api-supported-features may only be present with api-name",
                        "OPTIONAL_QUERY_PARAM_INCORRECT",
                        {sbi_core::invalid_query_param("api-supported-features",
                                                       "only with api-name")});
                }
            }
            if (capif::has_feature(features, capif::kFeatureMultiStepDiscovery)) {
                if (const auto ids = param("api-ids")) {
                    q.api_ids = http2::split_form_array(*ids);
                    // NOTE 3: with api-ids, every other filter shall be absent.
                    const bool others = std::ranges::any_of(req.query_params, [](const auto& kv) {
                        return kv.first != "api-ids" && kv.first != "supported-features" &&
                               kv.first != "api-invoker-id";
                    });
                    if (others) {
                        return http2::problem_response(
                            400,
                            "Bad Request",
                            "api-ids excludes every other filter (TS 29.222 table 8.1.2.2.3.1-1 "
                            "NOTE 3)",
                            "OPTIONAL_QUERY_PARAM_INCORRECT",
                            {sbi_core::invalid_query_param("api-ids", "other filters present")});
                    }
                }
            }
            sbi_gen::DiscoveredAPIs out;
            std::vector<sbi_gen::ServiceAPIDescription> found;
            for (const auto& api : published_apis()) {
                if (capif::matches(api, q)) {
                    found.push_back(capif::for_invoker(api));
                }
            }
            if (!found.empty()) {
                out.serviceAPIDescriptions = std::move(found);
            }
            if (param("supported-features")) {
                out.suppFeat = features;
            }
            return json_response(200, json(out));
        });

    // ---- CAPIF_Events_API (TS 29.222 5.4, 8.3; ADR-0794 PR 3) -----------------------------------

    // F2: the subscriber is the caller -- its client certificate's CN -- and an onboarded API
    // invoker or a registered API provider domain function. nullopt when it is, else the 403.
    // `is_invoker` tells which.
    const auto authorize_subscriber = [&store](const http2::Request& req,
                                               const std::string& subscriber_id,
                                               bool& is_invoker) -> std::optional<http2::Response> {
        if (req.peer_cert_cn.empty() || req.peer_cert_cn != subscriber_id) {
            return not_owner("the subscriber " + subscriber_id);
        }
        is_invoker = store.invoker(subscriber_id).has_value();
        if (!is_invoker && !store.domain_of_function(subscriber_id)) {
            return http2::problem_response(403,
                                           "Forbidden",
                                           subscriber_id +
                                               " is neither an onboarded API invoker nor a "
                                               "registered API provider domain function",
                                           std::nullopt);
        }
        return std::nullopt;
    };

    // The stored subscription `sub_id` if `subscriber_id` owns it.
    const auto load_subscription = [&store](const std::string& subscriber_id,
                                            const std::string& sub_id) -> std::optional<json> {
        auto doc = store.event_subscription(sub_id);
        if (!doc || doc->is_discarded() || doc->value("subscriberId", "") != subscriber_id ||
            !doc->contains("sub")) {
            return std::nullopt;
        }
        return doc;
    };

    // Settles and checks an updated subscription under the features negotiated at its creation,
    // then stores it. 200 with it.
    const auto apply_subscription_update =
        [&](const std::string& sub_id, json doc, sbi_gen::EventSubscription_CAPIF_Events_API next) {
            const auto features = doc.at("sub").value("supportedFeatures", std::string("0"));
            capif::settle_subscription(next, features);
            if (const auto bad =
                    capif::check_subscription(next, features, std::chrono::system_clock::now())) {
                return invalid_ie(bad->pointer,
                                  bad->reason,
                                  bad->optional_ie ? "OPTIONAL_IE_INCORRECT"
                                                   : "MANDATORY_IE_INCORRECT");
            }
            next.supportedFeatures = features;
            doc["sub"] = next;
            if (!store.replace_event_subscription(sub_id, doc)) {
                return not_found("CAPIF events subscription " + sub_id);
            }
            return json_response(200, json(next));
        };

    // Subscribe_Event (5.4.2.2), CreateEventSubsc
    server.add_route(
        "POST",
        std::string(kEventsRoot) + "/{subscriberId}/subscriptions",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "CreateEventSubsc"}});
            const auto subscriber = req.path_params.at("subscriberId");
            bool is_invoker = false;
            if (auto r = authorize_subscriber(req, subscriber, is_invoker)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return *r;
            }
            if (auto r = wrong_media_type(req, kJson)) {
                return *r;
            }
            http2::Response err;
            auto sub =
                http2::parse_json_body<sbi_gen::EventSubscription_CAPIF_Events_API>(req, err);
            if (!sub) {
                return err;
            }
            // Table 8.3.4.2.2-1: "shall be provided in the HTTP POST request".
            if (!sub->supportedFeatures) {
                return invalid_ie("/supportedFeatures",
                                  "shall be provided in the subscription request",
                                  "MANDATORY_IE_MISSING");
            }
            const auto features =
                capif::negotiate_features(sub->supportedFeatures, capif::kEventsFeatures);
            capif::settle_subscription(*sub, features);
            if (const auto bad =
                    capif::check_subscription(*sub, features, std::chrono::system_clock::now())) {
                return invalid_ie(bad->pointer,
                                  bad->reason,
                                  bad->optional_ie ? "OPTIONAL_IE_INCORRECT"
                                                   : "MANDATORY_IE_INCORRECT");
            }
            sub->supportedFeatures = features;
            const auto id = sbi_core::generate_uuid_v4();
            if (!store.create_event_subscription(id,
                                                 json{{"id", id},
                                                      {"subscriberId", subscriber},
                                                      {"invoker", is_invoker},
                                                      {"sub", json(*sub)}})) {
                refused->Add(1, {{"reason", "store_full"}});
                return store_full("CAPIF events subscriptions");
            }
            auto r = json_response(201, json(*sub));
            r.headers.emplace("location",
                              api_root + std::string(kEventsRoot) + "/" + subscriber +
                                  "/subscriptions/" + id);
            spdlog::info("capif: {} subscribed to CAPIF events ({})", subscriber, id);
            return r;
        });

    // Unsubscribe_Event (5.4.2.3), DeleteIndEventSubsc
    server.add_route("DELETE",
                     std::string(kEventsRoot) + "/{subscriberId}/subscriptions/{subscriptionId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "DeleteIndEventSubsc"}});
                         const auto subscriber = req.path_params.at("subscriberId");
                         const auto id = req.path_params.at("subscriptionId");
                         bool is_invoker = false;
                         if (auto r = authorize_subscriber(req, subscriber, is_invoker)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return *r;
                         }
                         if (!load_subscription(subscriber, id) ||
                             !store.delete_event_subscription(id)) {
                             return not_found("CAPIF events subscription " + id);
                         }
                         return no_content();
                     });

    // Update_Event_Subscription (5.4.2.5), UpdateIndEventSubsc (PUT)
    server.add_route("PUT",
                     std::string(kEventsRoot) + "/{subscriberId}/subscriptions/{subscriptionId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "UpdateIndEventSubsc"}});
                         const auto subscriber = req.path_params.at("subscriberId");
                         const auto id = req.path_params.at("subscriptionId");
                         bool is_invoker = false;
                         if (auto r = authorize_subscriber(req, subscriber, is_invoker)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return *r;
                         }
                         if (auto r = wrong_media_type(req, kJson)) {
                             return *r;
                         }
                         http2::Response err;
                         auto next =
                             http2::parse_json_body<sbi_gen::EventSubscription_CAPIF_Events_API>(
                                 req, err);
                         if (!next) {
                             return err;
                         }
                         auto doc = load_subscription(subscriber, id);
                         if (!doc) {
                             return not_found("CAPIF events subscription " + id);
                         }
                         return apply_subscription_update(id, std::move(*doc), std::move(*next));
                     });

    // Update_Event_Subscription (5.4.2.5), ModifyIndEventSubsc (PATCH)
    server.add_route("PATCH",
                     std::string(kEventsRoot) + "/{subscriberId}/subscriptions/{subscriptionId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "ModifyIndEventSubsc"}});
                         const auto subscriber = req.path_params.at("subscriberId");
                         const auto id = req.path_params.at("subscriptionId");
                         bool is_invoker = false;
                         if (auto r = authorize_subscriber(req, subscriber, is_invoker)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return *r;
                         }
                         if (auto r = wrong_media_type(req, kMergePatch)) {
                             return *r;
                         }
                         http2::Response err;
                         if (!http2::parse_json_body<sbi_gen::EventSubscriptionPatch>(req, err)) {
                             return err;
                         }
                         auto doc = load_subscription(subscriber, id);
                         if (!doc) {
                             return not_found("CAPIF events subscription " + id);
                         }
                         json merged = doc->at("sub");
                         merged.merge_patch(patch_members(
                             json::parse(req.body),
                             {"events", "eventFilters", "eventReq", "notificationDestination"}));
                         sbi_gen::EventSubscription_CAPIF_Events_API next;
                         try {
                             next = merged.get<sbi_gen::EventSubscription_CAPIF_Events_API>();
                         } catch (const json::exception& e) {
                             return http2::problem_response(
                                 400,
                                 "Bad Request",
                                 std::string("the patched resource is invalid: ") + e.what(),
                                 http2::dto_error_cause(e));
                         }
                         return apply_subscription_update(id, std::move(*doc), std::move(next));
                     });

    // ---- CAPIF_Security_API (TS 29.222 5.6, 8.5; TS 33.122 6.5.2; ADR-0794 PR 3) ----------------

    // The published descriptions of the APIs an onboarded invoker is allowed (its "apiList").
    const auto allowed_for = [&published_apis](const json& invoker_doc) {
        std::set<std::string> ids;
        if (const auto it = invoker_doc.find("apiList");
            it != invoker_doc.end() && it->contains("serviceAPIDescriptions")) {
            for (const auto& a : it->at("serviceAPIDescriptions")) {
                if (a.contains("apiId")) {
                    ids.insert(a.at("apiId").get<std::string>());
                }
            }
        }
        std::vector<sbi_gen::ServiceAPIDescription> out;
        for (auto& api : published_apis()) {
            if (api.apiId && ids.contains(*api.apiId)) {
                out.push_back(std::move(api));
            }
        }
        return out;
    };

    struct SecurityContext {
        capif::SettledSecurity settled;
        std::vector<capif::Revocation> revoked;
    };
    const auto load_context = [&store](const std::string& id) -> std::optional<SecurityContext> {
        const auto doc = store.security_context(id);
        if (!doc || doc->is_discarded()) {
            return std::nullopt;
        }
        try {
            SecurityContext c;
            c.settled.body = doc->at("ctx").get<sbi_gen::ServiceSecurity>();
            for (const auto& a : doc->at("aefs")) {
                c.settled.aefs.push_back(a.is_string() ? std::optional(a.get<std::string>())
                                                       : std::nullopt);
            }
            for (const auto& r : doc->value("revoked", json::array())) {
                c.revoked.push_back(
                    {r.at("aefId").get<std::string>(), r.at("apiId").get<std::string>()});
            }
            return c;
        } catch (const json::exception&) {
            return std::nullopt;
        }
    };
    const auto context_doc = [](const SecurityContext& c) {
        json aefs = json::array();
        for (const auto& a : c.settled.aefs) {
            aefs.push_back(a ? json(*a) : json(nullptr));
        }
        json revoked = json::array();
        for (const auto& r : c.revoked) {
            revoked.push_back({{"aefId", r.aef_id}, {"apiId", r.api_id}});
        }
        return json{{"ctx", json(c.settled.body)}, {"aefs", aefs}, {"revoked", revoked}};
    };

    // The caller is the API invoker {apiInvokerId} (its certificate) and still onboarded.
    const auto authorize_invoker =
        [&store](const http2::Request& req,
                 const std::string& id) -> std::variant<http2::Response, json> {
        if (req.peer_cert_cn.empty() || req.peer_cert_cn != id) {
            return not_owner("the API invoker " + id);
        }
        auto doc = store.invoker(id);
        if (!doc || doc->is_discarded()) {
            return not_found("onboarded API invoker " + id);
        }
        return std::move(*doc);
    };

    // G3/F6: the caller is a registered AEF named in the invoker's security context. Its ID (the
    // certificate's CN) and the context, or the response to give.
    const auto authorize_context_aef =
        [&function_of,
         &load_context](const http2::Request& req,
                        const std::string& id) -> std::variant<http2::Response, SecurityContext> {
        const auto f = function_of(req.peer_cert_cn);
        if (req.peer_cert_cn.empty() || !f || f->second != sbi_gen::ApiProviderFuncRole::AEF) {
            return http2::problem_response(403,
                                           "Forbidden",
                                           "the client certificate does not identify a "
                                           "registered API exposing function",
                                           std::nullopt);
        }
        auto ctx = load_context(id);
        if (!ctx) {
            return not_found("security context of API invoker " + id);
        }
        if (std::ranges::find(ctx->settled.aefs, std::optional(req.peer_cert_cn)) ==
            ctx->settled.aefs.end()) {
            return not_owner("an API exposing function of the security context of " + id);
        }
        return std::move(*ctx);
    };

    // The authorization revoked notification (8.5.3.2) to the invoker, and the
    // API_INVOKER_AUTHORIZATION_REVOKED event. The notification needs at least one API ID
    // (SecurityNotification "apiIds", 1..N); without one it is not sent.
    const auto notify_revoked = [&](const SecurityContext& ctx,
                                    const std::string& invoker_id,
                                    const std::string& aef_id,
                                    const std::vector<std::string>& api_ids,
                                    const std::string& cause) {
        if (!api_ids.empty()) {
            sbi_gen::SecurityNotification n;
            n.apiInvokerId = invoker_id;
            n.aefId = aef_id;
            n.apiIds = api_ids;
            n.cause.value = cause;
            notifier.post(ctx.settled.body.notificationDestination, json(n));
        }
        emit(
            invoker_occurrence(sbi_gen::CAPIFEvent::API_INVOKER_AUTHORIZATION_REVOKED, invoker_id));
    };

    const auto security_location = [&api_root](const std::string& id) {
        return api_root + std::string(kSecRoot) + "/trustedInvokers/" + id;
    };

    // Obtain_Security_Method (5.6.2.2), CreateSecIndTrustedAPIInv
    server.add_route(
        "PUT",
        std::string(kSecRoot) + "/trustedInvokers/{apiInvokerId}",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "CreateSecIndTrustedAPIInv"}});
            const auto id = req.path_params.at("apiInvokerId");
            auto who = authorize_invoker(req, id);
            if (auto* r = std::get_if<http2::Response>(&who)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return *r;
            }
            if (auto r = wrong_media_type(req, kJson)) {
                return *r;
            }
            http2::Response err;
            auto body = http2::parse_json_body<sbi_gen::ServiceSecurity>(req, err);
            if (!body) {
                return err;
            }
            auto settled = capif::settle_security(
                std::move(*body), allowed_for(std::get<json>(who)), supported_methods);
            if (const auto* bad = std::get_if<capif::InvalidIe>(&settled)) {
                return invalid_ie(bad->pointer,
                                  bad->reason,
                                  bad->optional_ie ? "OPTIONAL_IE_INCORRECT"
                                                   : "MANDATORY_IE_INCORRECT");
            }
            SecurityContext ctx{std::get<capif::SettledSecurity>(std::move(settled)), {}};
            switch (store.create_security_context(id, context_doc(ctx))) {
                case capif::CapifStore::CreateResult::Exists:
                    // ADR-0794 PR 3: a second PUT would clear the AEFs' revocations; the context is
                    // changed with the "update" custom operation.
                    return http2::problem_response(
                        403,
                        "Forbidden",
                        "a security context exists for " + id +
                            "; it is changed with POST .../trustedInvokers/" + id + "/update",
                        std::nullopt);
                case capif::CapifStore::CreateResult::Full:
                    refused->Add(1, {{"reason", "store_full"}});
                    return store_full("security contexts");
                case capif::CapifStore::CreateResult::Created:
                    break;
            }
            auto r = json_response(201, json(ctx.settled.body));
            r.headers.emplace("location", security_location(id));
            spdlog::info("capif: security context of API invoker {} created", id);
            return r;
        });

    // UpdateSecContIndAPIInv, the "update" custom operation (re-negotiates the methods; the
    // AEFs' revocations stay)
    server.add_route("POST",
                     std::string(kSecRoot) + "/trustedInvokers/{apiInvokerId}/update",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "UpdateSecContIndAPIInv"}});
                         const auto id = req.path_params.at("apiInvokerId");
                         auto who = authorize_invoker(req, id);
                         if (auto* r = std::get_if<http2::Response>(&who)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return *r;
                         }
                         if (auto r = wrong_media_type(req, kJson)) {
                             return *r;
                         }
                         http2::Response err;
                         auto body = http2::parse_json_body<sbi_gen::ServiceSecurity>(req, err);
                         if (!body) {
                             return err;
                         }
                         auto ctx = load_context(id);
                         if (!ctx) {
                             return not_found("security context of API invoker " + id);
                         }
                         // The features negotiated at creation stay.
                         body->supportedFeatures = ctx->settled.body.supportedFeatures;
                         auto settled = capif::settle_security(
                             std::move(*body), allowed_for(std::get<json>(who)), supported_methods);
                         if (const auto* bad = std::get_if<capif::InvalidIe>(&settled)) {
                             return invalid_ie(bad->pointer,
                                               bad->reason,
                                               bad->optional_ie ? "OPTIONAL_IE_INCORRECT"
                                                                : "MANDATORY_IE_INCORRECT");
                         }
                         ctx->settled = std::get<capif::SettledSecurity>(std::move(settled));
                         if (!store.replace_security_context(id, context_doc(*ctx))) {
                             return not_found("security context of API invoker " + id);
                         }
                         return json_response(200, json(ctx->settled.body));
                     });

    // Obtain_API_Invoker_Info (5.6.2.4), GetSecIndTrustedAPIInv: the entries of the calling AEF
    // only (step 1), with the information the query asks for (G4).
    server.add_route(
        "GET",
        std::string(kSecRoot) + "/trustedInvokers/{apiInvokerId}",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "GetSecIndTrustedAPIInv"}});
            const auto id = req.path_params.at("apiInvokerId");
            bool want[2] = {false, false};
            const char* names[2] = {"authenticationInfo", "authorizationInfo"};
            for (int i = 0; i < 2; ++i) {
                if (const auto it = req.query_params.find(names[i]); it != req.query_params.end()) {
                    if (it->second != "true" && it->second != "false") {
                        return http2::problem_response(
                            400,
                            "Bad Request",
                            std::string(names[i]) + " is a boolean",
                            "OPTIONAL_QUERY_PARAM_INCORRECT",
                            {sbi_core::invalid_query_param(names[i], "not true or false")});
                    }
                    want[i] = it->second == "true";
                }
            }
            auto got = authorize_context_aef(req, id);
            if (auto* r = std::get_if<http2::Response>(&got)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return *r;
            }
            const auto& ctx = std::get<SecurityContext>(got);
            const auto& aef = req.peer_cert_cn;
            const auto invoker = store.invoker(id);
            const auto allowed = invoker && !invoker->is_discarded()
                                     ? allowed_for(*invoker)
                                     : std::vector<sbi_gen::ServiceAPIDescription>{};
            const auto scope = capif::granted(ctx.settled, allowed, ctx.revoked, false);
            capif::ScopeMap at_aef;
            if (const auto it = scope.find(aef); it != scope.end()) {
                at_aef.insert(*it);
            }
            sbi_gen::ServiceSecurity out = ctx.settled.body;
            out.securityInfo.clear();
            for (std::size_t i = 0; i < ctx.settled.body.securityInfo.size(); ++i) {
                if (ctx.settled.aefs[i] != std::optional(aef)) {
                    continue;
                }
                auto e = ctx.settled.body.securityInfo[i];
                if (e.selSecurityMethod && want[0]) {
                    e.authenticationInfo = ca_cert_pem;
                }
                if (e.selSecurityMethod && want[1]) {
                    e.authorizationInfo = capif::format_scope(at_aef);
                }
                out.securityInfo.push_back(std::move(e));
            }
            return json_response(200, json(out));
        });

    // Revoke_Authorization (5.6.2.5) for every API, DeleteSecIndTrustedAPIInv (G3)
    server.add_route("DELETE",
                     std::string(kSecRoot) + "/trustedInvokers/{apiInvokerId}",
                     [&](const http2::Request& req) {
                         ops->Add(1, {{"operation", "DeleteSecIndTrustedAPIInv"}});
                         const auto id = req.path_params.at("apiInvokerId");
                         auto got = authorize_context_aef(req, id);
                         if (auto* r = std::get_if<http2::Response>(&got)) {
                             refused->Add(1, {{"reason", "not_owner"}});
                             return *r;
                         }
                         const auto& ctx = std::get<SecurityContext>(got);
                         const auto invoker = store.invoker(id);
                         std::vector<std::string> api_ids;
                         if (invoker && !invoker->is_discarded()) {
                             for (const auto& api : allowed_for(*invoker)) {
                                 api_ids.push_back(*api.apiId);
                             }
                         }
                         if (!store.delete_security_context(id)) {
                             return not_found("security context of API invoker " + id);
                         }
                         spdlog::info("capif: {} revoked every authorization of API invoker {}",
                                      req.peer_cert_cn,
                                      id);
                         // The request carries no cause; AUTHORIZATION_ISSUE is the one that says
                         // the API provider no longer authorizes the invoker (ADR-0794 PR 3,
                         // disclosed).
                         notify_revoked(ctx,
                                        id,
                                        req.peer_cert_cn,
                                        api_ids,
                                        sbi_gen::Cause_CAPIF_Security_API::AUTHORIZATION_ISSUE);
                         return no_content();
                     });

    // Revoke_Authorization (5.6.2.5) for some APIs, DeleteAuthIndAPIInvForAPIs (F6)
    server.add_route(
        "POST",
        std::string(kSecRoot) + "/trustedInvokers/{apiInvokerId}/delete",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "DeleteAuthIndAPIInvForAPIs"}});
            const auto id = req.path_params.at("apiInvokerId");
            auto got = authorize_context_aef(req, id);
            if (auto* r = std::get_if<http2::Response>(&got)) {
                refused->Add(1, {{"reason", "not_owner"}});
                return *r;
            }
            auto ctx = std::get<SecurityContext>(std::move(got));
            const auto& aef = req.peer_cert_cn;
            if (auto r = wrong_media_type(req, kJson)) {
                return *r;
            }
            http2::Response err;
            auto body = http2::parse_json_body<sbi_gen::SecurityNotification>(req, err);
            if (!body) {
                return err;
            }
            if (body->apiInvokerId != id) {
                return invalid_ie("/apiInvokerId",
                                  "is not the API invoker of the URI (" + id + ")");
            }
            if (body->aefId && *body->aefId != aef) {
                return invalid_ie("/aefId",
                                  "an AEF may revoke only its own authorizations",
                                  "OPTIONAL_IE_INCORRECT");
            }
            if (body->apiIds.empty()) {
                return invalid_ie("/apiIds", "at least one API ID (minItems 1)");
            }
            const auto invoker = store.invoker(id);
            const auto allowed = invoker && !invoker->is_discarded()
                                     ? allowed_for(*invoker)
                                     : std::vector<sbi_gen::ServiceAPIDescription>{};
            for (std::size_t i = 0; i < body->apiIds.size(); ++i) {
                const auto& api_id = body->apiIds[i];
                const bool exposed = std::ranges::any_of(allowed, [&](const auto& a) {
                    const auto profiles =
                        a.aefProfiles.value_or(std::vector<sbi_gen::AefProfile>{});
                    return a.apiId == api_id && std::ranges::any_of(profiles, [&](const auto& p) {
                               return p.aefId == aef;
                           });
                });
                if (!exposed) {
                    return invalid_ie("/apiIds/" + std::to_string(i),
                                      "not an API this AEF exposes to the API invoker");
                }
                if (std::ranges::find(ctx.revoked, capif::Revocation{aef, api_id}) ==
                    ctx.revoked.end()) {
                    ctx.revoked.push_back({aef, api_id});
                }
            }
            if (!store.replace_security_context(id, context_doc(ctx))) {
                return not_found("security context of API invoker " + id);
            }
            spdlog::info("capif: {} revoked {} authorization(s) of API invoker {}",
                         aef,
                         body->apiIds.size(),
                         id);
            notify_revoked(ctx, id, aef, body->apiIds, body->cause.value);
            return no_content();
        });

    // Obtain_Authorization (5.6.2.3), GetOAuthIndAPIInv: the token endpoint (RFC 6749 3.2;
    // TS 33.122 6.5.2.3, Annex C). Errors are AccessTokenErr (RFC 6749 5.2), not ProblemDetails.
    const auto token_error = [](int status, const char* error, const std::string& description) {
        sbi_gen::AccessTokenErr_CAPIF_Security_API e;
        e.error = error;
        e.error_description = description;
        auto r = json_response(status, json(e));
        r.headers.emplace("cache-control", "no-store");
        return r;
    };
    server.add_route(
        "POST",
        std::string(kSecRoot) + "/securities/{securityId}/token",
        [&](const http2::Request& req) {
            ops->Add(1, {{"operation", "GetOAuthIndAPIInv"}});
            const auto id = req.path_params.at("securityId");
            if (auto r = wrong_media_type(req, "application/x-www-form-urlencoded")) {
                return *r;
            }
            const auto form = capif::parse_form(req.body);
            if (!form) {
                return token_error(400,
                                   "invalid_request",
                                   "the body is not a form, or repeats "
                                   "a parameter");
            }
            const auto param = [&form](const char* n) -> std::optional<std::string> {
                const auto it = form->find(n);
                return it == form->end() ? std::nullopt : std::optional(it->second);
            };
            // F5: the client is authenticated by its certificate; client_id names it.
            if (req.peer_cert_cn.empty() || req.peer_cert_cn != id) {
                refused->Add(1, {{"reason", "not_owner"}});
                return token_error(401,
                                   "invalid_client",
                                   "the client certificate does not identify API invoker " + id);
            }
            const auto grant = param("grant_type");
            const auto client_id = param("client_id");
            if (!grant || !client_id) {
                return token_error(400, "invalid_request", "grant_type and client_id are required");
            }
            if (*grant != "client_credentials") {
                return token_error(400,
                                   "unsupported_grant_type",
                                   "only client_credentials (RNAA is not supported)");
            }
            if (*client_id != id) {
                return token_error(401, "invalid_client", "client_id is not " + id);
            }
            if (param("client_secret")) {
                // This CCF issues no onboarding secret (ADR-0794), so none can match.
                return token_error(401, "invalid_client", "no onboarding secret was issued");
            }
            if (param("resOwnerId") || param("authCode") || param("redirect_uri")) {
                return token_error(400, "invalid_request", "RNAA is not supported");
            }
            const auto invoker = store.invoker(id);
            if (!invoker || invoker->is_discarded()) {
                return token_error(401, "invalid_client", id + " is not an onboarded API invoker");
            }
            const auto ctx = load_context(id);
            if (!ctx) {
                return token_error(
                    400, "invalid_request", "no security context: Obtain_Security_Method first");
            }
            const auto granted =
                capif::granted(ctx->settled, allowed_for(*invoker), ctx->revoked, true);
            auto scope = granted;
            if (const auto requested = param("scope")) {
                const auto parsed = capif::parse_scope(*requested);
                if (!parsed || !capif::scope_within(*parsed, granted)) {
                    return token_error(400,
                                       "invalid_scope",
                                       "the scope is malformed or exceeds what the invoker may "
                                       "access with OAUTH");
                }
                scope = *parsed;
            }
            const auto scope_text = capif::format_scope(scope);
            if (scope_text.empty()) {
                return token_error(
                    400, "invalid_scope", "no allowed API for which OAUTH was selected");
            }
            sbi_gen::AccessTokenRsp_CAPIF_Security_API rsp;
            rsp.access_token = token_signer.sign(
                id, scope_text, std::chrono::system_clock::now() + token_validity);
            rsp.token_type = "Bearer";
            rsp.expires_in = token_validity.count();
            rsp.scope = scope_text;
            auto r = json_response(200, json(rsp));
            // RFC 6749 5.1.
            r.headers.emplace("cache-control", "no-store");
            r.headers.emplace("pragma", "no-cache");
            return r;
        });

    server.start();
    onboarding_server.start();
    spdlog::info("capif: CAPIF-1/3/4/5 on https://{}:{} (TLS 1.3 + mTLS), onboarding on "
                 "https://{}:{} (TLS 1.3, server certificate only)",
                 bind,
                 port,
                 bind,
                 onboarding_port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
