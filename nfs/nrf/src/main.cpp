// nfs/nrf: the real NRF (NF Repository Function), TS 29.510 Nnrf_NFManagement +
// Nnrf_NFDiscovery + Nnrf_AccessToken + Nnrf_Bootstrapping (specs/5G_APIs-REL-19/, commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6). Replaces the Phase 0 nfs/stub-nrf throwaway.
// Phase 2's first NF, dependency root for every NF that follows (PROMPT.md order: NRF -> AMF ->
// SMF -> UDM -> UDR -> AUSF -> PCF).
//
// In scope (see the procedure list agreed before this NF was built):
//   RegisterNFInstance, GetNFInstance, UpdateNFInstance (real RFC 6902 patch application),
//   DeregisterNFInstance, GetNFInstances, CreateSubscription, UpdateSubscription,
//   RemoveSubscription (all NFManagement.yaml), SearchNFInstances (NFDiscovery.yaml),
//   real signed-JWT OAuth2 token issuance (AccessToken.yaml), BootstrappingInfoRequest
//   (Bootstrapping.yaml -- gap-closure, ADR-0193/ADR-0194).
// Out of scope, deferred not dropped, per ADR-0193's own project-wide audit
// (docs/CAPABILITY_GAP_ANALYSIS.md): NFManagement's /shared-data* (multi-NRF federation -- no
// second NRF instance exists in this lab), /scp-domain-routing-info* (stale disclosure -- SCP now
// exists, ADR-0186, but this wiring hasn't been revisited).
//
// UPDATE (ADR-0211, Tier-B gap-closure): OptionsNFInstances (NFManagement.yaml),
// RetrieveStoredSearch/RetrieveCompleteSearch (NFDiscovery.yaml), and RetrieveKeyRequest
// (AccessToken.yaml) added -- the 4 undisclosed missing operations ADR-0193's own audit found.
// Real, disclosed: RetrieveStoredSearch/RetrieveCompleteSearch return the same real cached
// nfInstances (this NRF has no partial-vs-complete-profile filtering to distinguish them);
// RetrieveKeyRequest returns this NRF's own real JWT public key (the same
// certs/nrf-jwt/public.pem every NF's own Verifier already trusts) only when the request's
// `issuer` matches this NRF's own instance id, honest `404` otherwise (no other real issuer
// exists in this lab to serve a key for).
//
// Disclosed simplifications (see docs/DECISIONS.md for the full ADRs):
//   - In-memory storage only, no persistence across restarts.
//   - SearchNFInstances filters on target-nf-type, snssais, dnn, tai (ADR-0869) and aiot-area-ids,
//     not on the full query parameter set.
//   - Notifications follow the subscription (profile_filter.hpp, ADR-0868); shared data
//     (sharedDataIds) and profileChanges are not implemented.
//   - Notification delivery is synchronous best-effort (log on failure, do not retry) --
//     consistent with ADR-0006's synchronous HTTP/2 client.
//   - Stored search results (searchId cache) have no TTL eviction, same class of simplification
//     as NfRegistry/SubscriptionRegistry's own in-memory-only storage.

#include "sbi_core/authorizer.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <memory>
#include <regex>
#include <sstream>
#include <stop_token>
#include <thread>
#include <unordered_set>
#include <vector>

// ADR-0193/ADR-0194: TS29510_Nnrf_Bootstrapping.yaml, the Tier-A gap that started the
// full-project YAML coverage audit -- see docs/CAPABILITY_GAP_ANALYSIS.md's own ADR-0193 section.
#include "TS29510_Nnrf_Bootstrapping.hpp"
#include "aiot_discovery.hpp" // ADR-0797
#include "discovery_authz.hpp"
#include "nf_update.hpp"
#include "profile_filter.hpp"
#include "registry.hpp"
#include "token_authz.hpp"

// docs/DECISIONS.md ADR-0077 -- no hardcoded deployment literal in source.
#include "form.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "other_networks.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/nrf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/nrf/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "NRF";

// NRF's own nfInstanceId, fixed rather than randomly generated per run (unlike every other NF's,
// which self-generate one via sbi_core::generate_uuid_v4() since nobody else needs to know it in
// advance). NRF is every other NF's OAuth2 issuer (AccessTokenClaims.iss); a
// sbi_core::jwt::Verifier must be constructed with the exact expected issuer id, which means any
// NF other than NRF itself has no way to know that id if it were randomly regenerated every NRF
// restart. Discovered as a real bootstrapping gap while wiring AMF's Verifier (previously latent
// because NRF is the only process that both issues and, until now, ever verified its own tokens,
// so it could just pass itself its own freshly-generated id -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// The sbi-core helper (json_body.hpp); a local copy lagged behind it (no cause, ADR-0502).
using sbi_core::http2::problem_response;

// TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0613): one invalidParams entry, a JSON Pointer to the
// top-level member, for each of the required members `names` that the JSON object `body` lacks.
// Top-level only: every caller below checks required members of the request body's root object.
std::vector<sbi_core::InvalidParam> missing_body_members(const json& body,
                                                         std::initializer_list<const char*> names) {
    std::vector<sbi_core::InvalidParam> missing;
    for (const char* name : names) {
        if (!body.contains(name)) {
            missing.push_back(
                sbi_core::invalid_body_ie(json::json_pointer("/" + std::string(name))));
        }
    }
    return missing;
}

using nrf::parse_form_urlencoded;

// Returns nullopt if no Authorization header is present at all -- RegisterNFInstance/
// GetNFInstance/etc. all declare `security: [{}, oAuth2ClientCredentials:[...]]` in the YAML,
// i.e. an anonymous alternative is explicitly schema-permitted (bootstrap: an NF may not have a
// token yet before its first registration). If a header IS present, it must verify -- callers
// that want to reject anonymous access entirely can check has_value() themselves.
std::optional<sbi_core::jwt::VerifyResult> check_bearer(const sbi_core::http2::Request& req,
                                                        sbi_core::jwt::Verifier& verifier) {
    auto it = req.headers.find("authorization");
    if (it == req.headers.end()) {
        return std::nullopt;
    }
    const std::string& value = it->second;
    constexpr std::string_view kPrefix = "Bearer ";
    if (value.size() <= kPrefix.size() || value.compare(0, kPrefix.size(), kPrefix) != 0) {
        sbi_core::jwt::VerifyResult r;
        r.valid = false;
        r.error = "Authorization header present but not a Bearer token";
        return r;
    }
    return verifier.verify(value.substr(kPrefix.size()));
}

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #102, ADR-0079): real NFProfile semantic
// validation. Before this, RegisterNFInstance only checked that nfInstanceId/nfType/nfStatus
// KEYS were present (below), never that their VALUES were well-formed -- a malformed nfType or
// an out-of-range heartBeatTimer was silently accepted. Every constraint here is grounded
// directly in the real OpenAPI YAML, cited per field, not invented:
// - nfInstanceId: format=uuid, "shall be a UUID version 4" (TS29571_CommonData.yaml).
// - heartBeatTimer: type integer, minimum 1 (TS29510_Nnrf_NFManagement.yaml) -- no maximum is
//   declared in the spec, so none is enforced here.
// - nfType: TS29571_CommonData.yaml's NFType is an open anyOf[enum,string] (any string parses
//   without throwing, for wire round-tripping -- see sbi_gen::NFType's own comment) -- but NRF,
//   as the registry owning the canonical NF catalog, should still reject values outside the real
//   known set at registration time, the same real validation free5GC's own NRF applies. The set
//   below is the exact real enum list the spec (and this project's own codegen, sbi_gen::NFType)
//   already derived from the YAML, not independently invented.
// - nfStatus / nfServices[].nfServiceStatus: real 4-value enum (REGISTERED/SUSPENDED/
//   UNDISCOVERABLE/CANARY_RELEASE), both TS29510_Nnrf_NFManagement.yaml.
// - nfServices[].scheme: real {http,https} UriScheme enum (TS29571_CommonData.yaml).
// - nfServices[].ipEndPoints[].transport: TCP only -- NOT the more general TS29571_CommonData
//   TransportProtocol (which also allows UDP); THIS API's own local TransportProtocol schema
//   (TS29510_Nnrf_NFManagement.yaml) narrows it to TCP only, confirmed by reading the YAML
//   directly, not assumed from the more general type.
// - nfServices[].ipEndPoints[].port: minimum 0, maximum 65535 (TS29510_Nnrf_NFManagement.yaml).
// - ipv4Addresses[] / nfServices[].ipEndPoints[].ipv4Address: real dotted-decimal regex, copied
//   verbatim from TS29571_CommonData.yaml's Ipv4Addr pattern.
// - ipv6Addresses[] / nfServices[].ipEndPoints[].ipv6Address: real colon-hex regex pair, copied
//   verbatim from TS29571_CommonData.yaml's Ipv6Addr pattern.
// Returns nullopt if valid, else a human-readable reason for the first violation found.
const std::unordered_set<std::string>& known_nf_types() {
    static const std::unordered_set<std::string> types = {
        "NRF",      "UDM",        "AMF",    "SMF",      "AUSF",      "NEF",      "PCF",    "SMSF",
        "NSSF",     "UDR",        "LMF",    "GMLC",     "5G_EIR",    "SEPP",     "UPF",    "N3IWF",
        "AF",       "UDSF",       "BSF",    "CHF",      "NWDAF",     "PCSCF",    "CBCF",   "HSS",
        "UCMF",     "SOR_AF",     "SPAF",   "MME",      "SCSAS",     "SCEF",     "SCP",    "NSSAAF",
        "ICSCF",    "SCSCF",      "DRA",    "IMS_AS",   "AANF",      "5G_DDNMF", "NSACF",  "MFAF",
        "EASDF",    "DCCF",       "MB_SMF", "TSCTSF",   "ADRF",      "GBA_BSF",  "CEF",    "MB_UPF",
        "NSWOF",    "PKMF",       "MNPF",   "SMS_GMSC", "SMS_IWMSC", "MBSF",     "MBSTF",  "PANF",
        "IP_SM_GW", "SMS_ROUTER", "DCSF",   "MRF",      "MRFP",      "MF",       "SLPKMF", "RH",
        "EIF",      "AIOTF",      "ADM",
    };
    return types;
}

const std::unordered_set<std::string>& known_status_values() {
    static const std::unordered_set<std::string> statuses = {
        "REGISTERED", "SUSPENDED", "UNDISCOVERABLE", "CANARY_RELEASE"};
    return statuses;
}

bool is_uuid_v4(const std::string& s) {
    static const std::regex kPattern(
        "^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$", std::regex::icase);
    return std::regex_match(s, kPattern);
}

bool is_ipv4(const std::string& s) {
    static const std::regex kPattern(
        "^(([0-9]|[1-9][0-9]|1[0-9][0-9]|2[0-4][0-9]|25[0-5])\\.){3}([0-9]|[1-9][0-9]|1[0-9][0-9]"
        "|2[0-4][0-9]|25[0-5])$");
    return std::regex_match(s, kPattern);
}

bool is_ipv6(const std::string& s) {
    static const std::regex kPattern1(
        "^((:|(0?|([1-9a-f][0-9a-f]{0,3}))):)((0?|([1-9a-f][0-9a-f]{0,3})):){0,6}(:|(0?|([1-9a-f]"
        "[0-9a-f]{0,3})))$",
        std::regex::icase);
    static const std::regex kPattern2(
        "^((([^:]+:){7}([^:]+))|((([^:]+:)*[^:]+)?::(([^:]+:)*[^:]+)?))$", std::regex::icase);
    return std::regex_match(s, kPattern1) && std::regex_match(s, kPattern2);
}

std::optional<std::string> validate_ip_endpoint(const json& ep) {
    if (ep.contains("ipv4Address") && ep.at("ipv4Address").is_string() &&
        !is_ipv4(ep.at("ipv4Address").get<std::string>())) {
        return "ipEndPoints[].ipv4Address is not a valid dotted-decimal IPv4 address";
    }
    if (ep.contains("ipv6Address") && ep.at("ipv6Address").is_string() &&
        !is_ipv6(ep.at("ipv6Address").get<std::string>())) {
        return "ipEndPoints[].ipv6Address is not a valid IPv6 address";
    }
    if (ep.contains("transport") && ep.at("transport").is_string() &&
        ep.at("transport").get<std::string>() != "TCP") {
        return "ipEndPoints[].transport must be TCP (this API's own TransportProtocol schema, "
               "unlike the general one, allows only TCP)";
    }
    if (ep.contains("port") && ep.at("port").is_number()) {
        const auto port = ep.at("port").get<std::int64_t>();
        if (port < 0 || port > 65535) {
            return "ipEndPoints[].port must be in [0, 65535]";
        }
    }
    return std::nullopt;
}

std::optional<std::string> validate_nf_profile(const json& profile) {
    if (profile.contains("nfInstanceId") && profile.at("nfInstanceId").is_string() &&
        !is_uuid_v4(profile.at("nfInstanceId").get<std::string>())) {
        return "nfInstanceId must be a UUID v4";
    }
    if (profile.contains("nfType") && profile.at("nfType").is_string() &&
        !known_nf_types().contains(profile.at("nfType").get<std::string>())) {
        return "nfType '" + profile.at("nfType").get<std::string>() +
               "' is not a recognized NFType";
    }
    if (profile.contains("nfStatus") && profile.at("nfStatus").is_string() &&
        !known_status_values().contains(profile.at("nfStatus").get<std::string>())) {
        return "nfStatus '" + profile.at("nfStatus").get<std::string>() +
               "' is not one of REGISTERED/SUSPENDED/UNDISCOVERABLE/CANARY_RELEASE";
    }
    if (profile.contains("heartBeatTimer") && profile.at("heartBeatTimer").is_number()) {
        if (profile.at("heartBeatTimer").get<std::int64_t>() < 1) {
            return "heartBeatTimer must be >= 1";
        }
    }
    if (profile.contains("ipv4Addresses") && profile.at("ipv4Addresses").is_array()) {
        for (const auto& addr : profile.at("ipv4Addresses")) {
            if (addr.is_string() && !is_ipv4(addr.get<std::string>())) {
                return "ipv4Addresses contains an invalid IPv4 address";
            }
        }
    }
    if (profile.contains("ipv6Addresses") && profile.at("ipv6Addresses").is_array()) {
        for (const auto& addr : profile.at("ipv6Addresses")) {
            if (addr.is_string() && !is_ipv6(addr.get<std::string>())) {
                return "ipv6Addresses contains an invalid IPv6 address";
            }
        }
    }
    if (profile.contains("nfServices") && profile.at("nfServices").is_array()) {
        for (const auto& svc : profile.at("nfServices")) {
            if (svc.contains("scheme") && svc.at("scheme").is_string()) {
                const auto scheme = svc.at("scheme").get<std::string>();
                if (scheme != "http" && scheme != "https") {
                    return "nfServices[].scheme must be http or https";
                }
            }
            if (svc.contains("nfServiceStatus") && svc.at("nfServiceStatus").is_string() &&
                !known_status_values().contains(svc.at("nfServiceStatus").get<std::string>())) {
                return "nfServices[].nfServiceStatus '" +
                       svc.at("nfServiceStatus").get<std::string>() +
                       "' is not one of REGISTERED/SUSPENDED/UNDISCOVERABLE/CANARY_RELEASE";
            }
            if (svc.contains("ipEndPoints") && svc.at("ipEndPoints").is_array()) {
                for (const auto& ep : svc.at("ipEndPoints")) {
                    if (auto err = validate_ip_endpoint(ep); err.has_value()) {
                        return err;
                    }
                }
            }
        }
    }
    return std::nullopt;
}

} // namespace

int main() {
    const auto config = nf_config::load("nrf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    // ADR-0499 phase 2: authorize the requester before issuing a token. On by default (the user's
    // "require tokens by default"); config/nrf.json turns it off until the consumers and test
    // helpers register and present matching certificates (ADR-0499 phases 3-5).
    const bool token_authorization = nf_config::optional<bool>(config,
                                                               "access_token_authorization",
                                                               "NRF_ACCESS_TOKEN_AUTHORIZATION")
                                         .value_or(true);

    sbi_core::init_logging("nrf");
    sbi_core::init_tracing("nrf");
    sbi_core::init_metrics(metrics_bind_address);

    const std::string certs_dir = CERTS_DIR;
    const sbi_core::http2::TlsConfig server_tls{
        .cert_path = certs_dir + "/nrf/cert.pem",
        .key_path = certs_dir + "/nrf/key.pem",
        .ca_path = certs_dir + "/ca/ca.crt",
    };
    const sbi_core::http2::TlsConfig client_tls = server_tls; // NRF is also a client for
                                                              // notification delivery.

    const std::string nrf_instance_id = kNrfInstanceId;
    spdlog::info("nrf: starting, nfInstanceId={}", nrf_instance_id);

    sbi_core::jwt::Issuer issuer(certs_dir + "/nrf-jwt/private.pem", nrf_instance_id);
    sbi_core::jwt::Verifier verifier(certs_dir + "/nrf-jwt/public.pem", nrf_instance_id);

    // ADR-0873: with a Valkey the profiles and the subscriptions survive a restart; without one
    // every NF registers again at its next heart-beat, and the subscriptions are lost.
    nf_config::NfState state(
        nf_config::state_valkey(config, "NRF", "nrf"),
        nf_config::optional<std::string>(config, "state_name", "NRF_STATE_NAME").value_or("nrf"));
    auto nf_registry = std::make_shared<nrf::NfRegistry>(state.map("profiles"));
    auto sub_registry =
        std::make_shared<nrf::SubscriptionRegistry>(state.map("subscriptions"), state.first_id());
    if (state.kept()) {
        spdlog::info("nrf: {} NF profile(s) restored", nf_registry->list_all().size());
    }
    auto stored_searches = std::make_shared<nrf::StoredSearchStore>();
    auto notify_client = std::make_shared<sbi_core::http2::Client>(client_tls);
    // N27 (ADR-0915).
    nrf::NetworkSettings networks;
    try {
        networks = sbi_core::roaming::parse_settings(config, "nrf_api_root");
    } catch (const std::exception& e) {
        nf_config::fatal("nrf: " + std::string(e.what()));
    }
    const auto token_response =
        [&issuer](const auto& form, const std::string& scope, const json& more_claims) {
            const auto target = form.find("targetNfType");
            const auto issued = issuer.issue(form.at("nfInstanceId"),
                                             target == form.end() ? kNfType : target->second,
                                             scope,
                                             std::chrono::seconds(3600),
                                             more_claims);
            const json body{{"access_token", issued.token},
                            {"token_type", issued.token_type},
                            {"expires_in", issued.expires_in.count()},
                            {"scope", scope}};
            return sbi_core::http2::Response::json(200, body.dump());
        };
    // RFC 6749 5.1/5.2: token responses are never cached.
    const auto no_store = [](sbi_core::http2::Response r) {
        r.headers.emplace("cache-control", "no-store");
        r.headers.emplace("pragma", "no-cache");
        return r;
    };
    nrf::OtherNetworks other_networks(
        networks,
        nrf_instance_id,
        [notify_client](const auto& request) { return notify_client->send(request); },
        {.wrong_requester = [nf_registry, token_authorization](
                                const auto& form, const auto& req) -> std::optional<std::string> {
             auto own = form;
             own["targetNfType"] = kNfType; // the services are the other network's to check
             const auto decision =
                 token_authorization
                     ? nrf::authorize_token_request(
                           own,
                           nrf::TokenRequester{.cert_cn = req.peer_cert_cn,
                                               .cert_dns_names = req.peer_cert_dns_names},
                           [&](const std::string& id) { return nf_registry->get(id); },
                           [&](const std::string& t) { return nf_registry->search_by_type(t); })
                     : nrf::check_token_request_form(own);
             return decision.error.empty() ? std::nullopt : std::optional(decision.description);
         },
         .foreign_token =
             [&](const auto& form, const json& plmn_id) {
                 const auto decision =
                     nrf::authorize_foreign_token_request(form, plmn_id, [&](const std::string& t) {
                         return nf_registry->search_by_type(t);
                     });
                 if (!decision.error.empty()) {
                     spdlog::warn("nrf: access token for network {} refused ({}): {}",
                                  sbi_core::roaming::network_id(plmn_id),
                                  decision.error,
                                  decision.description);
                     return no_store(sbi_core::http2::Response::json(
                         400, nrf::access_token_err(decision).dump()));
                 }
                 return no_store(token_response(form,
                                                form.at("scope"),
                                                {{"consumerPlmnId", plmn_id},
                                                 {"producerPlmnId", networks.home_plmns.front()}}));
             },
         .subscription = [sub_registry](const std::string& id) { return sub_registry->get(id); },
         .keep_search =
             [stored_searches](json found) { return stored_searches->put(std::move(found)); }});

    auto meter = sbi_core::get_meter("nrf");
    auto registrations_counter = meter->CreateUInt64Counter(
        "nrf_registrations_total", "Total successful RegisterNFInstance calls");
    auto deregistrations_counter = meter->CreateUInt64Counter(
        "nrf_deregistrations_total", "Total successful DeregisterNFInstance calls");
    auto heartbeats_counter = meter->CreateUInt64Counter("nrf_heartbeats_total",
                                                         "Total successful UpdateNFInstance calls");
    auto tokens_counter =
        meter->CreateUInt64Counter("nrf_tokens_issued_total", "Total OAuth2 access tokens issued");

    // ADR-0262: the real TS 28.552 clause 5.10.1 / 5.10.3 measurements. Names are the spec's own,
    // cited in help text; metric names keep this project's `nrf_*_total` exporter namespace.
    //
    // The registration failure split is the spec's, not a status-code convenience: §5.10.1.3 is
    // failure due to ENCODING ERROR OF THE NF PROFILE (per TS 29.510) and §5.10.1.4 is failure due
    // to NRF INTERNAL ERROR. This handler's 400s are all profile-encoding failures (malformed
    // JSON, missing mandatory IE, invalid NFProfile), which is why they map to the first.
    auto nfs_reg_req_counter = meter->CreateUInt64Counter(
        "nrf_nfs_reg_req_total",
        "TS 28.552 5.10.1.1 NFS.RegReq -- NF service registration requests");
    auto nfs_reg_succ_counter = meter->CreateUInt64Counter(
        "nrf_nfs_reg_succ_total",
        "TS 28.552 5.10.1.2 NFS.RegSucc -- successful NF service registrations");
    auto nfs_reg_fail_encode_counter = meter->CreateUInt64Counter(
        "nrf_nfs_reg_fail_encode_err_total",
        "TS 28.552 5.10.1.3 NFS.RegFailEncodeErr -- failed registrations "
        "due to encoding error of the NF profile");
    // TS 28.552 5.10.1.4 (NFS.RegFailNrfErr) and 5.10.3.5 (NFS.DiscFailNrfErr) are
    // deliberately NOT exposed: neither handler has any internal-error path -- every
    // rejection either can produce is a profile-encoding or input-parameter failure.
    // Exporting a permanently-zero series would read as "measured, and none occurred",
    // which is a stronger claim than this build can make. Absent and explained beats
    // present and misleading.
    auto nfs_disc_req_counter = meter->CreateUInt64Counter(
        "nrf_nfs_disc_req_total", "TS 28.552 5.10.3.1 NFS.DiscReq -- NF discovery requests");
    auto nfs_disc_succ_counter = meter->CreateUInt64Counter(
        "nrf_nfs_disc_succ_total", "TS 28.552 5.10.3.2 NFS.DiscSucc -- successful NF discoveries");
    auto nfs_disc_fail_unauth_counter =
        meter->CreateUInt64Counter("nrf_nfs_disc_fail_unauth_total",
                                   "TS 28.552 5.10.3.3 NFS.DiscFailUnauth -- discoveries failed "
                                   "because the requester is unauthorized");
    auto nfs_disc_fail_input_counter =
        meter->CreateUInt64Counter("nrf_nfs_disc_fail_input_err_total",
                                   "TS 28.552 5.10.3.4 NFS.DiscFailInputErr -- discoveries failed "
                                   "due to an input parameter error");
    auto registered_gauge = meter->CreateInt64ObservableGauge(
        "nrf_registered_nf_count", "Number of NF instances currently registered");
    registered_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* registry = static_cast<nrf::NfRegistry*>(state);
            const auto count = static_cast<std::int64_t>(registry->list_all().size());
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(count);
            }
        },
        nf_registry.get());

    auto notify = [notify_client, sub_registry, &other_networks, &networks](
                      const std::string& nf_instance_id,
                      const std::optional<json>& before,
                      const std::optional<json>& after) {
        for (const auto& subscriber : sub_registry->active(std::time(nullptr))) {
            const bool foreign = other_networks.owner(subscriber.data).has_value();
            const auto shown = [&](const std::optional<json>& profile) {
                return foreign && profile.has_value() ? nrf::profile_for_other_network(*profile)
                                                      : profile;
            };
            const auto body = nrf::notification_for(
                subscriber.data,
                subscriber.api_root + "/nnrf-nfm/v1/nf-instances/" + nf_instance_id,
                shown(before),
                shown(after));
            if (!body) {
                continue;
            }
            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            req.url = subscriber.data.at("nfStatusNotificationUri").get<std::string>();
            req.headers.emplace(sbi_core::headers::kCallback, "Nnrf_NFManagement_NFStatusNotify");
            req.headers.emplace("content-type", "application/json");
            req.body = body->dump();
            if (foreign) {
                networks.through_sepp(req);
            }
            auto resp = notify_client->send(req);
            if (!resp.has_value()) {
                spdlog::warn("nrf: notification delivery to {} failed: {}", req.url, resp.error());
            }
        }
    };

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #102, ADR-0079): real heartbeat-expiry
    // sweep, open5GS's own real per-NF `t_no_heartbeat` mechanism as the model (not a byte-for-
    // byte port -- this project's own periodic-sweep design rather than a per-NF timer object).
    // Interval/margin are this lab's own reasonable, disclosed choice -- open5GS's own specific
    // numeric margin isn't published/known, not claimed to match it. Only NFs that themselves
    // supplied heartBeatTimer are ever swept (see NfRegistry::sweep_expired's own comment).
    //
    // ADR-0787: the interval is configuration (`heartbeat_sweep_interval_seconds`, default 5 s, the
    // value it always had), and the sweeper is a std::jthread that main() stops and joins when it
    // returns, so it is never inside OpenSSL (a notification) when the exit handlers clean OpenSSL
    // up (the race ADR-0757 found in the UDR). The wait ends at once on the stop request. A sweep
    // that is running finishes the NF whose NF_DEREGISTERED notifications are being sent, then
    // stops; the NFs after it in that sweep are deregistered without a notification, as they would
    // have been when the detached thread was cut off at exit.
    const std::chrono::seconds heartbeat_sweep_interval{std::max<std::int64_t>(
        nf_config::optional<std::int64_t>(
            config, "heartbeat_sweep_interval_seconds", "NRF_HEARTBEAT_SWEEP_INTERVAL_SECONDS")
            .value_or(5),
        1)};
    constexpr std::chrono::seconds kHeartbeatExpiryMargin{5};
    std::jthread heartbeat_sweeper([nf_registry,
                                    notify,
                                    heartbeat_sweep_interval,
                                    kHeartbeatExpiryMargin](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, heartbeat_sweep_interval)) {
            for (const auto& [id, profile] : nf_registry->sweep_expired(kHeartbeatExpiryMargin)) {
                if (stop.stop_requested()) {
                    return;
                }
                spdlog::warn("nrf: NF instance {} missed its heartBeatTimer -- deregistering", id);
                notify(id, std::make_optional<json>(profile), std::nullopt);
            }
        }
    });

    boost::asio::io_context ioc;
    // 0.0.0.0, not 127.0.0.1: found via actual Docker verification, not assumed -- a
    // loopback-only bind is unreachable from outside the container even with `docker run -p`,
    // since Docker's port mapping targets the container's external interface, not its loopback.
    // See docs/DECISIONS.md ADR-0014. Still reachable at 127.0.0.1 for anything running on the
    // same host/network namespace (hello-nf's local dev usage is unaffected).
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for the NRF (aud) and its service (scopes
    // nnrf-nfm, nnrf-disc) unless `oauth2_required` is false. Exempt (below): the token endpoints
    // and bootstrapping (no security scheme in their YAMLs) and NFRegister.
    const bool oauth2_required =
        nf_config::optional<bool>(config, "oauth2_required", "NRF_OAUTH2_REQUIRED").value_or(true);
    const auto nrf_authorizer = std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = oauth2_required,
            .nf_type = kNfType,
            .nf_instance_id = nrf_instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId));
    server.set_authorizer(nrf_authorizer);

    // P15 / P4.12 (ADR-0280): optional TPS ceiling from this NF's own config (`max_tps`,
    // `tps_burst`), overridable per deployment via SBI_MAX_TPS. Absent means unlimited, so this
    // changes nothing until an operator opts in.
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
        spdlog::info("TPS ceiling active: {} req/s sustained, burst {}",
                     tps_limit.sustained_tps,
                     tps_limit.burst > 0.0 ? tps_limit.burst : tps_limit.sustained_tps);
    }

    // Nnrf_Bootstrapping (TS29510_Nnrf_Bootstrapping.yaml v1.3.0) -- gap-closure per ADR-0193/
    // ADR-0194 (docs/CAPABILITY_GAP_ANALYSIS.md's ADR-0193 audit section). Real path exactly as
    // the vendored YAML declares it: `servers: url: '{nrfApiRoot}'` has no service-name/version
    // prefix (unlike NFManagement's `{apiRoot}/nnrf-nfm/v1`), and `paths:` declares bare
    // `/bootstrapping` -- Bootstrapping is meant to be reachable before an NF knows anything about
    // this NRF's other service paths, so no prefix is invented here.
    server.add_route(
        "GET",
        "/bootstrapping",
        [oauth2_required](const sbi_core::http2::Request& /*req*/) {
            sbi_gen::BootstrappingInfo info;
            info.status =
                sbi_gen::Status_Nnrf_Bootstrapping{sbi_gen::Status_Nnrf_Bootstrapping::OPERATIVE};
            info.nrfInstanceId = std::string(kNrfInstanceId);
            // "whether the NRF requires Oauth2-based authorization for accessing its services"
            // (TS29510_Nnrf_Bootstrapping.yaml): nnrf-nfm and nnrf-disc follow `oauth2_required`
            // (the sbi-core Authorizer, ADR-0499); the token endpoint itself takes no token.
            info.oauth2Required = json{
                {"nnrf-nfm", oauth2_required},
                {"nnrf-disc", oauth2_required},
                {"nnrf-oauth2", false},
            };
            // Real, disclosed gap: TS 29.510 clause 6.4.6.3.3 (the real link-relation vocabulary
            // for this required map) is stage-3 prose this project's vendored material doesn't
            // include -- only the OpenAPI schema, which places no enum on the map's own keys.
            // "self" is the one universally-defensible HAL relation (RFC 8288), used to satisfy
            // the schema's real `minProperties: 1` structural requirement -- not a claim to the
            // full real TS 29.510 relation set.
            info._links = json{
                {"self", json{{"href", "/bootstrapping"}}},
            };
            // nrfFeatures/nrfSetId deliberately omitted: both optional per the YAML, and no real
            // supported-features bitmask tracking or NRF Set concept exists in this project --
            // populating either would be fabricated data, not a real simplification.

            const json body = info;
            const std::string body_str = body.dump();
            sbi_core::http2::Response resp;
            resp.status = 200;
            // Real spec content type -- application/3gppHal+json, not application/json.
            resp.headers.emplace("content-type", "application/3gppHal+json");
            resp.headers.emplace("cache-control", "max-age=60");
            // Real, disclosed: the YAML declares an `If-None-Match` request parameter but never
            // declares a 304 response for this operation, so no conditional-request short-circuit
            // is implemented here -- a real content-derived ETag is still emitted so a client's
            // own cache stays correct on its next request.
            resp.headers.emplace("etag",
                                 "\"" + std::to_string(std::hash<std::string>{}(body_str)) + "\"");
            resp.body = body_str;
            return resp;
        },
        // ADR-0499: TS29510_Nnrf_Bootstrapping.yaml declares no security scheme.
        sbi_core::http2::RouteAuth::None);

    server.add_route(
        "POST",
        "/oauth2/token",
        [&, nf_registry, token_authorization](const sbi_core::http2::Request& req) {
            auto fields = parse_form_urlencoded(req.body);
            const std::map<std::string, std::string> form(fields.begin(), fields.end());
            const auto decision =
                token_authorization
                    ? nrf::authorize_token_request(
                          form,
                          nrf::TokenRequester{.cert_cn = req.peer_cert_cn,
                                              .cert_dns_names = req.peer_cert_dns_names},
                          [&](const std::string& id) { return nf_registry->get(id); },
                          [&](const std::string& t) { return nf_registry->search_by_type(t); })
                    : nrf::check_token_request_form(form);
            if (!decision.error.empty()) {
                spdlog::warn(
                    "nrf: access token refused ({}): {}", decision.error, decision.description);
                return no_store(
                    sbi_core::http2::Response::json(400, nrf::access_token_err(decision).dump()));
            }
            tokens_counter->Add(1);
            return no_store(token_response(form, form.at("scope"), json::object()));
        },
        // ADR-0499: TS29510_Nnrf_AccessToken.yaml declares no security scheme: this is where tokens
        // come from.
        sbi_core::http2::RouteAuth::None);

    // Gap-closure: RetrieveKeyRequest (TS29510_Nnrf_AccessToken.yaml). Real, disclosed: NRF only
    // knows its own real signing key -- an `issuer` other than this NRF's own instance id gets an
    // honest 404, not a fabricated key. `rawPubKey` is the real base64 SubjectPublicKeyInfo body
    // of `certs/nrf-jwt/public.pem` (the exact same key every NF's own sbi_core::jwt::Verifier
    // already loads to validate NRF-issued tokens), extracted by stripping the real PEM
    // "-----BEGIN/END PUBLIC KEY-----" delimiter lines -- not re-derived or fabricated key
    // material.
    server.add_route(
        "POST",
        "/oauth2/retrieve-key",
        [&certs_dir, nrf_instance_id](const sbi_core::http2::Request& req) {
            json body;
            try {
                body = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return problem_response(400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            if (!body.contains("issuer") || !body.contains("headerParameters")) {
                // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0613): invalidParams names each absent
                // required RetrieveKeyReq member (TS29510_Nnrf_AccessToken.yaml), not a present
                // one.
                return problem_response(400,
                                        "Missing mandatory IE",
                                        "RetrieveKeyReq requires issuer and headerParameters",
                                        "MANDATORY_IE_MISSING",
                                        missing_body_members(body, {"issuer", "headerParameters"}));
            }
            const auto requested_issuer = body.at("issuer").get<std::string>();
            if (requested_issuer != nrf_instance_id) {
                // TS 29.510 table 6.3.4.3.2-2 and 6.3.6.3-1.
                return problem_response(404,
                                        "Not Found",
                                        "No key known for issuer " + requested_issuer,
                                        "UNKNOWN_ISSUER");
            }
            std::ifstream key_file(certs_dir + "/nrf-jwt/public.pem");
            std::string raw_pub_key;
            std::string line;
            while (std::getline(key_file, line)) {
                if (line.find("-----") == std::string::npos) {
                    raw_pub_key += line;
                }
            }
            json resp{{"rawPubKey", raw_pub_key}};
            return sbi_core::http2::Response::json(200, resp.dump());
        },
        // ADR-0499: TS29510_Nnrf_AccessToken.yaml declares no security scheme.
        sbi_core::http2::RouteAuth::None);

    server.add_route(
        "PUT",
        "/nnrf-nfm/v1/nf-instances/{nfInstanceID}",
        [&verifier,
         nrf_authorizer,
         nf_registry,
         &notify,
         &registrations_counter,
         &nfs_reg_req_counter,
         &nfs_reg_succ_counter,
         &nfs_reg_fail_encode_counter](const sbi_core::http2::Request& req) {
            if (auto auth = check_bearer(req, verifier); auth.has_value() && !auth->valid) {
                return sbi_core::http2::invalid_token_response(req, auth->error);
            }
            // TS 28.552 5.10.1.1(c): counted on RECEIPT of the NFRegister request. An
            // unauthenticated caller is not an NFRegister request from an NF, so 401 is counted as
            // neither a request nor a failure -- the same reading ADR-0262 applies in SMF.
            const auto path_id = req.path_params.at("nfInstanceID");
            // ADR-0499: the route is open for NFRegister; replacing a registered profile (NFUpdate)
            // needs the same token as any other NFManagement operation.
            if (nf_registry->get(path_id).has_value()) {
                if (auto deny = nrf_authorizer->check(req)) {
                    return *deny;
                }
            }
            nfs_reg_req_counter->Add(1);
            json profile;
            try {
                profile = json::parse(req.body);
            } catch (const json::parse_error& e) {
                nfs_reg_fail_encode_counter->Add(1);
                return problem_response(400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            for (const char* required : {"nfInstanceId", "nfType", "nfStatus"}) {
                if (!profile.contains(required)) {
                    nfs_reg_fail_encode_counter->Add(1);
                    // NOTE 1 (ADR-0613): the detail names the first absent member; invalidParams
                    // names every absent one of NFProfile's three required members.
                    return problem_response(
                        400,
                        "Missing mandatory IE",
                        std::string("NFProfile missing '") + required + "'",
                        "MANDATORY_IE_MISSING",
                        missing_body_members(profile, {"nfInstanceId", "nfType", "nfStatus"}));
                }
            }
            if (auto err = validate_nf_profile(profile); err.has_value()) {
                nfs_reg_fail_encode_counter->Add(1);
                return problem_response(400, "Invalid NFProfile", *err, "UNSPECIFIED_MSG_FAILURE");
            }
            const auto replaced = nf_registry->put(path_id, profile);
            const bool is_new = !replaced.has_value();
            spdlog::info("nrf: {} NF instance {} (type={}, status={})",
                         is_new ? "registered new" : "replaced",
                         path_id,
                         profile.value("nfType", "?"),
                         profile.value("nfStatus", "?"));
            registrations_counter->Add(1);
            // 5.10.1.2(c): on transmission of a response indicating SUCCESS. Both 201 (new) and
            // 200 (profile replaced) are successful registrations.
            nfs_reg_succ_counter->Add(1);
            notify(path_id, replaced, std::make_optional<json>(profile));

            sbi_core::http2::Response resp;
            resp.status = is_new ? 201 : 200;
            resp.headers.emplace("content-type", "application/json");
            if (is_new) {
                resp.headers.emplace("location", "/nnrf-nfm/v1/nf-instances/" + path_id);
            }
            resp.headers.emplace("etag", nrf::profile_etag(profile)); // ADR-0574
            resp.body = profile.dump();
            return resp;
        },
        // ADR-0499: NFRegister: registration is the pre-requisite of a token
        // (TS 33.501 13.4.1.1.2); an NFUpdate of an existing instance is checked in the handler.
        sbi_core::http2::RouteAuth::None);

    server.add_route("GET",
                     "/nnrf-nfm/v1/nf-instances/{nfInstanceID}",
                     [nf_registry](const sbi_core::http2::Request& req) {
                         const auto path_id = req.path_params.at("nfInstanceID");
                         auto profile = nf_registry->get(path_id);
                         if (!profile.has_value()) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No NF instance with id " + path_id,
                                                     std::nullopt);
                         }
                         auto resp = sbi_core::http2::Response::json(200, profile->dump());
                         resp.headers.emplace("etag", nrf::profile_etag(*profile)); // ADR-0574
                         return resp;
                     });

    server.add_route(
        "GET", "/nnrf-nfm/v1/nf-instances", [nf_registry](const sbi_core::http2::Request& req) {
            json arr = json::array();
            for (const auto& profile : nf_registry->list_all()) {
                arr.push_back(profile);
            }
            return sbi_core::http2::Response::json(200, arr.dump());
        });

    // NFUpdate partial update and heart-beat (TS 29.510 5.2.2.3.1B, 5.2.2.3.2; ADR-0574). The
    // If-Match check, the patch, the profile validation and the store run under one registry lock.
    server.add_route(
        "PATCH",
        "/nnrf-nfm/v1/nf-instances/{nfInstanceID}",
        [nf_registry, &notify, &heartbeats_counter](const sbi_core::http2::Request& req) {
            const auto path_id = req.path_params.at("nfInstanceID");
            auto ops = sbi_core::http2::parse_json_patch_body(req); // 415 / 400
            if (!ops) {
                return ops.error();
            }
            std::optional<std::string> if_match;
            if (auto it = req.headers.find("if-match"); it != req.headers.end()) {
                if_match = it->second;
            }
            json before;
            auto outcome = nf_registry->update(path_id, [&](const json& current) {
                before = current;
                return nrf::patch_nf_profile(current, *ops, path_id, if_match, validate_nf_profile);
            });
            if (!outcome.has_value()) {
                // 5.2.2.3.1B / 5.2.2.3.2 step 2b; TS 29.510 table 6.1.7.3-1 defines no cause.
                return problem_response(
                    404, "Not Found", "No NF instance with id " + path_id, std::nullopt);
            }
            if (!*outcome) {
                return outcome->error();
            }
            heartbeats_counter->Add(1);
            const json& after = **outcome;
            if (after != before) {
                spdlog::info("nrf: NF profile of {} updated", path_id);
                notify(path_id, std::make_optional<json>(before), std::make_optional<json>(after));
            }
            // Step 2a: "204 No Content" should be returned, for an update and a heart-beat alike.
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // NFDeregister (TS 29.510 5.2.2.4.2): 404 for an instance that is not registered (ADR-0574).
    server.add_route(
        "DELETE",
        "/nnrf-nfm/v1/nf-instances/{nfInstanceID}",
        [nf_registry, &notify, &deregistrations_counter](const sbi_core::http2::Request& req) {
            const auto path_id = req.path_params.at("nfInstanceID");
            const auto removed = nf_registry->remove(path_id);
            if (!removed) {
                spdlog::info("nrf: deregister {}: not registered", path_id);
                return problem_response(
                    404, "Not Found", "No NF instance with id " + path_id, std::nullopt);
            }
            spdlog::info("nrf: deregistered {}", path_id);
            deregistrations_counter->Add(1);
            notify(path_id, removed, std::nullopt);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // NFDiscovery.yaml's SearchNFInstances -- distinct base path (/nnrf-disc/v1) from the
    // NFManagement routes above (/nnrf-nfm/v1), both served by this same NRF process.
    server.add_route(
        "GET",
        "/nnrf-disc/v1/nf-instances",
        [&verifier,
         nf_registry,
         stored_searches,
         &nfs_disc_req_counter,
         &nfs_disc_succ_counter,
         &nfs_disc_fail_unauth_counter,
         &nfs_disc_fail_input_counter](const sbi_core::http2::Request& req) {
            // TS 28.552 5.10.3.1(c): counted on receipt of the NFDiscover request. Unlike
            // registration, discovery HAS a defined unauthorized-failure measurement
            // (5.10.3.3 NFS.DiscFailUnauth), so a rejected token is counted here as both a
            // request and an unauthorized failure rather than dropped.
            nfs_disc_req_counter->Add(1);
            if (auto auth = check_bearer(req, verifier); auth.has_value() && !auth->valid) {
                nfs_disc_fail_unauth_counter->Add(1);
                return sbi_core::http2::invalid_token_response(req, auth->error);
            }
            // Query string parsing: http2::Request doesn't split query params out (Phase 0's
            // router never needed to), so parse target-nf-type directly out of req.path here.
            const auto qpos = req.path.find('?');
            std::string target_type;
            if (qpos != std::string::npos) {
                auto qs = parse_form_urlencoded(req.path.substr(qpos + 1));
                if (auto it = qs.find("target-nf-type"); it != qs.end()) {
                    target_type = it->second;
                }
            }
            if (target_type.empty()) {
                nfs_disc_fail_input_counter->Add(1);
                // NOTE 1 (ADR-0613). Also reached when target-nf-type is present with an empty
                // value; the parameter named is the same either way.
                return problem_response(400,
                                        "Missing mandatory query parameter",
                                        "target-nf-type is required",
                                        "MANDATORY_QUERY_PARAM_MISSING",
                                        {sbi_core::invalid_query_param("target-nf-type")});
            }
            // TS 33.501 13.3.1.3 / TS 29.510 6.2.3.2.3.1: requester info for the allowed* checks
            // (ADR-0477). requester-plmn-list / requester-snssais are JSON-encoded arrays.
            nrf::DiscoveryRequester requester;
            if (qpos != std::string::npos) {
                auto qs = parse_form_urlencoded(req.path.substr(qpos + 1));
                if (auto it = qs.find("requester-nf-type"); it != qs.end()) {
                    requester.nf_type = it->second;
                }
                if (auto it = qs.find("requester-nf-instance-fqdn"); it != qs.end()) {
                    requester.fqdn = it->second;
                }
                for (const auto& [name, dst] :
                     {std::pair<const char*, json*>{"requester-plmn-list", &requester.plmns},
                      std::pair<const char*, json*>{"requester-snssais", &requester.snssais}}) {
                    if (auto it = qs.find(name); it != qs.end()) {
                        *dst = json::parse(it->second, nullptr, false);
                        if (!dst->is_array()) {
                            nfs_disc_fail_input_counter->Add(1);
                            // NOTE 1 (ADR-0613): the query parameter that is not a JSON array.
                            return problem_response(
                                400,
                                "Invalid query parameter",
                                std::string(name) + " must be a JSON array",
                                "MANDATORY_IE_INCORRECT",
                                {sbi_core::invalid_query_param(name, "not a JSON array")});
                        }
                    }
                }
            }
            // ADR-0797: aiot-area-ids (TS 29.510 table 6.2.3.2.3.1-1, Query-AIoT), a JSON array of
            // AiotAreaId per TS 29.501 5.3.13; an instance matches only if it serves ALL of them.
            std::optional<json> aiot_area_ids;
            if (qpos != std::string::npos) {
                auto qs = parse_form_urlencoded(req.path.substr(qpos + 1));
                if (auto it = qs.find("aiot-area-ids"); it != qs.end()) {
                    std::string why;
                    aiot_area_ids = nrf::parse_aiot_area_ids(it->second, why);
                    if (!aiot_area_ids.has_value()) {
                        nfs_disc_fail_input_counter->Add(1);
                        // NOTE 1 (ADR-0613): the query parameter that is malformed.
                        return problem_response(
                            400,
                            "Invalid query parameter",
                            "aiot-area-ids: " + why,
                            "MANDATORY_IE_INCORRECT",
                            {sbi_core::invalid_query_param("aiot-area-ids", why)});
                    }
                }
            }
            // ADR-0869: what the NF must serve.
            nrf::ServedQuery served;
            std::string wanted_instance; // ADR-0907: target-nf-instance-id
            if (qpos != std::string::npos) {
                const auto qs = parse_form_urlencoded(req.path.substr(qpos + 1));
                if (const auto it = qs.find("dnn"); it != qs.end()) {
                    served.dnn = it->second;
                }
                if (const auto it = qs.find("target-nf-instance-id"); it != qs.end()) {
                    wanted_instance = it->second;
                }
                if (const auto it = qs.find("amf-region-id"); it != qs.end()) { // ADR-0933
                    served.amf_region_id = it->second;
                }
                if (const auto it = qs.find("amf-set-id"); it != qs.end()) {
                    served.amf_set_id = it->second;
                }
                const auto wrong_pcf_parameter = [&](const char* name, const char* why) {
                    nfs_disc_fail_input_counter->Add(1);
                    return problem_response(400,
                                            "Invalid query parameter",
                                            std::string(name) + " is " + why,
                                            "OPTIONAL_QUERY_PARAM_INCORRECT",
                                            {sbi_core::invalid_query_param(name, why)});
                };
                for (const auto& [name, key] : nrf::kPcfSupport) { // ADR-0977
                    if (const auto it = qs.find(name); it != qs.end()) {
                        if (it->second != "true" && it->second != "false") {
                            return wrong_pcf_parameter(name, "not true or false");
                        }
                        served.pcf_info[key] = it->second == "true";
                    }
                }
                for (const auto& [name, key] : nrf::kPcfCapabilities) {
                    if (const auto it = qs.find(name); it != qs.end()) {
                        auto wanted = json::parse(it->second, nullptr, false);
                        if (!wanted.is_object()) {
                            return wrong_pcf_parameter(name, "not a JSON object");
                        }
                        served.pcf_info[key] = std::move(wanted);
                    }
                }
                for (const auto& [name, dst, array] :
                     {std::tuple<const char*, json*, bool>{"snssais", &served.snssais, true},
                      std::tuple<const char*, json*, bool>{"tai", &served.tai, false},
                      std::tuple<const char*, json*, bool>{"guami", &served.guami, false}}) {
                    if (const auto it = qs.find(name); it != qs.end()) {
                        *dst = json::parse(it->second, nullptr, false);
                        if (array ? !dst->is_array() || dst->empty() : !dst->is_object()) {
                            nfs_disc_fail_input_counter->Add(1);
                            return problem_response(
                                400,
                                "Invalid query parameter",
                                std::string(name) + " is not of its JSON type",
                                "OPTIONAL_QUERY_PARAM_INCORRECT",
                                {sbi_core::invalid_query_param(name, "not of its JSON type")});
                        }
                    }
                }
            }
            json instances = json::array();
            for (const auto& profile : nf_registry->search_by_type(target_type)) {
                if (!wanted_instance.empty() &&
                    profile.value("nfInstanceId", "") != wanted_instance) {
                    continue;
                }
                if (aiot_area_ids.has_value() &&
                    !nrf::profile_serves_aiot_areas(profile, *aiot_area_ids)) {
                    continue;
                }
                if (!nrf::profile_discoverable_by(profile, requester)) {
                    continue;
                }
                if (auto shown = nrf::profile_serving(profile, served)) {
                    instances.push_back(std::move(*shown));
                }
            }
            // Gap-closure: real searchId, cached so a later RetrieveStoredSearch/
            // RetrieveCompleteSearch (below) can re-fetch this same result.
            const auto search_id = stored_searches->put(instances);
            json result{
                {"validityPeriod", nrf::kSearchValidity.count()},
                {"nfInstances", instances},
                {"searchId", search_id},
            };
            nfs_disc_succ_counter->Add(1);
            return sbi_core::http2::Response::json(200, result.dump());
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md's Tier-B NRF audit): RetrieveStoredSearch /
    // RetrieveCompleteSearch. Real, disclosed: this NRF has no partial-vs-complete-profile
    // filtering, so both real operations return the same real nfInstances SearchNFInstances
    // already cached for this searchId -- not a fabricated distinction.
    server.add_route("GET",
                     "/nnrf-disc/v1/searches/{searchId}",
                     [stored_searches](const sbi_core::http2::Request& req) {
                         const auto search_id = req.path_params.at("searchId");
                         auto instances = stored_searches->get(search_id);
                         if (!instances.has_value()) {
                             return problem_response(
                                 404, "Not Found", "No stored search " + search_id, std::nullopt);
                         }
                         json result{{"nfInstances", *instances}};
                         return sbi_core::http2::Response::json(200, result.dump());
                     });

    server.add_route("GET",
                     "/nnrf-disc/v1/searches/{searchId}/complete",
                     [stored_searches](const sbi_core::http2::Request& req) {
                         const auto search_id = req.path_params.at("searchId");
                         auto instances = stored_searches->get(search_id);
                         if (!instances.has_value()) {
                             return problem_response(
                                 404, "Not Found", "No stored search " + search_id, std::nullopt);
                         }
                         json result{{"nfInstances", *instances}};
                         return sbi_core::http2::Response::json(200, result.dump());
                     });

    // Gap-closure: OptionsNFInstances (TS29510_Nnrf_NFManagement.yaml). Real capability-discovery
    // response, same real pattern already established for NSSF's own OPTIONS route (ADR-0183):
    // no `supportedFeatures` bitmask is implemented for NRF, so an honest 200 with just the real
    // `Accept-Encoding` header (no body) is returned rather than fabricating a features list.
    server.add_route(
        "OPTIONS", "/nnrf-nfm/v1/nf-instances", [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("accept-encoding", "identity");
            return resp;
        });

    server.add_route(
        "POST",
        "/nnrf-nfm/v1/subscriptions",
        [sub_registry, nf_registry](const sbi_core::http2::Request& req) {
            json sub_data;
            try {
                sub_data = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return problem_response(400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            if (!sub_data.contains("nfStatusNotificationUri")) {
                // NOTE 1 (ADR-0613): SubscriptionData's one required member.
                return problem_response(
                    400,
                    "Missing mandatory IE",
                    "SubscriptionData requires nfStatusNotificationUri",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_body_ie(json::json_pointer("/nfStatusNotificationUri"))});
            }
            if (const auto problem = nrf::subscription_problem(sub_data)) {
                return problem_response(
                    problem->status,
                    problem->status == 501 ? "Not Implemented" : "Invalid SubscriptionData",
                    problem->detail,
                    problem->status == 501 ? std::nullopt
                                           : std::optional<std::string>("OPTIONAL_IE_INCORRECT"),
                    {sbi_core::invalid_body_ie(json::json_pointer(problem->pointer))});
            }
            // TS 29.510 6.1.6.2.16 NOTE 2: the requester is checked against the profiles' allowed*
            // attributes. A registered NF that names itself without its type (the DCCF) has one.
            if (!sub_data.contains("reqNfType") && sub_data.contains("reqNfInstanceId") &&
                sub_data.at("reqNfInstanceId").is_string()) {
                if (const auto own =
                        nf_registry->get(sub_data.at("reqNfInstanceId").get<std::string>())) {
                    sub_data["reqNfType"] = own->value("nfType", "");
                }
            }
            auto created = sub_registry->create(sub_data, "https://" + req.authority);
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 "/nnrf-nfm/v1/subscriptions/" +
                                     created.at("subscriptionId").get<std::string>());
            resp.body = created.dump();
            return resp;
        });

    // UpdateSubscription (TS 29.510 5.2.2.5.6): a JSON Patch that replaces validityTime only. The
    // suggested value is accepted as sent, so step 2a's 204 applies (ADR-0574).
    server.add_route("PATCH",
                     "/nnrf-nfm/v1/subscriptions/{subscriptionID}",
                     [sub_registry](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subscriptionID");
                         auto ops = sbi_core::http2::parse_json_patch_body(req); // 415 / 400
                         if (!ops) {
                             return ops.error();
                         }
                         auto validity_time = nrf::subscription_validity_time(*ops);
                         if (!validity_time) {
                             return validity_time.error();
                         }
                         if (!sub_registry->set_validity_time(sub_id, *validity_time)) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No subscription with id " + sub_id,
                                                     "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // NFStatusUnSubscribe, RemoveSubscription in the YAML (TS 29.510 5.2.2.7.2): 404
    // SUBSCRIPTION_NOT_FOUND for an unknown id (ADR-0574).
    server.add_route("DELETE",
                     "/nnrf-nfm/v1/subscriptions/{subscriptionID}",
                     [sub_registry](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subscriptionID");
                         if (!sub_registry->remove(sub_id)) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No subscription with id " + sub_id,
                                                     "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.set_interceptor([&other_networks](const auto& req, const auto& route, const auto& next) {
        return other_networks.handle(req, route, next);
    });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("nrf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("nrf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
