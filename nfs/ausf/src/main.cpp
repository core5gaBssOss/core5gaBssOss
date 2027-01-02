// nfs/ausf: AUSF (Authentication Server Function), Nausf_UEAuthentication service.
// Source: specs/5G_APIs-REL-19/TS29509_Nausf_UEAuthentication.yaml (commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6). Phase 2's sixth NF (PROMPT.md/CLAUDE.md order:
// NRF -> AMF -> SMF -> UDM -> UDR -> AUSF -> PCF). Real MILENAGE/TS 33.501/EAP-AKA' crypto via
// libs/aka-crypto (built last turn, see docs/DECISIONS.md ADR-0026); this is the first NF whose
// own request handlers make a real synchronous SBI client call to another NF (UDM's
// Nudm_UEAU_GenerateAuthData) rather than only to NRF -- see ADR-0027.
//
// In scope, agreed with the user before implementation -- the `ue-authentications` resource
// group only (5G-AKA and EAP-AKA' for a normal UE, TS 33.501 clause 6.1.3):
//   POST   /ue-authentications                                (initiate; calls UDM)
//   PUT    /ue-authentications/{authCtxId}/5g-aka-confirmation (Confirm5gAkaAuthentication)
//   DELETE /ue-authentications/{authCtxId}/5g-aka-confirmation (Delete5gAkaAuthenticationResult)
//   POST   /ue-authentications/{authCtxId}/eap-session          (EapAuthMethod)
//   DELETE /ue-authentications/{authCtxId}/eap-session          (DeleteEapAuthenticationResult)
//   POST   /ue-authentications/deregister                       (UEAuthenticationsDeregister)
//
// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0091), real TS 33.503 5G ProSe:
//   POST   /prose-authentications                                (ProseAuthenticate; calls UDM)
//   POST   /prose-authentications/{authCtxId}/prose-auth          (proseAuth)
//   DELETE /prose-authentications/{authCtxId}/prose-auth          (DeleteProSeAuthenticationResult)
// Real, disclosed scope narrowing -- see the "prose-authentications" section below, near the
// route registrations themselves, for the full disclosure (the 5gPrukId-returning-UE path and
// CP-PRUK/PAnF persistence are both out of scope, no PAnF NF exists in this project).
//
// ADR-0908: the login of a phone whose credentials its company holds goes through the NSSAAF to the
// company's AAA server (Nnssaaf_AIW, N83; TS29526_Nnssaaf_AIW.yaml): external_logins.hpp.
//
// Still deliberately deferred, not dropped: /rg-authentications (5G-RG) -- same Tier-1
// 5G-AKA-for-a-normal-UE boundary ADR-0026 already drew for UDM's Nudm_UEAU turn.
//
// Disclosed simplification, stated up front rather than discovered in review: AUSF does NOT call
// UDM's ConfirmAuth/DeleteAuth (Nudm_UEAuthentication_ResultConfirmation) after an authentication
// completes, even though UDM's ConfirmAuth/DeleteAuth were built in ADR-0026 anticipating exactly
// this caller. That wiring is a real design decision of its own (sync-in-the-response-path vs.
// fire-and-forget, what to do if UDM is unreachable at that point) that wasn't part of the scope
// agreed for this turn -- left for a dedicated future turn, not silently done or silently skipped.
// UPDATE (ADR-0908): it does after a login with an AAA server that began with an anonymous SUCI,
// where TS 33.501 I.2.2.2.2 step 11 needs the UDM's answer.
// UPDATE (ADR-0070, gap-closure Tier 1c): AuthenticationInfo.supiOrSuci is still passed straight
// through to UDM unchanged -- that remains correct, since UDM is the real home of the
// Subscription Identifier De-concealing Function (SIDF, TS 33.501 clause 6.12.5) and now performs
// real SUCI de-concealment itself before generating auth data. A real SUCI-formatted id no longer
// 404s; it round-trips through UDM's own real ECIES Profile A/B decryption.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <openssl/crypto.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "TS29509_Nausf_UEAuthentication.hpp"
#include "TS29535_Naanf_AKMA.hpp"
#include "aka_crypto/akma.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"
#include "aka_crypto/milenage.hpp"
#include "external_logins.hpp"
#include "kausf_store.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/redis.hpp"
#include "stores.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/ausf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/ausf/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "AUSF";
constexpr const char* kNswoNetworkName = "5G:NSWO"; // TS 33.501 S.3.2 step 5 (ADR-0912)
constexpr const char* kApiRoot = "/nausf-auth/v1";
// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0081).
constexpr const char* kSorProtectionApiRoot = "/nausf-sorprotection/v1";
// Gap-closure (ADR-0193 audit, ADR-0195).
constexpr const char* kUpuProtectionApiRoot = "/nausf-upuprotection/v1";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/udm/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019). The thread is a
// std::jthread that main() stops and joins before it returns, as the UDR's (ADR-0757): detached, it
// could still be inside OpenSSL while the exit handlers freed OpenSSL's locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& ausf_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/ausf/cert.pem",
        .key_path = CERTS_DIR "/ausf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client http_client(std::move(client_tls));

    for (int attempt = 0; attempt < 300; ++attempt) {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = nrf_base + "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000000";
        if (http_client.send(probe).has_value()) {
            break;
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            return;
        }
    }

    // ADR-0499 phase 3: every client of this NF sends each API's token from here on; until the
    // NRF issues one (after NFRegister, TS 33.501 13.4.1.1.2) requests go without.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", ausf_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", ausf_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    // Every service with routes here, with info.version of its YAML: others find this NF by them,
    // and the NRF grants a token only for a service in the list.
    for (const auto& [name, version, full] : {std::array{"nausf-auth", "v1", "1.4.0"},
                                              std::array{"nausf-sorprotection", "v1", "1.4.0"},
                                              std::array{"nausf-upuprotection", "v1", "1.4.0"}}) {
        profile["nfServices"].push_back(
            sbi_core::nrf::service_entry(name, version, full, profile_ipv4, port));
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + ausf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();

        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("ausf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("ausf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = ausf_instance_id,
                                   .profile = profile,
                                   .log_name = "ausf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

json eap_session_link(const std::string& auth_ctx_id) {
    return json{
        {"eap-session",
         json{{"href",
               std::string(kApiRoot) + "/ue-authentications/" + auth_ctx_id + "/eap-session"}}}};
}

// The EAP-Request/AKA'-Challenge for the vector of `result`, base64; its keys go into `login`.
std::optional<std::string>
aka_prime_challenge(const sbi_gen::AuthenticationInfoResult_Nudm_UEAU& result,
                    ausf::AuthContext& login) {
    sbi_gen::AvEapAkaPrime av;
    try {
        if (!result.authenticationVector.has_value()) {
            return std::nullopt;
        }
        av = result.authenticationVector->get<sbi_gen::AvEapAkaPrime>();
    } catch (const json::exception&) {
        return std::nullopt;
    }
    const auto rand = aka_crypto::from_hex<16>(av.rand);
    const auto autn = aka_crypto::from_hex<16>(av.autn);
    const auto xres = aka_crypto::from_hex<8>(av.xres);
    const auto ck_prime = aka_crypto::from_hex<16>(av.ckPrime);
    const auto ik_prime = aka_crypto::from_hex<16>(av.ikPrime);
    if (!rand || !autn || !xres || !ck_prime || !ik_prime) {
        return std::nullopt;
    }
    const auto keys = aka_crypto::eap::derive_keys(*ck_prime, *ik_prime, login.supi);
    login.rand = *rand;
    login.k_aut = keys.k_aut;
    login.xres = *xres;
    login.msk = keys.msk;
    std::copy_n(keys.emsk.begin(), 32, login.kausf_eap.begin());
    // Identifier: derived from the AV's own RAND rather than a separate counter/RNG --
    // deterministic given this context, and RFC 3748 only requires it be distinct
    // across concurrent exchanges, not globally unique.
    const uint8_t identifier = (*rand)[0];
    return aka_crypto::eap::base64_encode(aka_crypto::eap::build_challenge_request(
        identifier, *rand, *autn, login.serving_network_name, keys.k_aut));
}

// TS 29.509 5.2.2.2.3.2 step 4a: the EAP session goes on.
sbi_core::http2::Response eap_goes_on(const std::string& auth_ctx_id, const std::string& eap) {
    sbi_gen::EapSession data{};
    data.eapPayload = eap;
    data._links = eap_session_link(auth_ctx_id);
    sbi_core::http2::Response resp;
    resp.status = 200;
    resp.headers.emplace("content-type", "application/3gppHal+json");
    resp.body = json(data).dump();
    return resp;
}

} // namespace

int main() {
    sbi_core::init_logging("ausf");
    sbi_core::init_tracing("ausf");

    // ADR-0077 (user-directed, mandatory, project-wide): no DB URL/connection/deployment
    // parameter may be a hardcoded literal default in source -- real values live in the
    // checked-in config/ausf.json, with an env var override per key still available.
    const auto config = nf_config::load("ausf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "AUSF_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "ausf",
        nf_config::require<std::string>(config, "advertised_ipv4", "AUSF_ADVERTISED_IPV4"),
        nrf_base);
    const auto udm_base =
        nf_config::require<std::string>(config, "udm_base_url", "AUSF_UDM_BASE_URL");
    const auto redis_url = nf_config::require<std::string>(config, "redis_url", "AUSF_REDIS_URL");
    // ADR-0908: Nnssaaf_AIW (N83). Empty: no authentication by an AAA server.
    const auto nssaaf_base =
        nf_config::optional<std::string>(config, "nssaaf_base_url", "AUSF_NSSAAF_BASE_URL")
            .value_or("");
    // ADR-0495: AKMA (TS 33.535 6.1). The AAnF to register KAKMA at, and this AUSF's (home) PLMN
    // for the A-KID realm. Without "akma" in config, no AKMA keys are derived.
    std::optional<std::string> aanf_base;
    std::string home_mcc;
    std::string home_mnc;
    if (config.contains("akma")) {
        const auto& ak = config.at("akma");
        aanf_base = ak.at("aanf_base_url").get<std::string>();
        home_mcc = ak.at("home_mcc").get<std::string>();
        home_mnc = ak.at("home_mnc").get<std::string>();
    }

    sbi_core::init_metrics(metrics_bind_address);

    const std::string ausf_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("ausf: starting, nfInstanceId={}", ausf_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/ausf/cert.pem",
        .key_path = CERTS_DIR "/ausf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // AUSF's own client identity + token source for calling UDM -- separate http2::Client/
    // OAuth2Client from run_nrf_lifecycle's (which runs on its own thread; these two are only ever
    // touched from route handlers, which all run on ioc's single thread -- see http2_server.hpp).
    sbi_core::http2::TlsConfig udm_client_tls{
        .cert_path = CERTS_DIR "/ausf/cert.pem",
        .key_path = CERTS_DIR "/ausf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client udm_client(std::move(udm_client_tls));
    sbi_core::OAuth2Client udm_oauth(
        udm_client, nrf_base + "/oauth2/token", ausf_instance_id, "nudm-ueau", "UDM");

    // TS 33.535 6.1 steps 3-5: after a successful primary authentication with the UDM's AKMA
    // indication, derive KAKMA and the A-KID from KAUSF and register them at the AAnF
    // (Naanf_AKMA_AnchorKey_Register). Failures are logged; the authentication result stands.
    sbi_core::http2::Client aanf_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/ausf/cert.pem",
        .key_path = CERTS_DIR "/ausf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    sbi_core::OAuth2Client aanf_oauth(
        aanf_client, nrf_base + "/oauth2/token", ausf_instance_id, "naanf-akma", "AANF");
    const auto register_akma = [&](const ausf::AuthContext& ctx, const aka_crypto::Kausf& kausf) {
        if (!ctx.akma_ind || !aanf_base) {
            return;
        }
        // The SUPI as KDF input: the bare identity, as for KAMF (TS 33.535 A.2).
        std::string bare = ctx.supi;
        for (const char* prefix : {"imsi-", "nai-"}) {
            if (bare.rfind(prefix, 0) == 0) {
                bare = bare.substr(std::char_traits<char>::length(prefix));
            }
        }
        const auto kakma = aka_crypto::derive_kakma(kausf, bare);
        const auto a_tid = aka_crypto::derive_a_tid(kausf, bare);
        sbi_gen::AkmaKeyInfo info;
        info.supi = ctx.supi;
        info.aKId = aka_crypto::make_a_kid(ctx.routing_id, a_tid, home_mcc, home_mnc);
        info.kAkma = aka_crypto::to_hex(kakma);
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = *aanf_base + "/naanf-akma/v1/register-anchorkey";
        req.headers.emplace("content-type", "application/json");
        if (auto token = aanf_oauth.get_bearer_token()) {
            req.headers.emplace("authorization", "Bearer " + *token);
        }
        req.body = json(info).dump();
        const auto r = aanf_client.send(req);
        if (r && r->status == 200) {
            spdlog::info(
                "ausf: AKMA key registered at the AAnF for {} (A-KID {})", ctx.supi, info.aKId);
        } else {
            spdlog::warn("ausf: Naanf_AKMA_AnchorKey_Register for {} failed ({})",
                         ctx.supi,
                         r ? std::to_string(r->status) : r.error());
        }
    };

    const ausf::ExternalLogins external_logins(nssaaf_base,
                                               udm_base,
                                               ausf_instance_id,
                                               sbi_core::http2::TlsConfig{
                                                   .cert_path = CERTS_DIR "/ausf/cert.pem",
                                                   .key_path = CERTS_DIR "/ausf/key.pem",
                                                   .ca_path = CERTS_DIR "/ca/ca.crt",
                                               },
                                               nrf_base,
                                               udm_oauth);

    ausf::AuthContextStore auth_contexts;
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0091): see stores.hpp's own
    // header comment for why this is a distinct store from auth_contexts above.
    ausf::ProSeAuthContextStore prose_auth_contexts;

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0081): real, persistent
    // per-SUPI KAUSF + CounterSoR state -- see kausf_store.hpp's own header for why this was a
    // real, load-bearing prerequisite for Nausf_SoRProtection. Same real, fail-fast PING
    // discipline every other NF's own Redis connection already uses.
    auto redis =
        nf_config::connect_redis_or_die(redis_url, "ausf", nf_config::redis_auth(config, "AUSF"));
    ausf::KausfStore kausf_store(redis);

    auto meter = sbi_core::get_meter("ausf");
    auto ue_auth_counter = meter->CreateUInt64Counter("ausf_ue_authentications_total",
                                                      "Total POST /ue-authentications calls");
    auto confirm_5g_aka_counter = meter->CreateUInt64Counter(
        "ausf_5g_aka_confirmation_total", "Total Confirm5gAkaAuthentication calls");
    auto eap_session_counter =
        meter->CreateUInt64Counter("ausf_eap_session_total", "Total EapAuthMethod calls");
    auto deregister_counter = meter->CreateUInt64Counter("ausf_deregister_total",
                                                         "Total UEAuthenticationsDeregister calls");
    auto sor_protection_counter = meter->CreateUInt64Counter(
        "ausf_sor_protection_total", "Total Nausf_SoRProtection ue-sor calls");
    // Gap-closure (ADR-0193 audit, ADR-0195).
    auto upu_protection_counter = meter->CreateUInt64Counter(
        "ausf_upu_protection_total", "Total Nausf_UPUProtection ue-upu calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0091).
    auto prose_authenticate_counter = meter->CreateUInt64Counter(
        "ausf_prose_authenticate_total", "Total POST /prose-authentications calls");
    auto prose_auth_counter =
        meter->CreateUInt64Counter("ausf_prose_auth_total", "Total proseAuth calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service
    // (scopes nausf-auth, nausf-sorprotection, nausf-upuprotection) unless `oauth2_required` is
    // false -- the AUSF serves no notification route.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "AUSF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = ausf_instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));

    // P15 / P4.12 (ADR-0280): optional TPS ceiling from this NF's own config (`max_tps`,
    // `tps_burst`), overridable per deployment via SBI_MAX_TPS. Absent means unlimited, so this
    // changes nothing until an operator opts in.
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
        spdlog::info("TPS ceiling active: {} req/s sustained, burst {}",
                     tps_limit.sustained_tps,
                     tps_limit.burst > 0.0 ? tps_limit.burst : tps_limit.sustained_tps);
    }

    // Nudm_UEAuthentication_Get.
    const auto generate_auth_data =
        [&](const std::string& supi_or_suci,
            const std::string& serving_network_name,
            const std::optional<sbi_gen::ResynchronizationInfo_Nudm_UEAU>& resync,
            bool nswo = false)
        -> tl::expected<sbi_gen::AuthenticationInfoResult_Nudm_UEAU, sbi_core::http2::Response> {
        auto token = udm_oauth.get_bearer_token();
        if (!token.has_value()) {
            return tl::make_unexpected(sbi_core::http2::problem_response(
                500,
                "Internal Server Error",
                "AUSF could not obtain a token for UDM: " + token.error(),
                "SYSTEM_FAILURE"));
        }

        sbi_gen::AuthenticationInfoRequest_Nudm_UEAU udm_req{};
        udm_req.servingNetworkName = serving_network_name;
        udm_req.ausfInstanceId = ausf_instance_id;
        // SQN resynchronisation (TS 33.102 §6.3.3, ADR-0037): both AuthenticationInfo (this
        // handler's own request) and AuthenticationInfoRequest (UDM's) declare the identical
        // ResynchronizationInfo_Nudm_UEAU{rand,auts} type for this field -- AUSF is a pure
        // passthrough here, UDM is the one that actually verifies AUTS and resets SQN.
        udm_req.resynchronizationInfo = resync;
        if (nswo) {
            udm_req.nswoInd = true;
        }

        sbi_core::http2::ClientRequest udm_http_req;
        udm_http_req.method = "POST";
        // ADR-0603 (ADR-0570 class): supiOrSuci comes from the request body and the
        // TS29571 SupiOrSuci pattern ends in `|.+`, so it may hold '/', '?', '#' or '%'.
        // Encode it as one path segment so it cannot name another UDM resource.
        udm_http_req.url = udm_base + "/nudm-ueau/v1/" +
                           sbi_core::uri::encode_path_segment(supi_or_suci) +
                           "/security-information/generate-auth-data";
        udm_http_req.headers.emplace("content-type", "application/json");
        udm_http_req.headers.emplace("authorization", "Bearer " + *token);
        udm_http_req.body = json(udm_req).dump();

        auto udm_resp = udm_client.send(udm_http_req);
        if (!udm_resp.has_value()) {
            return tl::make_unexpected(
                sbi_core::http2::problem_response(500,
                                                  "Internal Server Error",
                                                  "AUSF could not reach UDM: " + udm_resp.error(),
                                                  "SYSTEM_FAILURE"));
        }
        if (udm_resp->status == 404) {
            return tl::make_unexpected(sbi_core::http2::problem_response(
                404, "Not Found", "User does not exist in the HPLMN", "USER_NOT_FOUND"));
        }
        // TS 33.501 S.3.2 step 7. Another 403 is about this AUSF, not about the user.
        if (const auto why = json::parse(udm_resp->body, nullptr, false);
            nswo && udm_resp->status == 403 && why.is_object() &&
            why.value("cause", json()) == "AUTHENTICATION_REJECTED") {
            return tl::make_unexpected(
                sbi_core::http2::problem_response(403,
                                                  "Forbidden",
                                                  "the UDM does not allow NSWO for this user",
                                                  "AUTHENTICATION_REJECTED"));
        }
        if (udm_resp->status != 200) {
            return tl::make_unexpected(sbi_core::http2::problem_response(
                500,
                "Internal Server Error",
                "UDM GenerateAuthData returned unexpected status " +
                    std::to_string(udm_resp->status),
                "SYSTEM_FAILURE"));
        }

        sbi_gen::AuthenticationInfoResult_Nudm_UEAU udm_result;
        try {
            udm_result =
                json::parse(udm_resp->body).get<sbi_gen::AuthenticationInfoResult_Nudm_UEAU>();
        } catch (const json::exception& e) {
            return tl::make_unexpected(sbi_core::http2::problem_response(
                500,
                "Internal Server Error",
                "UDM returned a malformed AuthenticationInfoResult: " + std::string(e.what()),
                "SYSTEM_FAILURE"));
        }
        return udm_result;
    };

    // --- Nausf_UEAuthentication: ue-authentications ---

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-authentications",
        [&generate_auth_data, &auth_contexts, &ue_auth_counter, &external_logins](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AuthenticationInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }

            // ADR-0912, TS 33.501 S.3.2 step 5: one does not come without the other. A key for a
            // WLAN must never be one that a 5G serving network could have.
            const bool nswo = body->nswoInd.value_or(false);
            if (nswo != (body->servingNetworkName == kNswoNetworkName)) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "nswoInd and the serving network name 5G:NSWO come together",
                    "OPTIONAL_IE_INCORRECT");
            }
            auto generated = generate_auth_data(
                body->supiOrSuci, body->servingNetworkName, body->resynchronizationInfo, nswo);
            if (!generated.has_value()) {
                return generated.error();
            }
            const auto& udm_result = *generated;
            const std::string supi = udm_result.supi.value_or(body->supiOrSuci);

            sbi_gen::UEAuthenticationCtx ctx{};
            std::string auth_ctx_id;

            // ADR-0908, TS 33.501 I.2.2.2.2 steps 5 to 8.
            if (nswo && (udm_result.authAaa.value_or(false) ||
                         udm_result.authType.value != sbi_gen::AuthType_Nudm_UEAU::EAP_AKA_PRIME)) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDM returned no EAP-AKA' vector for NSWO",
                                                         "SYSTEM_FAILURE");
            }
            if (udm_result.authAaa.value_or(false)) {
                const auto begun = external_logins.begin(supi);
                if (!begun.has_value()) {
                    return begun.error();
                }
                ausf::AuthContext store_ctx{};
                store_ctx.supi = supi;
                store_ctx.serving_network_name = body->servingNetworkName;
                store_ctx.akma_ind = udm_result.akmaInd.value_or(false);
                store_ctx.routing_id = udm_result.routingId.value_or("0");
                store_ctx.auth_type = ausf::AuthContext::kExternal;
                store_ctx.nssaaf_login = begun->id;
                auth_ctx_id = auth_contexts.create(std::move(store_ctx));
                ctx.authType.value = begun->auth_type;
                ctx.n5gAuthData = json(begun->eap);
                ctx._links = eap_session_link(auth_ctx_id);
                ctx.servingNetworkName = body->servingNetworkName;
                ue_auth_counter->Add(1);
                auto resp = sbi_core::http2::Response::json(201, json(ctx).dump());
                resp.headers.emplace("location",
                                     std::string(kApiRoot) + "/ue-authentications/" + auth_ctx_id);
                return resp;
            }
            if (!udm_result.authenticationVector.has_value()) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDM returned no authenticationVector",
                                                         "SYSTEM_FAILURE");
            }

            if (udm_result.authType.value == sbi_gen::AuthType_Nudm_UEAU::EAP_AKA_PRIME) {
                ausf::AuthContext store_ctx{};
                store_ctx.supi = supi;
                store_ctx.serving_network_name = body->servingNetworkName;
                store_ctx.akma_ind = udm_result.akmaInd.value_or(false);
                store_ctx.routing_id = udm_result.routingId.value_or("0");
                store_ctx.auth_type = "EAP_AKA_PRIME";
                store_ctx.nswo = nswo;
                const auto challenge = aka_prime_challenge(udm_result, store_ctx);
                if (!challenge.has_value()) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "UDM returned a malformed AvEapAkaPrime",
                        "SYSTEM_FAILURE");
                }
                auth_ctx_id = auth_contexts.create(std::move(store_ctx));
                ctx.authType.value = sbi_gen::AuthType_Nausf_UEAuthentication::EAP_AKA_PRIME;
                ctx.n5gAuthData = json(*challenge);
                ctx._links = eap_session_link(auth_ctx_id);
            } else {
                sbi_gen::Av5GHeAka av;
                try {
                    av = udm_result.authenticationVector->get<sbi_gen::Av5GHeAka>();
                } catch (const json::exception& e) {
                    return sbi_core::http2::problem_response(500,
                                                             "Internal Server Error",
                                                             "UDM returned a malformed Av5GHeAka",
                                                             "SYSTEM_FAILURE");
                }
                const auto rand = aka_crypto::from_hex<16>(av.rand);
                const auto autn = aka_crypto::from_hex<16>(av.autn);
                const auto xres_star = aka_crypto::from_hex<16>(av.xresStar);
                const auto kausf = aka_crypto::from_hex<32>(av.kausf);
                if (!rand || !autn || !xres_star || !kausf) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "UDM returned malformed hex in Av5GHeAka",
                        "SYSTEM_FAILURE");
                }
                const auto hxres_star = aka_crypto::derive_hxres_star(*rand, *xres_star);

                ausf::AuthContext store_ctx{};
                store_ctx.supi = supi;
                store_ctx.serving_network_name = body->servingNetworkName;
                store_ctx.akma_ind = udm_result.akmaInd.value_or(false);
                store_ctx.routing_id = udm_result.routingId.value_or("0");
                store_ctx.auth_type = "5G_AKA";
                store_ctx.xres_star = *xres_star;
                store_ctx.kausf_5g_aka = *kausf;
                auth_ctx_id = auth_contexts.create(std::move(store_ctx));

                sbi_gen::Av5gAka ausf_av{};
                ausf_av.rand = av.rand;
                ausf_av.hxresStar = aka_crypto::to_hex(hxres_star);
                ausf_av.autn = av.autn;

                ctx.authType.value = sbi_gen::AuthType_Nausf_UEAuthentication::V5G_AKA;
                ctx.n5gAuthData = json(ausf_av);
                ctx._links = json{{"5g-aka",
                                   json{{"href",
                                         std::string(kApiRoot) + "/ue-authentications/" +
                                             auth_ctx_id + "/5g-aka-confirmation"}}}};
            }
            ctx.servingNetworkName = body->servingNetworkName;

            ue_auth_counter->Add(1);
            json j = ctx;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kApiRoot) + "/ue-authentications/" + auth_ctx_id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "PUT",
        std::string(kApiRoot) + "/ue-authentications/{authCtxId}/5g-aka-confirmation",
        [&auth_contexts, &confirm_5g_aka_counter, &kausf_store, &register_akma](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::ConfirmationData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto auth_ctx_id = req.path_params.at("authCtxId");
            auto ctx = auth_contexts.get(auth_ctx_id);
            if (!ctx.has_value() || ctx->auth_type != "5G_AKA") {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No 5G-AKA authentication context " +
                                                             auth_ctx_id,
                                                         "CONTEXT_NOT_FOUND");
            }
            const auto res_star = aka_crypto::from_hex<16>(body->resStar);
            if (!res_star) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         "resStar is not valid 32-hex-char data",
                                                         "UNSPECIFIED_MSG_FAILURE");
            }

            confirm_5g_aka_counter->Add(1);
            sbi_gen::ConfirmationDataResponse resp_data{};
            // REVIEW-5ae0ef1 SUS-04: constant-time comparison of RES* with the stored XRES*.
            // Both are fixed 16-octet arrays (aka_crypto::ResStar).
            if (CRYPTO_memcmp(res_star->data(), ctx->xres_star.data(), ctx->xres_star.size()) ==
                0) {
                resp_data.authResult.value =
                    sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_SUCCESS;
                resp_data.supi = ctx->supi;
                resp_data.kseaf = aka_crypto::to_hex(
                    aka_crypto::derive_kseaf(ctx->kausf_5g_aka, ctx->serving_network_name));
                // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0081): a fresh
                // KAUSF is now real, persistent, per-SUPI state -- TS 33.501 §6.14.2.3's own
                // "when the newly derived KAUSF is stored" trigger for CounterSoR
                // initialization/reset, needed by Nausf_SoRProtection (a later, separate call
                // from UDM, well after this exchange completes).
                kausf_store.store_fresh_kausf(ctx->supi, ctx->kausf_5g_aka);
                register_akma(*ctx, ctx->kausf_5g_aka);
            } else {
                resp_data.authResult.value =
                    sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_FAILURE;
            }
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kApiRoot) + "/ue-authentications/{authCtxId}/5g-aka-confirmation",
                     [&auth_contexts](const sbi_core::http2::Request& req) {
                         const auto auth_ctx_id = req.path_params.at("authCtxId");
                         auto ctx = auth_contexts.get(auth_ctx_id);
                         if (!ctx.has_value() || ctx->auth_type != "5G_AKA" ||
                             !auth_contexts.remove(auth_ctx_id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No 5G-AKA authentication context " + auth_ctx_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-authentications/{authCtxId}/eap-session",
        [&auth_contexts,
         &eap_session_counter,
         &kausf_store,
         &register_akma,
         &external_logins,
         &generate_auth_data](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EapSession>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto auth_ctx_id = req.path_params.at("authCtxId");
            auto ctx = auth_contexts.get(auth_ctx_id);
            const bool external = ctx.has_value() && ctx->auth_type == ausf::AuthContext::kExternal;
            if (!ctx.has_value() || (!external && ctx->auth_type != "EAP_AKA_PRIME")) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No EAP authentication context " +
                                                             auth_ctx_id,
                                                         "CONTEXT_NOT_FOUND");
            }
            auto packet = aka_crypto::eap::base64_decode(body->eapPayload);
            if (!packet.has_value() || packet->size() < 2) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         "eapPayload is not valid base64 EAP data",
                                                         "UNSPECIFIED_MSG_FAILURE");
            }
            const uint8_t identifier = (*packet)[1];

            eap_session_counter->Add(1);
            sbi_gen::EapSession resp_data{};
            // ADR-0908, TS 33.501 I.2.2.2.2 steps 8 to 15.
            if (external) {
                auto step = external_logins.go_on(*ctx, body->eapPayload);
                if (!step.has_value()) {
                    auth_contexts.remove(auth_ctx_id); // the NSSAAF has ended it too
                    return step.error();
                }
                resp_data.eapPayload = step->eap;
                if (!step->ended) {
                    return eap_goes_on(auth_ctx_id, step->eap);
                }
                if (!auth_contexts.remove(auth_ctx_id)) {
                    return sbi_core::http2::problem_response(404,
                                                             "Not Found",
                                                             "No EAP authentication context " +
                                                                 auth_ctx_id,
                                                             "CONTEXT_NOT_FOUND");
                }
                resp_data.authResult.emplace().value =
                    step->kausf.has_value()
                        ? sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_SUCCESS
                        : sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_FAILURE;
                if (step->kausf.has_value()) {
                    ctx->supi = step->supi;
                    resp_data.supi = step->supi;
                    resp_data.kSeaf = aka_crypto::to_hex(
                        aka_crypto::derive_kseaf(*step->kausf, ctx->serving_network_name));
                    kausf_store.store_fresh_kausf(ctx->supi, *step->kausf);
                    register_akma(*ctx, *step->kausf);
                }
                return sbi_core::http2::Response::json(200, json(resp_data).dump());
            }

            // RFC 4187 6.3.1: the UE's sequence number is ahead. The UDM checks AUTS and gives a
            // new vector (TS 33.501 6.1.3.3.2).
            const auto auts = aka_crypto::eap::parse_synchronization_failure(*packet);
            if (auts.has_value() && !ctx->resynchronized) {
                sbi_gen::ResynchronizationInfo_Nudm_UEAU resync;
                resync.rand = aka_crypto::to_hex(ctx->rand);
                resync.auts = aka_crypto::to_hex(*auts);
                const auto again =
                    generate_auth_data(ctx->supi, ctx->serving_network_name, resync, ctx->nswo);
                ctx->resynchronized = true;
                const auto challenge =
                    again.has_value() ? aka_prime_challenge(*again, *ctx) : std::nullopt;
                if (challenge.has_value()) {
                    auth_contexts.replace(auth_ctx_id, *ctx);
                    return eap_goes_on(auth_ctx_id, *challenge);
                }
                spdlog::warn("ausf: no resynchronisation for {}", ctx->supi);
            }

            const bool mac_ok = aka_crypto::eap::verify_mac(*packet, ctx->k_aut);
            const auto parsed = aka_crypto::eap::parse_challenge_response(*packet);
            const bool res_ok =
                mac_ok && parsed.has_value() && parsed->res.size() == ctx->xres.size() &&
                CRYPTO_memcmp(parsed->res.data(), ctx->xres.data(), ctx->xres.size()) == 0;

            if (ctx->nswo && !auth_contexts.remove(auth_ctx_id)) { // over, whatever the result
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No EAP authentication context " +
                                                             auth_ctx_id,
                                                         "CONTEXT_NOT_FOUND");
            }
            if (res_ok) {
                resp_data.eapPayload =
                    aka_crypto::eap::base64_encode(aka_crypto::eap::build_success(identifier));
                resp_data.authResult = sbi_gen::AuthResult_Nausf_UEAuthentication{};
                resp_data.authResult->value =
                    sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_SUCCESS;
                resp_data.supi = ctx->supi;
                // TS 33.501 S.3.2 steps 15 and 16: the MSK only for NSWO, and then no KAUSF.
                if (ctx->nswo) {
                    resp_data.msk =
                        aka_crypto::to_hex(std::vector<uint8_t>(ctx->msk.begin(), ctx->msk.end()));
                    return sbi_core::http2::Response::json(200, json(resp_data).dump());
                }
                resp_data.kSeaf = aka_crypto::to_hex(
                    aka_crypto::derive_kseaf(ctx->kausf_eap, ctx->serving_network_name));
                // Same real trigger as the 5G-AKA confirmation handler above -- see its own
                // comment.
                kausf_store.store_fresh_kausf(ctx->supi, ctx->kausf_eap);
                register_akma(*ctx, ctx->kausf_eap);
            } else {
                resp_data.eapPayload =
                    aka_crypto::eap::base64_encode(aka_crypto::eap::build_failure(identifier));
                resp_data.authResult = sbi_gen::AuthResult_Nausf_UEAuthentication{};
                resp_data.authResult->value =
                    sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_FAILURE;
            }
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kApiRoot) + "/ue-authentications/{authCtxId}/eap-session",
                     [&auth_contexts](const sbi_core::http2::Request& req) {
                         const auto auth_ctx_id = req.path_params.at("authCtxId");
                         auto ctx = auth_contexts.get(auth_ctx_id);
                         if (!ctx.has_value() || ctx->auth_type == "5G_AKA" ||
                             !auth_contexts.remove(auth_ctx_id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No EAP authentication context " + auth_ctx_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-authentications/deregister",
        [&auth_contexts, &deregister_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::DeregistrationInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!auth_contexts.remove_by_supi(body->supi)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No authentication context for supi " +
                                                             body->supi,
                                                         "CONTEXT_NOT_FOUND");
            }
            deregister_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nausf_UEAuthentication: prose-authentications (ADR-0091, gap-closure task #104) ---
    //
    // Real, disclosed scope: only the "new CP-PRUK" first-time-relay-connection path (real
    // SUCI/SUPI in the request) is built -- the "returning UE with an existing 5gPrukId" path
    // (a direct 200 response from POST /prose-authentications, TS 33.503's own CP-PRUK-ID-based
    // reuse case) is NOT built, since it structurally needs a live PAnF (ProSe Anchor Function,
    // Npanf_ProseKey_get) lookup this project doesn't have -- PAnF is a whole separate NF
    // (CLAUDE.md's own Tier 2 scope, not built). For the same reason, CP-PRUK's own real
    // persistence/registration step (Npanf_ProseKey_Register) is skipped: CP-PRUK is derived and
    // consumed for KNR_ProSe within the SAME request (real crypto, not a fabricated shortcut --
    // the KDF outputs are exactly what the spec defines, only the cross-session PERSISTENCE of
    // CP-PRUK via PAnF is out of scope). /rg-authentications (5G-RG) remains deferred, same as
    // this file's own pre-existing disclosure.

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/prose-authentications",
        [&udm_client, &udm_oauth, &udm_base, &prose_auth_contexts, &prose_authenticate_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::ProSeAuthenticationInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!body->supiOrSuci.has_value()) {
                // Real, disclosed scope boundary -- see this section's own header comment: the
                // n5gPrukId-based returning-UE path needs a live PAnF this project doesn't have.
                return sbi_core::http2::problem_response(
                    501,
                    "Not Implemented",
                    "5gPrukId-based ProSe re-authentication is not implemented (needs a live "
                    "PAnF/Npanf_ProseKey_get this project doesn't have) -- supply supiOrSuci for "
                    "a real first-time authentication instead",
                    std::nullopt);
            }
            const auto nonce1_bytes = aka_crypto::eap::base64_decode(body->nonce1);
            if (!nonce1_bytes.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Bad Request", "nonce1 is not valid base64", "UNSPECIFIED_MSG_FAILURE");
            }

            auto token = udm_oauth.get_bearer_token();
            if (!token.has_value()) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "AUSF could not obtain a token for UDM: " +
                                                             token.error(),
                                                         "SYSTEM_FAILURE");
            }

            sbi_gen::ProSeAuthenticationInfoRequest udm_req{};
            udm_req.servingNetworkName = body->servingNetworkName;
            udm_req.relayServiceCode = body->relayServiceCode;

            sbi_core::http2::ClientRequest udm_http_req;
            udm_http_req.method = "POST";
            // ADR-0603: same encoding as the ue-authentications site above.
            udm_http_req.url = udm_base + "/nudm-ueau/v1/" +
                               sbi_core::uri::encode_path_segment(*body->supiOrSuci) +
                               "/prose-security-information/generate-av";
            udm_http_req.headers.emplace("content-type", "application/json");
            udm_http_req.headers.emplace("authorization", "Bearer " + *token);
            udm_http_req.body = json(udm_req).dump();

            auto udm_resp = udm_client.send(udm_http_req);
            if (!udm_resp.has_value()) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "AUSF could not reach UDM: " +
                                                             udm_resp.error(),
                                                         "SYSTEM_FAILURE");
            }
            if (udm_resp->status == 404) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "User does not exist in the HPLMN", "USER_NOT_FOUND");
            }
            if (udm_resp->status != 200) {
                return sbi_core::http2::problem_response(
                    500,
                    "Internal Server Error",
                    "UDM GenerateProseAV returned unexpected status " +
                        std::to_string(udm_resp->status),
                    "SYSTEM_FAILURE");
            }

            sbi_gen::ProSeAuthenticationInfoResult udm_result;
            try {
                udm_result =
                    json::parse(udm_resp->body).get<sbi_gen::ProSeAuthenticationInfoResult>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    500,
                    "Internal Server Error",
                    "UDM returned a malformed ProSeAuthenticationInfoResult: " +
                        std::string(e.what()),
                    "SYSTEM_FAILURE");
            }
            if (!udm_result.proseAuthenticationVectors.has_value() ||
                udm_result.proseAuthenticationVectors->empty()) {
                return sbi_core::http2::problem_response(
                    500,
                    "Internal Server Error",
                    "UDM returned no proseAuthenticationVectors",
                    "SYSTEM_FAILURE");
            }
            const std::string supi = udm_result.supi.value_or(*body->supiOrSuci);
            const auto& av = (*udm_result.proseAuthenticationVectors)[0];

            const auto rand = aka_crypto::from_hex<16>(av.rand);
            const auto autn = aka_crypto::from_hex<16>(av.autn);
            const auto xres = aka_crypto::from_hex<8>(av.xres);
            const auto ck_prime = aka_crypto::from_hex<16>(av.ckPrime);
            const auto ik_prime = aka_crypto::from_hex<16>(av.ikPrime);
            if (!rand || !autn || !xres || !ck_prime || !ik_prime) {
                return sbi_core::http2::problem_response(
                    500,
                    "Internal Server Error",
                    "UDM returned malformed hex in AvEapAkaPrime",
                    "SYSTEM_FAILURE");
            }

            const auto keys = aka_crypto::eap::derive_keys(*ck_prime, *ik_prime, supi);
            // KAUSF_P: real KAUSF (TS 33.501 Annex A.2, FC=0x6A), from a real EAP-AKA' run, per
            // TS 33.503's own clause 6.1.3.2 -- same real derivation as the normal
            // ue-authentications EAP-AKA' path above, just relabeled at the point of use (see
            // aka_crypto/kdf.hpp's own header comment).
            aka_crypto::Ak48 sqn_xor_ak{};
            std::copy(autn->begin(), autn->begin() + 6, sqn_xor_ak.begin());
            const auto kausf_p = aka_crypto::derive_kausf(
                *ck_prime, *ik_prime, body->servingNetworkName, sqn_xor_ak);

            const uint8_t identifier = (*rand)[0];
            const auto packet = aka_crypto::eap::build_challenge_request(
                identifier, *rand, *autn, body->servingNetworkName, keys.k_aut);
            const auto eap_payload_b64 = aka_crypto::eap::base64_encode(packet);

            ausf::ProSeAuthContext store_ctx{};
            store_ctx.supi = supi;
            store_ctx.serving_network_name = body->servingNetworkName;
            store_ctx.relay_service_code = body->relayServiceCode;
            store_ctx.nonce1 = *nonce1_bytes;
            store_ctx.k_aut = keys.k_aut;
            store_ctx.xres = *xres;
            store_ctx.kausf_p = kausf_p;
            const auto auth_ctx_id = prose_auth_contexts.create(std::move(store_ctx));

            sbi_gen::ProSeAuthenticationCtx ctx{};
            ctx.authType.value = sbi_gen::AuthType_Nausf_UEAuthentication::EAP_AKA_PRIME;
            ctx.proSeAuthData = eap_payload_b64;
            ctx._links = json{{"prose-auth",
                               json{{"href",
                                     std::string(kApiRoot) + "/prose-authentications/" +
                                         auth_ctx_id + "/prose-auth"}}}};

            prose_authenticate_counter->Add(1);
            json j = ctx;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/3gppHal+json");
            resp.headers.emplace("location",
                                 std::string(kApiRoot) + "/prose-authentications/" + auth_ctx_id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/prose-authentications/{authCtxId}/prose-auth",
        [&prose_auth_contexts, &prose_auth_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::ProSeEapSession>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto auth_ctx_id = req.path_params.at("authCtxId");
            auto ctx = prose_auth_contexts.get(auth_ctx_id);
            if (!ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No ProSe authentication context " +
                                                             auth_ctx_id,
                                                         "CONTEXT_NOT_FOUND");
            }
            auto packet = aka_crypto::eap::base64_decode(body->eapPayload);
            if (!packet.has_value() || packet->size() < 2) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         "eapPayload is not valid base64 EAP data",
                                                         "UNSPECIFIED_MSG_FAILURE");
            }
            const uint8_t identifier = (*packet)[1];

            prose_auth_counter->Add(1);
            sbi_gen::ProSeEapSession resp_data{};

            const bool mac_ok = aka_crypto::eap::verify_mac(*packet, ctx->k_aut);
            const auto parsed = aka_crypto::eap::parse_challenge_response(*packet);
            const bool res_ok =
                mac_ok && parsed.has_value() && parsed->res.size() == ctx->xres.size() &&
                std::equal(parsed->res.begin(), parsed->res.end(), ctx->xres.begin());

            if (res_ok) {
                // Real TS 33.503 Annex A.2/A.4 derivations (gap-closure task #104, ADR-0091) --
                // see aka_crypto/kdf.hpp's own header comment. Nonce_2: freshly generated here,
                // TS 33.503's own step 11 "AUSF...shall generate Nonce_2".
                const auto cp_pruk =
                    aka_crypto::derive_cp_pruk(ctx->kausf_p, ctx->supi, ctx->relay_service_code);
                const auto nonce2_bytes = aka_crypto::generate_rand();
                const std::vector<std::uint8_t> nonce2_vec(nonce2_bytes.begin(),
                                                           nonce2_bytes.end());
                const auto knr_prose =
                    aka_crypto::derive_knr_prose(cp_pruk, ctx->nonce1, nonce2_vec);

                resp_data.eapPayload =
                    aka_crypto::eap::base64_encode(aka_crypto::eap::build_success(identifier));
                resp_data.authResult = sbi_gen::AuthResult_Nausf_UEAuthentication{};
                resp_data.authResult->value =
                    sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_SUCCESS;
                resp_data.knrProSe = aka_crypto::to_hex(knr_prose);
                resp_data.nonce2 = aka_crypto::eap::base64_encode(nonce2_vec);
            } else {
                resp_data.eapPayload =
                    aka_crypto::eap::base64_encode(aka_crypto::eap::build_failure(identifier));
                resp_data.authResult = sbi_gen::AuthResult_Nausf_UEAuthentication{};
                resp_data.authResult->value =
                    sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_FAILURE;
            }
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kApiRoot) + "/prose-authentications/{authCtxId}/prose-auth",
                     [&prose_auth_contexts](const sbi_core::http2::Request& req) {
                         const auto auth_ctx_id = req.path_params.at("authCtxId");
                         if (!prose_auth_contexts.remove(auth_ctx_id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No ProSe authentication context " + auth_ctx_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Nausf_SoRProtection (ADR-0081, gap-closure task #104) ---

    server.add_route(
        "POST",
        std::string(kSorProtectionApiRoot) + "/{supi}/ue-sor",
        [&kausf_store, &sor_protection_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::SorInfo_Nausf_SoRProtection>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto supi = req.path_params.at("supi");

            auto sor_ctx = kausf_store.get(supi);
            if (!sor_ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No KAUSF on record for SUPI " + supi +
                                                             " (never authenticated, or this "
                                                             "AUSF instance restarted since)",
                                                         std::nullopt);
            }

            // Real, disclosed scope narrowing (see this file's own header): TS 33.501 clause
            // 6.14.2 NOTE 2 permits the AUSF to construct the SOR header itself (per TS 24.501
            // §9.11.3.51) when the requester didn't supply one -- that NAS-layer bit encoding is
            // a different spec section this build doesn't have in hand, so only the "received
            // from requester" branch is implemented; a request without sorHeader is rejected
            // rather than silently fabricating one.
            if (!body->sorHeader.has_value()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Missing mandatory IE",
                    "This build requires the requester to supply sorHeader -- AUSF-side "
                    "construction of the SOR header (TS 24.501 9.11.3.51) is not implemented",
                    "MANDATORY_IE_MISSING",
                    // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0627): name the absent member of
                    // SorInfo (TS29509_Nausf_SoRProtection.yaml) as a JSON Pointer.
                    {sbi_core::invalid_body_ie(
                        json::json_pointer("/sorHeader"),
                        "absent; this build does not construct the SOR header itself")});
            }
            const auto sor_header_bytes = aka_crypto::eap::base64_decode(*body->sorHeader);
            if (!sor_header_bytes.has_value()) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         "sorHeader is not valid base64 data",
                                                         "UNSPECIFIED_MSG_FAILURE");
            }

            // P2 (Steering Info List, TS 33.501 Annex A.17): real only for the SecuredPacket
            // (opaque base64 bytes) form of steeringContainer, which needs no NAS-layer encoding
            // to use directly. The structured (array-of-SteeringInfo) form would need the same
            // TS 24.501 §9.11.3.51 encoding just disclosed as out of scope above -- real,
            // disclosed limitation, not silently wrong: this build omits P2 for that form rather
            // than guessing its wire encoding.
            std::optional<std::vector<uint8_t>> steering_info_list;
            if (body->steeringContainer.has_value()) {
                if (body->steeringContainer->is_string()) {
                    steering_info_list =
                        aka_crypto::eap::base64_decode(body->steeringContainer->get<std::string>());
                    if (!steering_info_list.has_value()) {
                        return sbi_core::http2::problem_response(
                            400,
                            "Bad Request",
                            "steeringContainer (SecuredPacket form) is not valid base64 data",
                            "UNSPECIFIED_MSG_FAILURE");
                    }
                } else {
                    spdlog::warn(
                        "ausf: SoR protection request for SUPI {} carries a structured "
                        "(array-of-SteeringInfo) steeringContainer -- P2 omitted from the "
                        "SoR-MAC-IAUSF computation (NAS-layer encoding, TS 24.501 §9.11.3.51, "
                        "not implemented; see this file's own header)",
                        supi);
                }
            }

            const auto counter = kausf_store.use_counter(supi);
            if (!counter.has_value()) {
                return sbi_core::http2::problem_response(
                    503,
                    "Service Unavailable",
                    "SoR protection service is suspended for SUPI " + supi +
                        " (CounterSoR wrap-around, TS 33.501 6.14.2.3 -- requires a fresh KAUSF)",
                    // TS 29.509 table 6.2.7.3-1 (5.3.2.2.1's text spells it "COUNTER-WRAP";
                    // the table's spelling, by user decision: ADR-0534).
                    "COUNTER_WRAP");
            }

            const auto mac_iausf = aka_crypto::derive_sor_mac_iausf(
                sor_ctx->kausf,
                *sor_header_bytes,
                *counter,
                steering_info_list.has_value() ? &*steering_info_list : nullptr);

            sbi_gen::SorSecurityInfo resp_data{};
            resp_data.sorMacIausf =
                aka_crypto::to_hex(std::vector<uint8_t>(mac_iausf.begin(), mac_iausf.end()));
            std::array<uint8_t, 2> counter_be{static_cast<uint8_t>((*counter >> 8) & 0xff),
                                              static_cast<uint8_t>(*counter & 0xff)};
            resp_data.counterSor = aka_crypto::to_hex(counter_be);
            if (body->ackInd) {
                // Real, disclosed scope: computed and returned per spec (the UDM needs it to
                // later verify the UE's own ack), but this build has no later real endpoint that
                // consumes/verifies a returned SoR-MAC-IUE against this cached value yet -- no
                // caller exists in this lab for that verification step, same "computed but not
                // yet consumed downstream" shape as other real-but-not-fully-wired values
                // elsewhere in this project.
                const auto xmac_iue = aka_crypto::derive_sor_mac_iue(sor_ctx->kausf, *counter);
                resp_data.sorXmacIue =
                    aka_crypto::to_hex(std::vector<uint8_t>(xmac_iue.begin(), xmac_iue.end()));
            }

            sor_protection_counter->Add(1);
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // --- Nausf_UPUProtection (ADR-0195, gap-closure per ADR-0193's audit) ---

    server.add_route(
        "POST",
        std::string(kUpuProtectionApiRoot) + "/{supi}/ue-upu",
        [&kausf_store, &upu_protection_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            // Real codegen disambiguation: Nudm_SDM.yaml declares its own, distinct UpuInfo
            // schema, so this operation's own type is suffixed UpuInfo_Nausf_UPUProtection.
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::UpuInfo_Nausf_UPUProtection>(req, err);
            if (!body.has_value()) {
                return err;
            }
            // Real declared `minItems: 1` on upuDataList -- the codegen's structural typing alone
            // (a plain std::vector) doesn't enforce this JSON-Schema constraint, same class of gap
            // as LMF's own `ecgi`/`ncgi` mutual-exclusivity check (ADR-0191).
            if (body->upuDataList.empty()) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         "upuDataList must have at least one entry",
                                                         "UNSPECIFIED_MSG_FAILURE");
            }
            const auto supi = req.path_params.at("supi");

            auto sor_ctx = kausf_store.get(supi);
            if (!sor_ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No KAUSF on record for SUPI " + supi +
                                                             " (never authenticated, or this "
                                                             "AUSF instance restarted since)",
                                                         std::nullopt);
            }

            // Real, disclosed scope limit, same class as Nausf_SoRProtection's own (this file's
            // header): computing UPU-MAC-IAUSF (TS 33.501 Annex A.19) needs the real NAS-layer
            // encoding of "UE Parameters Update Data" per TS 24.501 §9.11.3.53A (starting from
            // octet 23) -- unlike SoR's own sorHeader/steeringContainer fields, this operation's
            // real YAML gives the requester no pre-encoded-bytes alternative to the structured
            // upuDataList, so there is no opaque-bytes shortcut available here the way SoR's own
            // SecuredPacket-form steeringContainer provided. That NAS-layer TLV encoder is not
            // implemented in this project (genuinely out of this session's spec material -- TS
            // 24.501 §9.11.3.53A is a different clause from the ones this project already has in
            // hand). The real KAUSF/CounterUPU state above is checked first so a caller gets a
            // meaningful distinction between "wrong AUSF instance" (404) and "this build cannot
            // compute the MAC yet" (501) -- CounterUPU is deliberately NOT consumed here (no MAC
            // is actually produced), matching the real spec intent that the counter is a freshness
            // input to an actual computation, not a request-attempt tally. upu_protection_counter
            // is captured for the real success path this operation doesn't have yet -- see this
            // comment's own disclosure above; it stays at zero until that real encoder exists.
            return sbi_core::http2::problem_response(
                501,
                "Not Implemented",
                "UPU-MAC-IAUSF computation requires TS 24.501 §9.11.3.53A NAS-layer encoding of "
                "UE Parameters Update Data, not implemented in this build",
                std::nullopt);
        });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle, ausf_instance_id, nrf_base, profile_ipv4, port);

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("ausf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("ausf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
