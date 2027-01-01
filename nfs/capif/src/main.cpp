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
//    6.1 NOTE 2) is not trusted, the CCF issues its own.
//
// Security, Events, Logging, Auditing, Access Control Policy, Routing Info and Open Discover
// (ADR-0993) are in capif_access_routes.cpp.

#include "sbi_core/authorizer.hpp"
#include "sbi_core/common_settings.hpp"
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
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "TS29222_CAPIF_API_Invoker_Management_API.hpp"
#include "TS29222_CAPIF_API_Provider_Management_API.hpp"
#include "TS29222_CAPIF_Discover_Service_API.hpp"
#include "aka_crypto/aead.hpp"
#include "aka_crypto/hex.hpp"
#include "capif_access_routes.hpp"
#include "capif_http.hpp"
#include "capif_logic.hpp"
#include "capif_store.hpp"
#include "cert_issuer.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/redis.hpp"

namespace {

namespace http2 = sbi_core::http2;
using json = nlohmann::json;
using capif::invalid_ie;
using capif::json_response;
using capif::kJson;
using capif::kMergePatch;
using capif::no_content;
using capif::not_found;
using capif::not_owner;
using capif::patch_members;
using capif::store_full;
using capif::wrong_media_type;

constexpr std::string_view kProvRoot = "/api-provider-management/v1";
constexpr std::string_view kInvRoot = "/api-invoker-management/v1";
constexpr std::string_view kPubRoot = "/published-apis/v1";
constexpr std::string_view kDiscRoot = "/service-apis/v1";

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

// RFC 6750 3.1: a request without credentials gets a challenge without an error code.
http2::Response credential_missing(const std::string& api_uri) {
    auto r = http2::problem_response(
        401, "Unauthorized", "the onboarding credential (Bearer token) is missing", std::nullopt);
    r.headers.emplace("www-authenticate", "Bearer realm=\"" + api_uri + "\"");
    return r;
}

// ---- Configuration
// -------------------------------------------------------------------------------

std::string read_text(const std::string& path) {
    std::ifstream in(path);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    if (text.empty()) {
        nf_config::fatal("capif: " + path + " is missing or empty");
    }
    return text;
}

// "access_control_policies": [{"apiName": "*", "apiInvokerId": "*", <members of ApiInvokerPolicy>}]
std::vector<capif::PolicyRule> read_policies(const json& config) {
    std::vector<capif::PolicyRule> out;
    for (auto entry : config.value("access_control_policies", json::array())) {
        capif::PolicyRule rule;
        try {
            rule.api_name = entry.value("apiName", "*");
            rule.api_invoker_id = entry.value("apiInvokerId", "*");
            entry.erase("apiName");
            entry["apiInvokerId"] = rule.api_invoker_id;
            rule.policy = entry.get<sbi_gen::ApiInvokerPolicy>();
        } catch (const json::exception& e) {
            nf_config::fatal(std::string("capif: access_control_policies: ") + e.what());
        }
        if (const auto why = capif::check(rule)) {
            nf_config::fatal("capif: access_control_policies: " + *why);
        }
        out.push_back(std::move(rule));
    }
    return out;
}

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
    // ADR-0993: the CCF signs the access tokens of the API invokers with a key of its own.
    const auto token_key =
        in_certs(nf_config::require<std::string>(config, "token_private_key_path"));
    std::map<std::string, std::set<std::string>> log_readers; // ADR-1079
    for (const auto& one : config.value("log_readers", json::array())) {
        log_readers[one.at("api_provider_domain").get<std::string>()] =
            one.at("reads").get<std::set<std::string>>();
    }
    capif::AccessSettings access{
        .api_root = api_root,
        .ccf_id = ccf_id,
        .security_methods = supported_methods,
        .ca_cert_pem = read_text(ca_cert),
        .token_validity =
            std::chrono::seconds(nf_config::require<int>(config, "token_validity_seconds")),
        .policies = read_policies(config),
        .resource_owner_functions =
            config.value("resource_owner_functions", std::set<std::string>{}),
        .operators = config.value("operators", std::set<std::string>{}),
        .log_readers = std::move(log_readers),
        .max_event_subscriptions = config.value("max_event_subscriptions", std::size_t{1000}),
        .max_invocation_logs = config.value("max_invocation_logs", std::size_t{100000}),
    };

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

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("capif");
    auto ops = meter->CreateUInt64Counter(
        "capif_requests_total", "CAPIF Provider and Invoker Management requests, by operation");
    auto refused = meter->CreateUInt64Counter(
        "capif_refusals_total",
        "CAPIF Provider and Invoker Management requests refused, by reason");

    auto redis =
        nf_config::connect_redis_or_die(redis_url, "capif", nf_config::redis_auth(config, "CAPIF"));
    capif::CapifStore store(redis, max_domains, max_invokers, max_service_apis);

    const http2::TlsConfig mutual_tls{
        .cert_path = certs_dir + "/capif/cert.pem",
        .key_path = certs_dir + "/capif/key.pem",
        .ca_path = trust_bundle,
        .verify = {},
    };
    http2::TlsConfig onboarding_tls = mutual_tls;
    onboarding_tls.require_client_cert = false; // TS 29.222 10.2: server certificate only

    boost::asio::io_context ioc;
    // No Authorizer is set: the CAPIF APIs authenticate the caller by its TLS client certificate
    // (TS 33.122 6.3, 6.6), not by an NRF access token -- the CCF is outside the NRF's domain. The
    // onboarding route checks its own credential (below).
    http2::Server server(ioc, bind, port, mutual_tls);
    http2::Server onboarding_server(ioc, bind, onboarding_port, onboarding_tls);

    sbi_core::jwt::Issuer token_issuer(token_key, ccf_id);
    capif::Outbox notices("notifications", mutual_tls, 10000);
    capif::Outbox aefs("revocations", mutual_tls, 10000);
    const auto peers = capif::parse_peers(config.value("peers", json::array()));
    if (!peers) {
        nf_config::fatal("capif: peers: " + peers.error());
    }
    capif::Interconnect others(store, *peers, ccf_id, mutual_tls);
    capif::AccessApis apis(
        store,
        token_issuer,
        notices,
        aefs,
        others,
        std::move(access),
        [&ops](const char* operation) { ops->Add(1, {{"operation", operation}}); });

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
            // ADR-0794 PR 2, E4: the APIs the domain's APFs published go with it.
            for (const auto& doc : store.service_apis()) {
                const auto publisher = doc.value("apfId", "");
                const auto& funcs = current->first.apiProvFuncs;
                if (funcs && std::ranges::any_of(*funcs, [&](const auto& f) {
                        return f.apiProvFuncId == publisher;
                    })) {
                    store.delete_service_api(doc.at("api").value("apiId", std::string{}));
                    apis.api_gone(doc.at("api").get<sbi_gen::ServiceAPIDescription>(), id);
                }
            }
            apis.domain_gone(id);
            others.changed();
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
            apis.invoker_event(sbi_gen::CAPIFEvent::API_INVOKER_ONBOARDED, *out.apiInvokerId);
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
            if (!capif::unmet_criteria(*upd.onboardingCriteria, supported_methods).empty()) {
                refused->Add(1, {{"reason", "ONBOARDING_CRI_NOT_MET"}});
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
        apis.invoker_event(sbi_gen::CAPIFEvent::API_INVOKER_UPDATED, id);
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
                         const auto doc = store.invoker(id);
                         if (!doc || !store.delete_invoker(id)) {
                             return not_found("onboarded API invoker " + id);
                         }
                         spdlog::info("capif: API invoker {} offboarded", id);
                         std::set<std::string> api_ids;
                         for (const auto& a : doc->value(
                                  "/apiList/serviceAPIDescriptions"_json_pointer, json::array())) {
                             api_ids.insert(a.value("apiId", ""));
                         }
                         apis.offboarded(id, api_ids);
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
        [&function_of, &others](const http2::Request& req,
                                const std::string& apf_id,
                                std::string& apf_domain) -> std::optional<http2::Response> {
        // TS 29.222 5.3.2.2: over CAPIF-6/6e it is a CAPIF core function that publishes.
        if (const auto* peer = others.by_ccf_id(apf_id)) {
            if (req.peer_cert_cn != peer->cert_cn) {
                return not_owner("the CAPIF core function " + apf_id);
            }
            apf_domain = capif::domain_of(*peer);
            return std::nullopt;
        }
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
    const auto settle_api = [&function_of, &others, &store](
                                sbi_gen::ServiceAPIDescription& api,
                                const std::string& apf_domain,
                                const std::string& features) -> std::optional<http2::Response> {
        const auto* peer = others.by_domain(apf_domain);
        if (api.aefProfiles) {
            for (std::size_t i = 0; i < api.aefProfiles->size(); ++i) {
                auto& p = (*api.aefProfiles)[i];
                const auto f = function_of(p.aefId);
                if (peer != nullptr) {
                    // Its AEFs are registered there. No name of one that is somebody else's.
                    const bool taken =
                        f || std::ranges::any_of(store.service_apis(), [&](const auto& doc) {
                            const auto profiles =
                                doc.value("/api/aefProfiles"_json_pointer, json::array());
                            return doc.value("apfId", "") != peer->ccf_id &&
                                   std::ranges::any_of(profiles, [&p](const auto& one) {
                                       return one.value("aefId", "") == p.aefId;
                                   });
                        });
                    if (taken) {
                        return invalid_ie("/aefProfiles/" + std::to_string(i) + "/aefId",
                                          "an API exposing function of another API provider "
                                          "domain");
                    }
                } else if (!f || f->first != apf_domain ||
                           f->second != sbi_gen::ApiProviderFuncRole::AEF) {
                    return invalid_ie("/aefProfiles/" + std::to_string(i) + "/aefId",
                                      "not a registered API exposing function of the publishing "
                                      "function's API provider domain");
                }
                p.serviceKpis = std::nullopt; // EdgeApp_2
                if (!capif::has_feature(features, capif::kFeaturePublishRnaa)) {
                    p.ueIpRange = std::nullopt;
                    p.grantTypes = std::nullopt;
                }
            }
        }
        if (!capif::has_feature(features, capif::kFeatureApiSupportedFeaturePublishing)) {
            api.apiSuppFeats = std::nullopt;
        }
        api.apiStatus = std::nullopt; // ApiStatusMonitoring
        if (!capif::has_feature(features, capif::kFeaturePublishRnaa)) {
            api.apiProvName = std::nullopt;
        }
        api.netSliceInfo = std::nullopt; // SliceBasedAPIExposure
        if (peer == nullptr) {           // CAPIF-6/6e only
            api.pubApiPath = std::nullopt;
            api.ccfId = std::nullopt;
        }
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
            apis.api_event(sbi_gen::CAPIFEvent::SERVICE_API_AVAILABLE, *api, apf_domain);
            apis.tell_policies();
            others.changed();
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
        apis.api_event(sbi_gen::CAPIFEvent::SERVICE_API_UPDATE, next, apf_domain);
        others.changed();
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
                         const auto api = load_api(apf_id, api_id);
                         if (!api || !store.delete_service_api(api_id)) {
                             return not_found("published service API " + api_id);
                         }
                         apis.api_gone(*api, apf_domain);
                         others.changed();
                         spdlog::info("capif: {} unpublished service API {}", apf_id, api_id);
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
            // TS 23.222 8.25.3.3: a peer CAPIF core function, by its CCF identifier.
            const auto* peer = others.by_ccf_id(*invoker_id);
            if (peer != nullptr && peer->cert_cn != req.peer_cert_cn) {
                peer = nullptr;
            }
            if (peer == nullptr && (req.peer_cert_cn.empty() || req.peer_cert_cn != *invoker_id ||
                                    !store.invoker(*invoker_id))) {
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
                if (capif::matches(api, q) && (peer == nullptr || capif::shared_with(api, *peer))) {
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

    apis.add_routes(server, onboarding_server);
    apis.tell_policies();

    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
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
    others.stop();
    notices.stop();
    aefs.stop();
    return 0;
}
