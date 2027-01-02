// nfs/amf: AMF (Access and Mobility Management Function), Namf_Communication surface.
// Source: specs/5G_APIs-REL-19/TS29518_Namf_Communication.yaml (commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6). Phase 2's second NF (PROMPT.md/CLAUDE.md order:
// NRF -> AMF -> SMF -> UDM -> UDR -> AUSF -> PCF).
//
// In scope: every Namf_Communication operationId -- ReleaseUEContext, EBIAssignment,
// UEContextTransfer, RegistrationStatusUpdate, N1N2MessageTransfer, N1N2MessageSubscribe,
// N1N2MessageUnSubscribe, NonUeN2MessageTransfer, NonUeN2InfoSubscribe, NonUeN2InfoUnSubscribe,
// AMFStatusChangeSubscribe, AMFStatusChangeUnSubscribe, AMFStatusChangeSubscribeModfy (all
// application/json-capable, built first), plus CreateUEContext, RelocateUEContext,
// CancelRelocateUEContext (multipart/related-ONLY per spec -- initially deferred, then built once
// sbi_core::multipart landed; see docs/DECISIONS.md ADR-0020).
//
// Disclosed simplifications, real and not hidden:
// - CreateUEContext/RelocateUEContext are the inter-AMF mobility/handover operations
//   (UeContextCreateData/UeContextRelocateData mandate a real source AMF's N2/NGAP payload,
//   NgRanTargetId, etc.) -- this lab has exactly one AMF and no NGAP stack, so these are
//   implemented per-spec (real field validation, real store writes) but their N2 content fields
//   are stub placeholders (see the handlers below), not real inter-AMF state transfer.
// - Subscriptions (N1N2Message*, NonUeN2Info*, AMFStatusChange*) are created/removed for real, but
//   notification DELIVERY is not implemented -- there is no trigger path yet (no NGAP/N2, no real
//   UE, no multi-AMF deployment) that would ever fire one.
// - Error responses use the generic ProblemDetails shape (sbi_core::ProblemDetails,
//   application/problem+json) rather than each operation's bespoke *Error schema (AssignEbiError,
//   N1N2MessageTransferError, N2InformationTransferError, UeContextCreateError) -- same
//   simplification NRF already uses for its own error paths.
//
// UPDATE (ADR-0199, gap-closure task #158): two more Namf_* APIs, both already in the sbi-codegen
// pilot set but never wired to a route, now are:
// - TS29518_Namf_Location.yaml (api root /namf-loc/v1): all 3
//   operations. ProvidePositioningInfo does real structural validation (RequestPosInfo's own
//   required fields) then a real, disclosed 501 -- same class of gap as LMF's own DetermineLocation
//   (ADR-0191): no real LPP/GNSS/PRU positioning capability exists anywhere in this build.
//   ProvideLocationInfo checks the real UeContextStore (mirrors ReleaseUEContext's own get/404
//   pattern below) -- 404 if the context doesn't exist, else a real but honestly-empty
//   ProvideLocInfo{} 200, because UeContextStore only ever persists {"ueContextId": ...} (see
//   CreateUEContext above and ue_context_store.hpp's own header) -- there is no real RAT-type/
//   location/timezone data anywhere in this AMF to answer from. CancelLocation does real structural
//   validation (CancelPosInfo's required supi/hgmlcCallBackURI/ldrReference) then a real 404 --
//   ProvidePositioningInfo never issues a real ldrReference (it always 501s), so no cancellation
//   request can ever match one; same precedent as LMF/GMLC's own cancel-path gaps.
// - TS29518_Namf_EventExposure.yaml (api root /namf-evts/v1): all 6 operations -- real, full
//   create+modify+delete subscription CRUD for both /subscriptions (individual) and
//   /set-subscriptions (AMF-Set-level bulk) families, backed by two AmfEventSubscriptionStore
//   instances (see subscriptions.hpp). Modify uses real RFC 6902 JSON Patch
//   (nlohmann::json::patch()) against the stored AmfEventSubscription --
//   AmfUpdateEventSubscriptionItem is real op/path/value-shaped per the YAML, so no special-case
//   parsing is needed. Same disclosed notification-delivery gap as this file's other 3 subscription
//   types (see subscriptions.hpp's own header): subscriptions are stored/modified/removed for real,
//   but nothing ever fires one.
//
// UPDATE (ADR-0200, gap-closure task #159): four more Namf_* APIs, none previously in the
// sbi-codegen pilot set at all (real Tier-A gap, now closed):
// - TS29518_Namf_AIoT.yaml (api root /namf-aiot/v1): MessageDelivery, real structural validation
//   of AiotMessageReq (accepts both its real application/json and multipart/related encodings --
//   dispatched on the real Content-Type header, reusing sbi_core::multipart::is_multipart_related),
//   then a real 204. Since ADR-0980 the message goes to the gNB, and what the gNB sends goes to
//   the AIOTF (aiot_relay.hpp).
// - TS29518_Namf_MBSCommunication.yaml (api root /namf-mbs-comm/v1): N2MessageTransfer, real
//   multipart/related-only structural validation (MbsN2MessageTransferReqData), then a real 200
//   with result=N2_INFO_TRANSFER_INITIATED -- same disclosed "no real N2 delivery pipeline"
//   simplification as Namf_Communication's own NonUeN2MessageTransfer above.
// - TS29518_Namf_MBSBroadcast.yaml (api root /namf-mbs-bc/v1): all 3 operations and the status
//   notification, done at the gNBs (broadcast_relay.hpp, ADR-1096).
// - TS29518_Namf_MT.yaml (api root /namf-mt/v1): all 3 operations. ProvideDomainSelectionInfo
//   checks the real UeContextStore -- 404 if absent, else an honestly-empty UeContextInfo{} 200
//   (same disclosed no-VoPS/RAT-data gap as Namf_Location's ProvideLocationInfo).
//   EnableUeReachability checks UeContextStore -- 404 if absent, else REACHABLE when the UE has a
//   live NGAP association (CM-CONNECTED) and UNREACHABLE otherwise -- disclosed: no paging, so a
//   CM-IDLE UE is never paged (ADR-0486 increment 4). EnableGroupReachability does real structural
//   validation (ueInfoList+tmgi) then a real 200 with an honestly-empty ueConnectedList -- no real
//   per-UE reachability tracking exists to populate it from.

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
#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/told_parameters.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <aka_crypto/hex.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <memory>
#include <optional>
#include <stop_token>
#include <sw/redis++/redis++.h>
#include <thread>

#include "TS26510_CommonData_grp.hpp"
#include "TS29518_Namf_AIoT.hpp"
#include "TS29518_Namf_MBSBroadcast.hpp"
#include "TS29518_Namf_MBSCommunication.hpp"
#include "TS29518_Namf_MT.hpp"
#include "TS29526_Nnssaaf_NSSAA.hpp"
#include "TS29673_Nucmf_UERCM.hpp"
#include "aiot_relay.hpp"
#include "am_policy.hpp"
#include "amf_reallocation.hpp"
#include "broadcast_relay.hpp"
#include "event_exposure.hpp"
#include "li_poi.hpp"
#include "mns_core/managed_function.hpp"
#include "nas_alg_provider/loader.hpp"
#include "nas_codec.hpp"
#include "nas_json/nas_json.hpp"
#include "nas_keys.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/redis.hpp"
#include "nf_config/redis_router.hpp"
#include "nf_config/valkey_state.hpp"
#include "ngap_core/ngap_json.hpp"
#include "ngap_task.hpp"
#include "paging.hpp"
#include "pdu_session_resource_setup.hpp"
#include "positioning.hpp"
#include "slice_availability.hpp"
#include "subscriptions.hpp"
#include "told_messages.hpp"
#include "ue_context_store.hpp"
#include "ue_context_transfer.hpp"
#include "ue_security_context_store.hpp"
#include "warning_relay.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/amf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/amf/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "AMF";
// ADR-0907: the callbacks of the NSSAAF.
constexpr const char* kN1MessagePath = "/namf-callback/v1/n1-message-notify"; // ADR-0933
constexpr const char* kSliceReauthPath = "/namf-callback/v1/slice-reauthentication";
constexpr const char* kRadioCapabilityIdsPath = "/namf-callback/v1/radio-capability-ids";
constexpr const char* kSliceRevocationPath = "/namf-callback/v1/slice-revocation";
constexpr const char* kApiRoot = "/namf-comm/v1";
// TS29518_Namf_Location.yaml / TS29518_Namf_EventExposure.yaml own real api roots (ADR-0199) --
// distinct from kApiRoot above, confirmed via each YAML's own `servers:` block.
constexpr const char* kLocationApiRoot = "/namf-loc/v1";
constexpr const char* kEventExposureApiRoot = "/namf-evts/v1";
// TS29518_Namf_AIoT.yaml / TS29518_Namf_MBSBroadcast.yaml / TS29518_Namf_MBSCommunication.yaml /
// TS29518_Namf_MT.yaml own real api roots (ADR-0200), confirmed via each YAML's own `servers:`
// block.
constexpr const char* kAiotApiRoot = "/namf-aiot/v1";
constexpr const char* kMbsBroadcastApiRoot = "/namf-mbs-bc/v1";
constexpr const char* kMbsCommApiRoot = "/namf-mbs-comm/v1";
constexpr const char* kMtApiRoot = "/namf-mt/v1";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018 for
// why NRF's identity is a fixed constant rather than randomly generated per run (any NF other than
// NRF itself needs to know NRF's nfInstanceId in advance to construct a working
// sbi_core::jwt::Verifier, since the `iss` claim on every token NRF issues is NRF's own
// nfInstanceId). This is a fixed protocol-identity constant, not a deployment parameter, so
// ADR-0077 (no hardcoded DB URL/config params -- see below) doesn't apply to it.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// The sbi-core helpers (json_body.hpp): a local copy predated them and lagged behind (no cause,
// ADR-0502).
using sbi_core::http2::parse_json_body;
using sbi_core::http2::parse_multipart_json_body;
using sbi_core::http2::problem_response;

// Runs on a dedicated thread, never on the server's io_context -- libs/sbi-core's http2::Client is
// synchronous (docs/DECISIONS.md ADR-0006, disclosed debt), so driving NRF registration/heartbeat
// from the same io_context that serves inbound Namf_Communication requests would stall the server
// while a heartbeat call is in flight. A dedicated thread with its own Client instance is a
// minimal, disclosed resolution -- not the full curl_multi/Asio integration ADR-0006 names as the
// eventual real fix, which remains future work.
// The thread is a std::jthread that main() stops and joins before it returns, as the UDR's
// (ADR-0757): detached, it could still be inside OpenSSL while the exit handlers freed OpenSSL's
// locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& amf_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port,
                       const json& amf_info,
                       const json& default_subscriptions) { // to notifications of others
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/amf/cert.pem",
        .key_path = CERTS_DIR "/amf/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", amf_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", amf_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        // ADR-0518: advertised_ipv4 resolved to a literal at startup (the NRF requires one).
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        {"amfInfo", amf_info}, // ADR-0903: another AMF finds this one by its GUAMI
    };
    if (!default_subscriptions.empty()) {
        profile["defaultNotificationSubscriptions"] = default_subscriptions;
    }
    // Every service with routes here (the NRF grants a token only for a service in the list), with
    // info.version of its YAML (ADR-0883).
    using Service = std::array<const char*, 3>;
    for (const auto& [name, version, full] : {Service{"namf-aiot", "v1", "1.0.0"},
                                              Service{"namf-comm", "v1", "1.4.1"},
                                              Service{"namf-evts", "v1", "1.4.1"},
                                              Service{"namf-loc", "v1", "1.4.0"},
                                              Service{"namf-mbs-bc", "v1", "1.2.0"},
                                              Service{"namf-mbs-comm", "v1", "1.2.0"},
                                              Service{"namf-mt", "v1", "1.4.0"}}) {
        profile["nfServices"].push_back(
            sbi_core::nrf::service_entry(name, version, full, profile_ipv4, port));
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + amf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();

        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("amf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("amf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = amf_instance_id,
                                   .profile = profile,
                                   .log_name = "amf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

// ADR-0479: operator-supplied NAS algorithm providers (e.g. a locally built 128-EEA1/EIA1 library).
// Fail closed: a provider that fails any loader gate is logged and ignored, never partially used.
// NOTE: loading is all this does. Since ADR-0864 the AMF runs 128-NEA1/128-NIA1 from aka_crypto; a
// loaded provider is NOT used for NAS messages.
static std::vector<std::unique_ptr<nas_alg_provider::Provider>>
load_nas_alg_providers(const nlohmann::json& config) {
    std::vector<std::unique_ptr<nas_alg_provider::Provider>> out;
    if (!config.contains("nas_security") || !config.at("nas_security").contains("alg_providers")) {
        return out;
    }
    for (const auto& entry : config.at("nas_security").at("alg_providers")) {
        nas_alg_provider::ProviderConfig pc{
            entry.value("path", ""), entry.value("sha256", ""), entry.value("vectors", "")};
        auto loaded = nas_alg_provider::load(pc);
        if (!loaded) {
            spdlog::error("amf: NAS algorithm provider {} NOT loaded: {}", pc.path, loaded.error());
            continue;
        }
        spdlog::info("amf: NAS algorithm provider loaded: id={} package={} algorithms=0x{:x} "
                     "selftest_passed={}",
                     (*loaded)->provider_id(),
                     (*loaded)->package_id(),
                     (*loaded)->algorithms(),
                     (*loaded)->selftest_passed());
        out.push_back(std::move(*loaded));
    }
    return out;
}

int main() {
    sbi_core::init_logging("amf");
    sbi_core::init_tracing("amf");

    // ADR-0077 (user-directed, mandatory, project-wide): no DB URL/connection/deployment
    // parameter may be a hardcoded literal default in source -- real values live in the
    // checked-in config/amf.json, with an env var override per key still available for
    // deployment-time substitution (e.g. AMF_REDIS_URL, matching every other NF's own existing
    // override convention).
    const auto config = nf_config::load("amf", CONFIG_DIR);
    const auto nas_alg_providers = load_nas_alg_providers(config);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "AMF_NRF_BASE_URL");
    auto redis_url = nf_config::require<std::string>(config, "redis_url", "AMF_REDIS_URL");
    // docs/DECISIONS.md ADR-0444: "single" (default, byte-identical behaviour, ADR-0443's own
    // precedent) or "cluster" -- a real Valkey Cluster, seeded from redis_url, routed by
    // nf_config::RedisRouter (promoted from UDSF's own store.hpp, ADR-0443).
    const auto redis_mode =
        nf_config::optional<std::string>(config, "redis_mode", "AMF_REDIS_MODE").value_or("single");
    if (redis_mode != "single" && redis_mode != "cluster") {
        spdlog::critical("amf: redis_mode must be \"single\" or \"cluster\", got \"{}\"",
                         redis_mode);
        return 1;
    }
    const auto ngap_bind_address = nf_config::require<std::string>(config, "ngap_bind_address");
    const auto ngap_bind_port = nf_config::require<std::uint16_t>(config, "ngap_bind_port");
    // Real, disclosed lab AMF identity (TS 24.501 §9.11.3.4's own 5G-GUTI structure) -- MUST
    // match ngap_task.cpp's own build_ng_setup_response, which broadcasts this same AMF
    // Region/Set/Pointer to the gNB via NGSetupResponse's own GUAMI (docs/DECISIONS.md ADR-0076).
    // Task #109 (ADR-0273): AMF's peer NF base URLs, previously compile-time literals in
    // ngap_task.cpp/ngap_handover.cpp. Env overrides follow nf_config's existing per-key
    // convention, which is what lets a deployment (or a test) point this AMF at a different SMF
    // without a rebuild.
    amf::ngap::PeerEndpoints peers;
    peers.ausf_base = nf_config::require<std::string>(config, "ausf_base_url", "AMF_AUSF_BASE_URL");
    peers.pcf_base = nf_config::require<std::string>(config, "pcf_base_url", "AMF_PCF_BASE_URL");
    peers.smf_base = nf_config::require<std::string>(config, "smf_base_url", "AMF_SMF_BASE_URL");
    peers.nsacf_base =
        nf_config::require<std::string>(config, "nsacf_base_url", "AMF_NSACF_BASE_URL");
    peers.smsf_base = nf_config::require<std::string>(config, "smsf_base_url", "AMF_SMSF_BASE_URL");
    // AMF's own advertised address. The HOST comes from config (`advertised_ipv4`), the PORT is
    // reused from `port` rather than given a key of its own -- a separate self-port key would have
    // to be hand-synced with the listener's, which is the drift this task removes. The same
    // `advertised_ipv4` feeds the NRF profile's ipv4Addresses below, so the address AMF publishes
    // to NRF and the one it puts in its own callback URIs cannot disagree.
    const auto advertised_ipv4 =
        nf_config::require<std::string>(config, "advertised_ipv4", "AMF_ADVERTISED_IPV4");
    // ADR-0518: what the NFProfile registers (ipv4Addresses), as a literal the NRF accepts.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die("amf", advertised_ipv4, nrf_base);
    // ADR-1040: a certificate names a host, seldom an address. Empty: the advertised address.
    peers.self_base =
        nf_config::optional<std::string>(config, "self_base_url", "AMF_SELF_BASE_URL").value_or("");
    if (peers.self_base.empty()) {
        peers.self_base = "https://" + advertised_ipv4 + ":" + std::to_string(port);
    }
    // ADR-0818: off unless the operator has an IMS voice network behind the IMS DNN.
    if (config.contains("nas_security")) {
        const auto& nas_security = config.at("nas_security");
        const auto parsed = amf::parse_nas_algorithm_priority(
            nas_security.value("ciphering_priority",
                               std::vector<std::string>{"128-NEA2", "128-NEA1"}),
            nas_security.value("integrity_priority",
                               std::vector<std::string>{"128-NIA2", "128-NIA1"}));
        if (!parsed.has_value()) {
            spdlog::critical("amf: nas_security.{}", parsed.error());
            return 1;
        }
        peers.nas_algorithm_priority = *parsed;
    }
    peers.ims_voice_over_ps_3gpp =
        nf_config::optional<bool>(config, "ims_voice_over_ps_3gpp", "AMF_IMS_VOICE_OVER_PS_3GPP")
            .value_or(false);

    const auto amf_region_id = nf_config::require<std::uint8_t>(config, "amf_region_id");
    const auto amf_set_id = nf_config::require<std::uint16_t>(config, "amf_set_id");
    const auto amf_pointer = nf_config::require<std::uint8_t>(config, "amf_pointer");

    sbi_core::init_metrics(metrics_bind_address);

    const std::string amf_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("amf: starting, nfInstanceId={}", amf_instance_id);

    // ADR-0870: how the SMF of a PDU session is found (TS 23.502 4.3.2.2.3.2).
    const auto smf_selection =
        nf_config::optional<std::string>(config, "smf_selection", "AMF_SMF_SELECTION")
            .value_or("configured");
    peers.amf_instance_id = amf_instance_id;
    if (smf_selection == "nrf") {
        peers.smf_selector = std::make_shared<amf::SmfSelector>(
            amf::SmfSelector::Settings{
                .nrf_base = nrf_base,
                .nssf_base =
                    nf_config::optional<std::string>(config, "nssf_base_url", "AMF_NSSF_BASE_URL")
                        .value_or(""),
                .amf_instance_id = amf_instance_id},
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/amf/cert.pem",
                .key_path = CERTS_DIR "/amf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    } else if (smf_selection != "configured") {
        spdlog::critical("amf: smf_selection must be \"configured\" or \"nrf\", got \"{}\"",
                         smf_selection);
        return 1;
    }

    // ADR-0871: the slices this AMF serves, and who may use them (TS 23.501 5.15.5.2.1).
    peers.supported_slices = std::make_shared<mns::Live<amf::Nssai>>(amf::nssai_from_json(
        config.value("supported_slices", json::array({json{{"sst", 1}, {"sd", "000001"}}}))));
    // ADR-0877: a resource limit, not a 3GPP value.
    peers.ngap_workers =
        static_cast<std::size_t>(std::clamp(config.value("ngap_workers", 64), 1, 1024));
    // ADR-0882: the source gNB's UE context after a handover.
    const auto source_release =
        config.value("handover", json::object()).value("source_release_milliseconds", 2000);
    if (source_release < 0 || source_release > 60000) {
        spdlog::critical("amf: handover.source_release_milliseconds must be 0 to 60000");
        return 1;
    }
    peers.handover_source_release = std::chrono::milliseconds(source_release);
    peers.default_dnn =
        nf_config::optional<std::string>(config, "default_dnn", "AMF_DEFAULT_DNN").value_or("");
    if (peers.supported_slices->now()->empty()) {
        spdlog::critical("amf: supported_slices names no valid S-NSSAI");
        return 1;
    }
    const auto slice_admission =
        nf_config::optional<std::string>(config, "slice_admission", "AMF_SLICE_ADMISSION")
            .value_or("subscription");
    if (slice_admission == "subscription") {
        peers.slice_subscriptions = std::make_shared<amf::SliceSubscriptions>(
            nf_config::require<std::string>(config, "udm_base_url", "AMF_UDM_BASE_URL"),
            nrf_base,
            amf_instance_id,
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/amf/cert.pem",
                .key_path = CERTS_DIR "/amf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    } else if (slice_admission != "all") {
        spdlog::critical("amf: slice_admission must be \"subscription\" or \"all\", got \"{}\"",
                         slice_admission);
        return 1;
    }

    // ADR-0907: TS 23.501 5.15.10, N58.
    const auto slice_authentication =
        amf::parse_slice_authentication(config.value("slice_authentication", json::object()));
    if (!slice_authentication.has_value()) {
        spdlog::critical("amf: slice_authentication: {}", slice_authentication.error());
        return 1;
    }
    if (slice_authentication->enabled && peers.slice_subscriptions != nullptr) {
        peers.slice_authentication = std::make_shared<amf::SliceAuthentication>(
            *slice_authentication,
            nf_config::require<std::string>(config, "nssaaf_base_url", "AMF_NSSAAF_BASE_URL"),
            nrf_base,
            amf_instance_id,
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/amf/cert.pem",
                .key_path = CERTS_DIR "/amf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    }

    // UUAA-MM, TS 23.256 5.2.2.
    const auto uuaa = amf::parse_uuaa(config.value("uas", json::object()));
    if (!uuaa.has_value()) {
        spdlog::critical("amf: uas: {}", uuaa.error());
        return 1;
    }
    peers.uuaa = *uuaa;
    if (uuaa->enabled) {
        if (peers.slice_subscriptions == nullptr) {
            spdlog::critical("amf: uas needs slice_admission \"subscription\": the UDM knows which "
                             "UE is a drone");
            return 1;
        }
        peers.uav_authentication = std::make_shared<uas::UavAuthentication>(
            nf_config::require<std::string>(config, "nef_base_url", "AMF_NEF_BASE_URL"),
            nrf_base,
            amf_instance_id,
            "AMF",
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/amf/cert.pem",
                .key_path = CERTS_DIR "/amf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            },
            uuaa->timeout);
    }

    // ADR-0909: TS 23.501 5.4.4.1a, N55.
    const auto radio_capability_ids =
        amf::parse_radio_capability_ids(config.value("radio_capability_ids", json::object()));
    if (!radio_capability_ids.has_value()) {
        spdlog::critical("amf: radio_capability_ids: {}", radio_capability_ids.error());
        return 1;
    }
    if (radio_capability_ids->enabled) {
        peers.radio_capabilities = std::make_shared<amf::RadioCapabilities>(
            *radio_capability_ids,
            nf_config::require<std::string>(config, "ucmf_base_url", "AMF_UCMF_BASE_URL"),
            nrf_base,
            amf_instance_id,
            peers.self_base + kRadioCapabilityIdsPath,
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/amf/cert.pem",
                .key_path = CERTS_DIR "/amf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    }

    // ADR-0894: TS 23.502 4.2.2.2.2 step 12.
    const auto equipment_check =
        amf::parse_equipment_check(config.value("equipment_check", json::object()));
    if (!equipment_check.has_value()) {
        spdlog::critical("amf: equipment_check: {}", equipment_check.error());
        return 1;
    }
    if (equipment_check->enabled) {
        peers.equipment_check = std::make_shared<amf::EquipmentCheck>(
            *equipment_check,
            nf_config::require<std::string>(config, "eir_base_url", "AMF_EIR_BASE_URL"),
            nrf_base,
            amf_instance_id,
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/amf/cert.pem",
                .key_path = CERTS_DIR "/amf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    }

    // ADR-0895: TS 32.256 5.2.2.2, N41 and N42.
    const auto registration_charging =
        amf::parse_registration_charging(config.value("registration_charging", json::object()));
    if (!registration_charging.has_value()) {
        spdlog::critical("amf: registration_charging: {}", registration_charging.error());
        return 1;
    }
    if (registration_charging->enabled) {
        peers.registration_charging = std::make_shared<amf::RegistrationCharging>(
            *registration_charging,
            amf::AmfIdentity{.instance_id = amf_instance_id,
                             .mcc = amf::ngap::kOwnMcc,
                             .mnc = amf::ngap::kOwnMnc,
                             .region_id = amf_region_id,
                             .set_id = amf_set_id,
                             .pointer = amf_pointer},
            nrf_base,
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/amf/cert.pem",
                .key_path = CERTS_DIR "/amf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    }

    // ADR-0896: TS 23.502 4.2.2.2.2 step 14a, N8.
    const auto udm_registration =
        amf::parse_udm_registration(config.value("udm_registration", json::object()));
    if (!udm_registration.has_value()) {
        spdlog::critical("amf: udm_registration: {}", udm_registration.error());
        return 1;
    }
    const amf::Guami own_guami{
        amf::ngap::kOwnMcc, amf::ngap::kOwnMnc, amf_region_id, amf_set_id, amf_pointer};
    const auto context_transfer =
        amf::parse_context_transfer(config.value("context_transfer", json::object()));
    if (!context_transfer.has_value()) {
        spdlog::critical("amf: context_transfer: {}", context_transfer.error());
        return 1;
    }
    if (context_transfer->enabled) {
        peers.old_amf = std::make_shared<amf::OldAmf>(*context_transfer,
                                                      nrf_base,
                                                      sbi_core::http2::TlsConfig{
                                                          .cert_path = CERTS_DIR "/amf/cert.pem",
                                                          .key_path = CERTS_DIR "/amf/key.pem",
                                                          .ca_path = CERTS_DIR "/ca/ca.crt",
                                                      });
    }
    if (udm_registration->enabled) {
        peers.udm_registration = std::make_shared<amf::UdmRegistration>(
            *udm_registration,
            nf_config::require<std::string>(config, "udm_base_url", "AMF_UDM_BASE_URL"),
            nrf_base,
            amf_instance_id,
            amf::guami_json(
                amf::ngap::kOwnMcc, amf::ngap::kOwnMnc, amf_region_id, amf_set_id, amf_pointer),
            peers.ims_voice_over_ps_3gpp,
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/amf/cert.pem",
                .key_path = CERTS_DIR "/amf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    }

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/amf/cert.pem",
        .key_path = CERTS_DIR "/amf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100/ADR-0075): real, persistent NAS
    // security context -- see ue_security_context_store.hpp's own header for why this was a
    // real, load-bearing prerequisite for ServiceRequest support. Same real, fail-fast PING
    // discipline every other NF's own Redis connection already uses (e.g. CHF's own).
    //
    // docs/DECISIONS.md ADR-0444: cluster mode sizes its own connection pool explicitly --
    // ConnectionPoolOptions::size defaults to 1 in the library (ADR-0443's own finding), which
    // would serialise a whole shard's traffic through one connection if left unset. Single mode is
    // deliberately left untouched (no pool_size ever appended) so its behaviour is byte-identical
    // to before this ADR -- this NF's own existing single-node deployments never asked for a
    // sized pool, and this ADR does not retroactively decide that for them.
    std::optional<nf_config::RedisRouter> redis_router_opt;
    if (redis_mode == "cluster") {
        const auto redis_pool_size =
            nf_config::optional<int>(config, "redis_pool_size", "AMF_REDIS_POOL_SIZE").value_or(8);
        redis_url += (redis_url.find('?') == std::string::npos ? "?" : "&") +
                     std::string("pool_size=") + std::to_string(redis_pool_size);
        redis_router_opt.emplace(nf_config::connect_redis_cluster_or_die(
            redis_url, "amf", nf_config::redis_auth(config, "AMF")));
    } else {
        redis_router_opt.emplace(nf_config::connect_redis_or_die(
            redis_url, "amf", nf_config::redis_auth(config, "AMF")));
    }
    nf_config::RedisRouter& redis_router = *redis_router_opt;
    // ADR-0873: the UE contexts and the subscriptions stay in Valkey too, so an AMF that starts
    // again knows its UEs, their PDU sessions and who wants to hear of them.
    const bool keep_ue_contexts =
        nf_config::optional<bool>(config, "keep_ue_contexts", "AMF_KEEP_UE_CONTEXTS")
            .value_or(true);
    nf_config::NfState state(
        keep_ue_contexts ? redis_router_opt : std::nullopt,
        nf_config::optional<std::string>(config, "state_name", "AMF_STATE_NAME").value_or("amf"));
    amf::UeContextStore ue_contexts(state.map("ue-contexts"));
    spdlog::info("amf: {} UE context(s) restored", ue_contexts.size());
    amf::UeSecurityContextStore ue_security_contexts(redis_router);
    amf::ngap::NgapUeRegistry ue_ngap_registry(
        [&ue_security_contexts, &peers](std::uint32_t tmsi, std::uint32_t next) {
            try {
                ue_security_contexts.advance_downlink_count(tmsi, next);
                if (peers.context_backup != nullptr) {
                    if (const auto ue = ue_security_contexts.get(tmsi)) {
                        peers.context_backup->changed(ue->supi);
                    }
                }
            } catch (const std::exception& e) {
                spdlog::error(
                    "amf: downlink NAS COUNT of 5G-TMSI {:08x} not saved: {}", tmsi, e.what());
            }
        });
    // ADR-0962: what an SMF has not confirmed yet is released again, with a connection of its own.
    struct ToSmf {
        sbi_core::http2::Client client;
        sbi_core::OAuth2Client oauth;
        ToSmf(const std::string& nrf, const std::string& instance_id)
            : client(sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/amf/cert.pem",
                                                .key_path = CERTS_DIR "/amf/key.pem",
                                                .ca_path = CERTS_DIR "/ca/ca.crt"}),
              oauth(client, nrf + "/oauth2/token", instance_id, "nsmf-pdusession", "SMF") {}
    };
    peers.session_releases = std::make_shared<amf::SessionReleases>(
        [smf = std::make_shared<ToSmf>(nrf_base, amf_instance_id)](const std::string& uri,
                                                                   bool i_smf_only) {
            return amf::ngap::send_sm_context_release(smf->client, smf->oauth, uri, i_smf_only);
        },
        state.map("session-releases"));
    // ADR-0960. After a restart no phone has a connection: each has its whole time again.
    const auto reachability = amf::parse_reachability(config.value("reachability", json::object()));
    if (!reachability.has_value()) {
        spdlog::critical("amf: reachability: {}", reachability.error());
        return 1;
    }
    if (reachability->enabled) {
        peers.idle_phones = std::make_shared<amf::IdlePhones>(*reachability);
        peers.t3512 = amf::gprs_timer_3(reachability->t3512);
        ue_contexts.for_each([&](const std::string& supi, const json& context) {
            if (context.contains("registration")) {
                const bool non_3gpp = context.at("registration").value("access", "") ==
                                      amf::sbi_name(amf::Access::NonThreeGpp);
                peers.idle_phones->lost_connection(supi,
                                                   non_3gpp ? amf::Access::NonThreeGpp
                                                            : amf::Access::ThreeGpp,
                                                   amf::IdlePhones::Clock::now());
            }
        });
        ue_ngap_registry.watch_idle(peers.idle_phones);
    }
    // ADR-0998: the PCFs that want to hear of a UE's connection.
    peers.ue_policy_reports =
        std::make_shared<amf::UePolicyReports>(peers.pcf_base,
                                               nrf_base,
                                               amf_instance_id,
                                               sbi_core::http2::TlsConfig{
                                                   .cert_path = CERTS_DIR "/amf/cert.pem",
                                                   .key_path = CERTS_DIR "/amf/key.pem",
                                                   .ca_path = CERTS_DIR "/ca/ca.crt",
                                               });
    ue_contexts.for_each([&](const std::string& supi, const json& context) {
        const auto registration = context.value("registration", json::object());
        if (registration.value(amf::kWantsConnectionState, false)) {
            peers.ue_policy_reports->set(supi, registration.value("uePolAssoId", ""), true);
        }
    });
    ue_ngap_registry.watch_idle(peers.ue_policy_reports);
    // ADR-0905, N18: a copy of each registered UE's context in the UDSF, for the AMFs of the set.
    const auto context_backup =
        amf::parse_context_backup(config.value("context_backup", json::object()));
    if (!context_backup.has_value()) {
        spdlog::critical("amf: context_backup: {}", context_backup.error());
        return 1;
    }
    std::optional<amf::UeContextBackup> backup; // ends before the stores it reads
    if (context_backup->enabled) {
        const auto& file = context_backup->kek_file;
        std::ifstream in(file.starts_with("/") ? file : CERTS_DIR "/" + file);
        std::string digits;
        in >> digits;
        const auto kek = aka_crypto::from_hex<32>(digits);
        if (!kek.has_value()) {
            spdlog::critical("amf: context_backup: {} is missing or not 64 hexadecimal digits",
                             file);
            return 1;
        }
        const auto look = [&](const std::string& supi) {
            amf::UeContextBackup::Now now;
            const auto known = ue_contexts.get(supi);
            now.registered = known.has_value();
            const auto tmsi = json::json_pointer("/registration/tmsi");
            if (!known.has_value() || !known->contains(tmsi)) {
                return now;
            }
            const auto id = known->at(tmsi).get<std::uint32_t>();
            if (const auto security = ue_security_contexts.get(id)) {
                now.copy = amf::UeCopy{.guti_id = amf::ue_context_id(own_guami, id),
                                       .ue_context = amf::ue_context_for_transfer(
                                           *security,
                                           security->uplink_count,
                                           security->downlink_count,
                                           *known,
                                           peers.smf_base + amf::ngap::kSmContextsPath)};
            }
            return now;
        };
        backup.emplace(*context_backup,
                       *kek,
                       amf::ue_context_id(own_guami, 0),
                       sbi_core::http2::TlsConfig{
                           .cert_path = CERTS_DIR "/amf/cert.pem",
                           .key_path = CERTS_DIR "/amf/key.pem",
                           .ca_path = CERTS_DIR "/ca/ca.crt",
                       },
                       look);
        peers.context_backup = &*backup;
        ue_contexts.on_change([&backup](const std::string& supi) {
            if (supi.starts_with("imsi-") || supi.starts_with("nai-")) {
                backup->changed(supi);
            }
        });
    }
    // ADR-0930, N26.
    const auto n26_settings = amf::parse_n26(config.value("n26", json::object()));
    if (!n26_settings.has_value()) {
        spdlog::critical("amf: n26: {}", n26_settings.error());
        return 1;
    }
    std::optional<amf::N26> n26; // ends before the stores it reads
    if (n26_settings->enabled()) {
        const auto own = amf::mme_id_of(amf_region_id, amf_set_id, amf_pointer);
        const auto plmn = amf::plmn_octets(amf::ngap::kOwnMcc, amf::ngap::kOwnMnc);
        // The UE's current registration, by the GUTI that is mapped from its 5G-GUTI.
        const auto of_guti =
            [&ue_security_contexts, &ue_contexts, own, plmn](const gtpv2c::Guti& guti)
            -> std::optional<std::pair<amf::UeSecurityContext, json>> {
            if (guti.plmn != plmn || amf::MmeId{guti.mme_group_id, guti.mme_code} != own) {
                return std::nullopt;
            }
            auto security = ue_security_contexts.get(guti.m_tmsi);
            const auto known = security ? ue_contexts.get(security->supi) : std::nullopt;
            const auto registration =
                known ? known->value("registration", json::object()) : json::object();
            if (registration.value("tmsi", std::uint32_t{0}) != guti.m_tmsi ||
                !registration.contains("id") || security->access != amf::Access::ThreeGpp) {
                return std::nullopt;
            }
            return std::pair(std::move(*security), registration);
        };
        const auto give = [&ue_security_contexts, &ue_ngap_registry, of_guti](
                              const gtpv2c::Guti& guti, const gtpv2c::CompleteRequest& request)
            -> tl::expected<amf::N26::Phone, gtpv2c::Cause> {
            auto ue = of_guti(guti);
            if (!ue.has_value() || !ue->first.supi.starts_with("imsi-")) {
                return tl::make_unexpected(gtpv2c::Cause::ImsiNotKnown);
            }
            auto& security = ue->first;
            const auto count = amf::nas::verify_eps_request(
                amf::nas_int_key(security.kamf, security.nas_algorithms, security.access),
                security.uplink_count,
                security.ngksi,
                request.attach,
                request.nas);
            if (!count.has_value()) {
                return tl::make_unexpected(gtpv2c::Cause::UserAuthenticationFailed);
            }
            if (!security.eps_algorithms.has_value()) {
                return tl::make_unexpected(gtpv2c::Cause::RequestRejected); // it has no way to 4G
            }
            ue_security_contexts.advance_uplink_count(guti.m_tmsi, *count + 1);
            security.downlink_count =
                std::max(security.downlink_count,
                         ue_ngap_registry.next_downlink_count(security.supi).value_or(0));
            return amf::N26::Phone{security.supi.substr(5),
                                   amf::mapped_eps_context(security, *count)};
        };
        const auto moved = [of_guti](const gtpv2c::Guti& guti) {
            if (const auto ue = of_guti(guti)) {
                spdlog::info("amf: SUPI {} is in 4G now", ue->first.supi);
                amf::ngap::registration_moved(ue->first.supi,
                                              ue->second.at("id").get<std::string>());
            }
        };
        try {
            n26.emplace(*n26_settings, plmn, amf::N26::Callbacks{give, moved});
        } catch (const std::exception& e) {
            spdlog::critical("amf: {}", e.what());
            return 1;
        }
        peers.n26 = &*n26;
        spdlog::info("amf: N26 on UDP port {}, {} MME(s)", n26->port(), n26_settings->mmes.size());
    }
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0090): real cross-association
    // amf_ue_ngap_id -> tmsi index -- see amf_ue_id_index_store.hpp's own header for why
    // PathSwitchRequest needs it. Shares the same Redis connection(s) as ue_security_contexts
    // above (RedisRouter wraps the same shared_ptr<Redis>/shared_ptr<RedisCluster> either way).
    amf::AmfUeIdIndexStore amf_ue_id_index(redis_router);
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100, ADR-0095): real cross-association
    // relay registry a genuine N2-based handover needs -- see gnb_association_registry.hpp's own
    // header for why. In-process only (no Redis backing), matching NgapUeRegistry's own scope:
    // both hold live, non-owning references into associations' own stack frames, meaningless
    // across a restart.
    amf::ngap::GnbAssociationRegistry gnb_associations;
    // ADR-0656: paging a CM-IDLE UE for an N1N2MessageTransfer (TS 23.502 4.2.3.3). T3513 is
    // "network dependent" (TS 24.501 V19.8.0 table 10.3.1), so it is the optional config key
    // paging_t3513_seconds (AMF_PAGING_T3513_SECONDS), 5 s when absent. One paging attempt per
    // timer: the network "may reinitiate paging" on expiry (5.6.2.2.1) and this AMF does not.
    // At most kPagingCapacity transfers wait at once (REVIEW-5ae0ef1 SUS-02).
    constexpr std::size_t kPagingCapacity = 4096;
    const auto paging_t3513_seconds =
        nf_config::optional<int>(config, "paging_t3513_seconds", "AMF_PAGING_T3513_SECONDS")
            .value_or(5);
    if (paging_t3513_seconds < 1 || paging_t3513_seconds > 600) {
        spdlog::critical("amf: paging_t3513_seconds must be 1..600, got {}", paging_t3513_seconds);
        return 1;
    }
    const std::chrono::seconds paging_t3513(paging_t3513_seconds);
    amf::paging::PagingStore paging_store(kPagingCapacity);
    amf::ngap::set_paging_store(&paging_store);
    // ADR-0665: InitialContextSetup outcomes, by result. A project counter, not a TS 28.552 one.
    static auto ics_counter = sbi_core::get_meter("amf")->CreateUInt64Counter(
        "amf_ngap_initial_context_setup_total",
        "NGAP InitialContextSetup outcomes from the gNB, by result (response or failure)");
    // Static: the NGAP thread may still report an outcome while main unwinds at shutdown.
    amf::ngap::set_initial_context_setup_hook(
        [](bool ok) { ics_counter->Add(1, {{"result", ok ? "response" : "failure"}}); });
    // TS 23.502 4.2.3.3 step 5 / TS 29.518 5.2.2.3.2: on T3513 expiry the consumer that gave
    // n1n2FailureTxfNotifURI gets an N1N2MsgTxfrFailureNotification, cause UE_NOT_RESPONDING,
    // n1n2MsgDataUri the Location URI of the 202. No access token: notifications are exempt (TS
    // 33.501 13.4.1.0). Declared after paging_store, so it is joined before the store goes away.
    std::jthread paging_supervisor([&paging_store](std::stop_token st) {
        sbi_core::http2::Client client(sbi_core::http2::TlsConfig{
            .cert_path = CERTS_DIR "/amf/cert.pem",
            .key_path = CERTS_DIR "/amf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
        });
        while (!st.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            for (auto& [supi, pending] :
                 paging_store.take_expired(std::chrono::steady_clock::now())) {
                spdlog::warn("amf-paging: T3513 expired, SUPI {} did not answer paging for {}",
                             supi,
                             pending.location);
                if (!pending.failure_notify_uri.has_value()) {
                    continue;
                }
                sbi_gen::N1N2MsgTxfrFailureNotification notification;
                notification.cause.value = sbi_gen::N1N2MessageTransferCause::UE_NOT_RESPONDING;
                notification.n1n2MsgDataUri = pending.location;
                sbi_core::http2::ClientRequest req;
                req.method = "POST";
                req.url = *pending.failure_notify_uri;
                req.headers.emplace(sbi_core::headers::kCallback,
                                    "Namf_Communication_onN1N2TransferFailure");
                req.headers.emplace("content-type", "application/json");
                req.body = json(notification).dump();
                const auto resp = client.send(req);
                if (!resp.has_value()) {
                    spdlog::warn("amf-paging: N1N2 transfer failure notification to {} failed: {}",
                                 req.url,
                                 resp.error());
                }
            }
        }
    });
    amf::UeN1N2SubscriptionStore ue_n1n2_subs("n1n2sub-");
    amf::NonUeN2SubscriptionStore non_ue_n2_subs("nonuen2sub-");
    amf::WarningRelay warnings(gnb_associations, // ADR-0910
                               non_ue_n2_subs,
                               {.cert_path = CERTS_DIR "/amf/cert.pem",
                                .key_path = CERTS_DIR "/amf/key.pem",
                                .ca_path = CERTS_DIR "/ca/ca.crt",
                                .verify = {}});
    peers.warnings = &warnings;
    std::optional<amf::BroadcastRelay> broadcasts; // ADR-1096
    try {
        broadcasts.emplace(
            gnb_associations,
            amf::BroadcastRelay::Settings{
                .first_answer = std::chrono::milliseconds(
                    nf_config::require<std::uint32_t>(config, "broadcast_first_answer_ms")),
                .most = nf_config::require<std::size_t>(config, "broadcast_max_sessions")},
            state.map("broadcast-contexts"),
            sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/amf/cert.pem",
                                       .key_path = CERTS_DIR "/amf/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt",
                                       .verify = {}});
    } catch (const std::exception& e) {
        spdlog::critical("amf: the broadcast sessions cannot be read: {}", e.what());
        return 1;
    }
    peers.broadcasts = &*broadcasts;
    const auto most_aiot_sessions = nf_config::require<std::size_t>(config, "aiot_max_sessions");
    amf::AiotRelay aiot(gnb_associations, // ADR-0980
                        most_aiot_sessions,
                        {.cert_path = CERTS_DIR "/amf/cert.pem",
                         .key_path = CERTS_DIR "/amf/key.pem",
                         .ca_path = CERTS_DIR "/ca/ca.crt",
                         .verify = {}});
    peers.aiot = &aiot;
    peers.n1n2_subscriptions = &ue_n1n2_subs;
    // ADR-0932: the slices of the tracking areas, for the NSSF (N22).
    const auto nssf_slices = amf::parse_nssf_slices(config.value("nssf_slices", json::object()));
    if (!nssf_slices.has_value()) {
        spdlog::critical("amf: nssf_slices: {}", nssf_slices.error());
        return 1;
    }
    std::optional<amf::SliceAvailability> slice_availability;
    if (nssf_slices->report_availability) {
        const auto nssf_base =
            nf_config::require<std::string>(config, "nssf_base_url", "AMF_NSSF_BASE_URL");
        slice_availability.emplace(
            nssf_base,
            amf_instance_id,
            nssf_slices->refresh,
            [&gnb_associations,
             supported = peers.supported_slices,
             set = amf::amf_set_name(
                 amf::ngap::kOwnMcc, amf::ngap::kOwnMnc, amf_region_id, amf_set_id)] {
                return amf::availability_info(gnb_associations.areas(), *supported->now(), set);
            },
            sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/amf/cert.pem",
                                       .key_path = CERTS_DIR "/amf/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt",
                                       .verify = {}});
        peers.slice_availability = &*slice_availability;
    }
    // ADR-0933: UEs that need a slice of another AMF, both ways.
    amf::UeArrivals ue_arrivals;
    std::optional<amf::AmfReallocation> reallocation;
    if (nssf_slices->ask_at_registration) {
        reallocation.emplace(
            nf_config::require<std::string>(config, "nssf_base_url", "AMF_NSSF_BASE_URL"),
            nrf_base,
            amf_instance_id,
            amf::amf_set_name(amf::ngap::kOwnMcc, amf::ngap::kOwnMnc, amf_region_id, amf_set_id),
            sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/amf/cert.pem",
                                       .key_path = CERTS_DIR "/amf/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt",
                                       .verify = {}});
        peers.reallocation = &*reallocation;
        peers.arrivals = &ue_arrivals;
    }
    peers.amf_name = config.value("amf_name", peers.amf_name);
    if (peers.amf_name.empty() || peers.amf_name.size() > 150) { // TS 38.413 9.3.3.21
        spdlog::critical("amf: amf_name must have 1 to 150 characters");
        return 1;
    }
    amf::AmfStatusSubscriptionStore amf_status_subs(
        "amfstatussub-", state.map("status-subscriptions"), state.first_id());
    // ADR-0199: Namf_EventExposure's two real, separate resource families -- see subscriptions.hpp.
    amf::UeLocations ue_locations;   // ADR-0899
    amf::AreaPresence area_presence; // ADR-0921
    amf::AmfEventSubscriptionStore amf_event_subs(
        "evtsub-", state.map("event-subscriptions"), state.first_id());
    amf::AmfEventSubscriptionStore amf_set_event_subs(
        "setsub-", state.map("event-set-subscriptions"), state.first_id());

    auto meter = sbi_core::get_meter("amf");
    auto release_counter =
        meter->CreateUInt64Counter("amf_release_ue_context_total", "Total ReleaseUEContext calls");
    auto ebi_counter =
        meter->CreateUInt64Counter("amf_ebi_assignment_total", "Total EBIAssignment calls");
    auto transfer_counter = meter->CreateUInt64Counter("amf_ue_context_transfer_total",
                                                       "Total UEContextTransfer calls");
    auto reg_status_counter = meter->CreateUInt64Counter("amf_registration_status_update_total",
                                                         "Total RegistrationStatusUpdate calls");
    auto n1n2_counter = meter->CreateUInt64Counter("amf_n1n2_message_transfer_total",
                                                   "Total N1N2MessageTransfer calls");
    auto non_ue_n2_counter = meter->CreateUInt64Counter("amf_non_ue_n2_message_transfer_total",
                                                        "Total NonUeN2MessageTransfer calls");
    auto create_counter =
        meter->CreateUInt64Counter("amf_create_ue_context_total", "Total CreateUEContext calls");
    auto relocate_counter = meter->CreateUInt64Counter("amf_relocate_ue_context_total",
                                                       "Total RelocateUEContext calls");
    auto cancel_relocate_counter = meter->CreateUInt64Counter(
        "amf_cancel_relocate_ue_context_total", "Total CancelRelocateUEContext calls");
    // ADR-0199: Namf_Location + Namf_EventExposure counters.
    auto provide_pos_info_counter = meter->CreateUInt64Counter(
        "amf_provide_positioning_info_total", "Total ProvidePositioningInfo calls");
    auto provide_loc_info_counter = meter->CreateUInt64Counter("amf_provide_location_info_total",
                                                               "Total ProvideLocationInfo calls");
    auto cancel_location_counter =
        meter->CreateUInt64Counter("amf_cancel_location_total", "Total CancelLocation calls");
    auto event_subscribe_counter = meter->CreateUInt64Counter(
        "amf_event_exposure_subscribe_total", "Total Namf_EventExposure CreateSubscription calls");
    auto set_event_subscribe_counter = meter->CreateUInt64Counter(
        "amf_set_event_exposure_subscribe_total",
        "Total Namf_EventExposure CreateAMFSetLevelBulkSubscription calls");
    // ADR-0200: Namf_AIoT + Namf_MBSBroadcast + Namf_MBSCommunication + Namf_MT counters.
    auto aiot_message_delivery_counter = meter->CreateUInt64Counter(
        "amf_aiot_message_delivery_total", "Total Namf_AIoT MessageDelivery calls");
    auto mbs_context_create_counter = meter->CreateUInt64Counter(
        "amf_mbs_broadcast_context_create_total", "Total Namf_MBSBroadcast ContextCreate calls");
    auto mbs_context_delete_counter = meter->CreateUInt64Counter(
        "amf_mbs_broadcast_context_delete_total", "Total Namf_MBSBroadcast ContextDelete calls");
    auto mbs_context_update_counter = meter->CreateUInt64Counter(
        "amf_mbs_broadcast_context_update_total", "Total Namf_MBSBroadcast ContextUpdate calls");
    auto mbs_n2_message_transfer_counter = meter->CreateUInt64Counter(
        "amf_mbs_n2_message_transfer_total", "Total Namf_MBSCommunication N2MessageTransfer calls");
    auto mt_domain_selection_counter =
        meter->CreateUInt64Counter("amf_mt_provide_domain_selection_info_total",
                                   "Total Namf_MT Provide Domain Selection Info calls");
    auto mt_enable_reachability_counter = meter->CreateUInt64Counter(
        "amf_mt_enable_ue_reachability_total", "Total Namf_MT EnableUeReachability calls");
    auto mt_enable_group_reachability_counter = meter->CreateUInt64Counter(
        "amf_mt_enable_group_reachability_total", "Total Namf_MT EnableGroupReachability calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service (the
    // namf-* apiName of the route) unless `oauth2_required` is false -- the AMF serves no
    // notification route.
    // ADR-0935: a slice manager reads and changes the slices of this AMF (TS 28.541 5.3.1).
    mns::ManagementSettings management;
    try {
        management =
            mns::parse_management(config.value("management", json::object()), "AmfFunction");
    } catch (const std::exception& e) {
        nf_config::fatal("amf: " + std::string(e.what()));
    }
    const json own_plmn{{"mcc", amf::ngap::kOwnMcc}, {"mnc", amf::ngap::kOwnMnc}};
    const auto use_slices = [&peers, &gnb_associations](amf::Nssai slices) {
        const auto update = amf::ngap::build_amf_configuration_update(slices);
        peers.supported_slices->set(std::move(slices));
        const auto told = gnb_associations.send_to_all(update);
        spdlog::info("amf: AMF CONFIGURATION UPDATE sent to {} gNB(s)", told);
        if (peers.slice_availability != nullptr) {
            peers.slice_availability->changed();
        }
    };
    // ADR-1038: the slices of the operator, without a restart.
    const auto live_slices =
        nf_config::on_change({"supported_slices"}, [&use_slices](const json& settings) {
            const auto list = settings.value("supported_slices", json::array());
            auto slices = amf::nssai_from_json(list);
            if (slices.empty() || slices.size() != list.size() ||
                slices.size() > 1024) { // maxnoofSliceItems
                throw std::runtime_error("supported_slices: 1 to 1024 valid S-NSSAIs");
            }
            spdlog::info("amf: the slices are now {}", amf::to_string(slices));
            use_slices(std::move(slices));
        });
    mns::ManagedFunction managed(
        management.dn,
        "pLMNInfoList",
        [&peers, &own_plmn] {
            json slices = json::array();
            for (const auto& slice : *peers.supported_slices->now()) {
                slices.push_back(amf::to_json(slice));
            }
            return json{{"pLMNInfoList", mns::plmn_info_list(own_plmn, slices)}};
        },
        [&use_slices, &own_plmn](const json& attributes) -> mns::Result<void> {
            const auto list =
                mns::snssais_of(attributes.at("pLMNInfoList"), own_plmn, "pLMNInfoList");
            if (!list.has_value()) {
                return tl::make_unexpected(list.error());
            }
            auto slices = amf::nssai_from_json(json(*list));
            if (slices.empty() || slices.size() != list->size() ||
                slices.size() > 1024) { // maxnoofSliceItems
                return tl::make_unexpected(
                    mns::invalid_value("pLMNInfoList", "1 to 1024 valid S-NSSAIs"));
            }
            spdlog::info("amf: a manager set the slices to {}", amf::to_string(slices));
            use_slices(std::move(slices));
            return {};
        });
    if (!management.managers.empty()) {
        mns::add_prov_routes(server, managed, management.managers, peers.self_base);
    }
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "AMF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = amf_instance_id,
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

    server.add_route("PUT",
                     std::string(kApiRoot) + "/ue-contexts/{ueContextId}",
                     [&ue_contexts, &create_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             parse_multipart_json_body<sbi_gen::UeContextCreateData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto ue_context_id = req.path_params.at("ueContextId");
                         // Disclosed simplification: stores only that a context now exists, not the
                         // source AMF's full UeContextCreateData -- this lab has one AMF and no
                         // real inter-AMF mobility/handover logic, so nothing downstream needs that
                         // detail (see file header).
                         ue_contexts.put(ue_context_id, json{{"ueContextId", ue_context_id}});
                         create_counter->Add(1);

                         // Disclosed simplification: targetToSourceData.ngapData.contentId is a
                         // placeholder, not a reference to any real attached binary part -- no NGAP
                         // stack exists in this build to produce real N2 content for it to point
                         // at.
                         sbi_gen::UeContextCreatedData resp_data;
                         resp_data.ueContext = sbi_gen::UeContext{};
                         resp_data.targetToSourceData.ngapData.contentId = "stub-n2-content";
                         resp_data.pduSessionList = {};
                         json j = resp_data;
                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace(
                             "location", std::string(kApiRoot) + "/ue-contexts/" + ue_context_id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route("POST",
                     std::string(kApiRoot) + "/ue-contexts/{ueContextId}/release",
                     [&ue_contexts, &release_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = parse_json_body<sbi_gen::UEContextRelease>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto ue_context_id = req.path_params.at("ueContextId");
                         if (!ue_contexts.get(ue_context_id).has_value()) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No UE context with id " + ue_context_id,
                                                     "CONTEXT_NOT_FOUND");
                         }
                         ue_contexts.remove(ue_context_id);
                         release_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route("POST",
                     std::string(kApiRoot) + "/ue-contexts/{ueContextId}/assign-ebi",
                     [&ue_contexts, &ebi_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = parse_json_body<sbi_gen::AssignEbiData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto ue_context_id = req.path_params.at("ueContextId");
                         if (!ue_contexts.get(ue_context_id).has_value()) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No UE context with id " + ue_context_id,
                                                     "CONTEXT_NOT_FOUND");
                         }
                         ebi_counter->Add(1);
                         // Disclosed simplification: no real EPS Bearer Id pool -- always reports
                         // zero newly assigned bearers rather than fabricating EBI values with no
                         // real bearer behind them.
                         sbi_gen::AssignedEbiData resp_data;
                         resp_data.pduSessionId = body->pduSessionId;
                         resp_data.assignedEbiList = {};
                         json j = resp_data;
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    // ADR-0903, TS 29.518 5.2.2.2.1.1: another AMF asks for a UE that has come to it. The UE's own
    // REGISTRATION REQUEST, integrity protected, is what permits it.
    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-contexts/{ueContextId}/transfer",
        [&](const sbi_core::http2::Request& req) {
            const auto content_type = req.headers.find("content-type");
            std::vector<sbi_core::multipart::Part> parts;
            if (content_type != req.headers.end() &&
                sbi_core::multipart::is_multipart_related(content_type->second)) {
                parts = sbi_core::multipart::parse(content_type->second, req.body)
                            .value_or(std::vector<sbi_core::multipart::Part>{});
            }
            auto data = req;
            if (!parts.empty()) {
                data.body = parts.front().body;
            }
            sbi_core::http2::Response err;
            const auto body = parse_json_body<sbi_gen::UeContextTransferReqData>(data, err);
            if (!body.has_value()) {
                return err;
            }
            const auto not_found = [&] {
                return problem_response(404,
                                        "Not Found",
                                        "No UE context with id " +
                                            req.path_params.at("ueContextId"),
                                        "CONTEXT_NOT_FOUND");
            };
            const auto tmsi = amf::tmsi_of(req.path_params.at("ueContextId"), own_guami);
            const auto security = tmsi ? ue_security_contexts.get(*tmsi) : std::nullopt;
            const auto known = security ? ue_contexts.get(security->supi) : std::nullopt;
            if (!known.has_value()) {
                return not_found();
            }
            const auto registration = known->value("registration", json::object());
            if (registration.value("tmsi", std::uint32_t{0}) != *tmsi) {
                return not_found(); // a 5G-GUTI the UE had before
            }
            std::optional<amf::nas::GutiRegistrationRequestInfo> verified;
            if (body->regRequest.has_value()) {
                for (const auto& part : parts) {
                    if (part.content_id == body->regRequest->n1MessageContent.contentId) {
                        verified = amf::nas::decode_guti_registration_request(
                            amf::nas_int_key(
                                security->kamf, security->nas_algorithms, security->access),
                            amf::nas_enc_key(
                                security->kamf, security->nas_algorithms, security->access),
                            security->uplink_count,
                            {part.body.begin(), part.body.end()});
                    }
                }
            }
            if (!verified.has_value() || !verified->mac_valid) {
                return problem_response(403,
                                        "Forbidden",
                                        "the registration request is not proved to be the UE's",
                                        "INTEGRITY_CHECK_FAIL");
            }
            transfer_counter->Add(1);
            // The stored COUNT of a connected UE is one reserved ahead.
            const auto downlink = ue_ngap_registry.next_downlink_count(security->supi)
                                      .value_or(security->downlink_count);
            return sbi_core::http2::Response::json(
                200,
                json{{"ueContext",
                      amf::ue_context_for_transfer(*security,
                                                   verified->uplink_count,
                                                   downlink,
                                                   *known,
                                                   peers.smf_base + amf::ngap::kSmContextsPath)}}
                    .dump());
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-contexts/{ueContextId}/relocate",
        [&ue_contexts, &relocate_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_multipart_json_body<sbi_gen::UeContextRelocateData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_context_id = req.path_params.at("ueContextId");
            if (!ue_contexts.get(ue_context_id).has_value()) {
                return problem_response(404,
                                        "Not Found",
                                        "No UE context with id " + ue_context_id,
                                        "CONTEXT_NOT_FOUND");
            }
            relocate_counter->Add(1);
            sbi_gen::UeContextRelocatedData resp_data;
            resp_data.ueContext = sbi_gen::UeContext{};
            json j = resp_data;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace(
                "location", std::string(kApiRoot) + "/ue-contexts/" + ue_context_id + "/relocate");
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-contexts/{ueContextId}/cancel-relocate",
        [&ue_contexts, &cancel_relocate_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_multipart_json_body<sbi_gen::UeContextCancelRelocateData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_context_id = req.path_params.at("ueContextId");
            if (!ue_contexts.get(ue_context_id).has_value()) {
                return problem_response(404,
                                        "Not Found",
                                        "No UE context with id " + ue_context_id,
                                        "CONTEXT_NOT_FOUND");
            }
            cancel_relocate_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0903, TS 29.518 5.2.2.2.2: how it went. The UE is no longer this AMF's when the other one
    // has it.
    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-contexts/{ueContextId}/transfer-update",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body = parse_json_body<sbi_gen::UeRegStatusUpdateReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto tmsi = amf::tmsi_of(req.path_params.at("ueContextId"), own_guami);
            const auto security = tmsi ? ue_security_contexts.get(*tmsi) : std::nullopt;
            if (!security.has_value() || !ue_contexts.get(security->supi).has_value()) {
                return problem_response(404,
                                        "Not Found",
                                        "No UE context with id " +
                                            req.path_params.at("ueContextId"),
                                        "CONTEXT_NOT_FOUND");
            }
            reg_status_counter->Add(1);
            if (body->transferStatus.value == "TRANSFERRED") {
                std::string registration_id;
                ue_contexts.change(security->supi, [&](json& c) {
                    if (!c.contains("registration")) {
                        return;
                    }
                    auto& registration = c["registration"];
                    registration_id = registration.value("id", "");
                    // The NSACF and the SMSF know the UE by its SUPI: the other AMF has its places
                    // in the slices and its SMS now.
                    registration["nssai"] = json::array();
                    registration["smsAllowed"] = false;
                    if (!body->pcfReselectedInd.value_or(false)) {
                        registration.erase("polAssoId");
                    }
                    // Only the sessions to release stay (toReleaseSessionList).
                    const auto refs = c.value("smContextRefs", json::object());
                    c["smContextRefs"] = json::object();
                    for (const auto id : body->toReleaseSessionList.value_or(
                             decltype(body->toReleaseSessionList)::value_type{})) {
                        const auto psi = std::to_string(id);
                        if (refs.contains(psi)) {
                            c["smContextRefs"][psi] = refs.at(psi);
                        }
                    }
                });
                amf::ngap::registration_moved(security->supi, registration_id);
            }
            return sbi_core::http2::Response::json(
                200, json{{"regStatusTransferComplete", true}}.dump());
        });

    // ADR-0523, TS 23.502 4.3.4.2 step 11: Nsmf_PDUSession_SMContextStatusNotify at the
    // smContextStatusUri this AMF gave the SMF (one per PDU session). RELEASED drops the AMF's
    // association between the PDU session ID and its SM context. Notification: no OAuth2 (TS
    // 33.501 13.4.1.0).
    server.add_route(
        "POST",
        "/namf-callback/v1/sm-context-status/{supi}/{pduSessionId}",
        [&ue_contexts](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::SmContextStatusNotification_Nsmf_PDUSession>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto supi = req.path_params.at("supi");
            const auto psi = req.path_params.at("pduSessionId");
            const auto ctx = ue_contexts.get(supi);
            if (!ctx.has_value() || !ctx->contains("smContextRefs") ||
                !ctx->at("smContextRefs").contains(psi)) {
                return problem_response(404,
                                        "Not Found",
                                        "No PDU session " + psi + " for " + supi,
                                        "CONTEXT_NOT_FOUND");
            }
            if (body->statusInfo.resourceStatus.value == sbi_gen::ResourceStatus::RELEASED) {
                ue_contexts.change(supi, [&psi](json& c) { c["smContextRefs"].erase(psi); });
                spdlog::info("amf: SMF released PDU session {} of {}", psi, supi);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0896, TS 29.503 5.3.2.3.2: Nudm_UECM_DeregistrationNotification at the deregCallbackUri
    // this AMF gave the UDM, one per registration. A notification: no OAuth2.
    server.add_route(
        "POST",
        "/namf-callback/v1/deregistration/{supi}/{registrationId}",
        [](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::DeregistrationData_Nudm_UECM>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto& supi = req.path_params.at("supi");
            using Answer = amf::ngap::DeregistrationNoticeAnswer;
            switch (amf::ngap::deregister_on_notice(
                supi, req.path_params.at("registrationId"), body->deregReason.value)) {
                case Answer::Accepted:
                    break;
                case Answer::UnknownRegistration:
                    return problem_response(
                        404, "Not Found", "No such registration of " + supi, "CONTEXT_NOT_FOUND");
                case Answer::NotRunning:
                    return problem_response(503,
                                            "Service Unavailable",
                                            "The AMF is starting or stopping",
                                            "NF_CONGESTION");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0976, TS 29.525 4.2.4.2. What this PCF changes for a UE comes with N1N2MessageTransfer;
    // the update tells its triggers alone. This AMF reports CON_STATE_CH (ADR-0998).
    server.add_route(
        "POST",
        "/namf-callback/v1/ue-policy-notify/{supi}/update",
        [&ue_contexts, &peers](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body = parse_json_body<sbi_gen::PolicyUpdate_Npcf_UEPolicyControl>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto& supi = req.path_params.at("supi");
            const auto update = json::parse(req.body); // with its nulls, which remove a member
            const auto& uri = body->resourceUri;
            const auto id = uri.substr(uri.rfind('/') + 1);
            bool known = false;
            ue_contexts.change(supi, [&](json& context) {
                const auto registration = context.find("registration");
                known = registration != context.end() && !id.empty() &&
                        registration->value("uePolAssoId", "") == id;
                if (known) {
                    const bool wanted = amf::wants_connection_state(
                        update, registration->value(amf::kWantsConnectionState, false));
                    (*registration)[amf::kWantsConnectionState] = wanted;
                    peers.ue_policy_reports->set(supi, id, wanted);
                }
            });
            if (!known) {
                return problem_response(404,
                                        "Not Found",
                                        "No such UE policy association of " + supi,
                                        "CONTEXT_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0917, TS 29.507 4.2.4.2: the PCF changed the access policy of a UE.
    server.add_route(
        "POST",
        "/namf-callback/v1/am-policy-notify/{supi}/update",
        [&ue_contexts, &ue_ngap_registry](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body = parse_json_body<sbi_gen::PolicyUpdate_Npcf_AMPolicyControl>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto& supi = req.path_params.at("supi");
            const auto update = json::parse(req.body); // with its nulls, which remove a member
            bool known = false;
            bool changed = false;
            std::optional<long> rfsp;
            std::optional<amf::AccessTime> time;
            ue_contexts.change(supi, [&](json& context) {
                const auto registration = context.value("registration", json::object());
                const auto& uri = body->resourceUri;
                known = uri.substr(uri.rfind('/') + 1) == registration.value("polAssoId", "");
                if (known) {
                    const auto before = amf::access_time_of(context);
                    changed = amf::take_policy_update(context, update);
                    rfsp = amf::rfsp_of(context);
                    time = amf::access_time_of(context);
                    if (time == before) {
                        time.reset();
                    } else if (!time.has_value()) {
                        time = amf::AccessTime{}; // the gNB keeps the time on until it is told
                    }
                }
            });
            if (!known) {
                return problem_response(
                    404, "Not Found", "No such policy association of " + supi, "CONTEXT_NOT_FOUND");
            }
            // An idle UE's gNB gets it with the next INITIAL CONTEXT SETUP REQUEST.
            if (!changed) {
                rfsp.reset();
            }
            if (rfsp.has_value() || time.has_value()) {
                const bool sent = ue_ngap_registry.send_policy(supi, rfsp, time);
                const auto* later = sent ? "" : ", once it is connected";
                if (rfsp.has_value()) {
                    spdlog::info("amf: RFSP index {} for SUPI {}{}", *rfsp, supi, later);
                }
                if (time.has_value()) {
                    spdlog::info("amf: network time over the radio {} for SUPI {}{}",
                                 time->enabled ? "on" : "off",
                                 supi,
                                 later);
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0907, TS 29.526 5.2.2.3 and 5.2.2.4: the NSSAAF finds these URIs in this AMF's profile at
    // the NRF.
    const auto slice_notice = [&peers](const std::optional<std::string>& named,
                                       const std::string& gpsi,
                                       const json& snssai,
                                       bool revoked) {
        const auto slice = amf::slice_from_json(snssai);
        auto supi = named;
        if (!supi.has_value() && peers.slice_subscriptions != nullptr) {
            const auto found = peers.slice_subscriptions->supi_of(gpsi);
            if (!found.has_value()) { // not a 404: the NSSAAF would take the slice for gone
                spdlog::error("amf: notice of the NSSAAF: {}", found.error());
                return problem_response(500,
                                        "Internal Server Error",
                                        "The UDM did not say who this is",
                                        "SYSTEM_FAILURE");
            }
            supi = *found;
        }
        if (!slice.has_value() || !supi.has_value() ||
            !amf::ngap::slice_notice(*supi, *slice, revoked)) {
            return problem_response(
                404, "Not Found", "No such UE is registered here", "CONTEXT_NOT_FOUND");
        }
        sbi_core::http2::Response resp;
        resp.status = 204;
        return resp;
    };
    // ADR-0933, TS 29.518 5.2.2.3.5.2 and TS 23.502 4.2.2.2.3 step 7(A): this AMF is the target.
    server.add_route(
        "POST",
        kN1MessagePath,
        [arrivals = peers.arrivals](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!parse_multipart_json_body<sbi_gen::N1MessageNotification>(req, err).has_value()) {
                return err;
            }
            json notice;
            std::vector<std::uint8_t> registration;
            const auto parts =
                sbi_core::multipart::parse(req.headers.find("content-type")->second, req.body);
            for (const auto& part : parts.value_or(std::vector<sbi_core::multipart::Part>{})) {
                if (notice.is_null()) {
                    notice = json::parse(part.body, nullptr, false);
                } else if (part.content_id == notice.value("/n1MessageContainer/n1MessageContent/"
                                                           "contentId"_json_pointer,
                                                           "")) {
                    registration.assign(part.body.begin(), part.body.end());
                }
            }
            auto ue = amf::read_reallocation(notice, std::move(registration));
            if (!ue.has_value() ||
                !amf::nas::read_whole_registration_request(ue->registration).has_value()) {
                return problem_response(400,
                                        "Bad Request",
                                        ue.has_value() ? "no registration request" : ue.error(),
                                        "MANDATORY_IE_INCORRECT");
            }
            if (arrivals == nullptr || !arrivals->offer(std::move(*ue))) {
                return problem_response(403,
                                        "Forbidden",
                                        "this AMF has no connection with the UE's base station",
                                        "UNSPECIFIED");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);
    server.add_route(
        "POST",
        kSliceReauthPath,
        [slice_notice](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::SliceAuthReauthNotification>(req, err);
            return body.has_value()
                       ? slice_notice(body->supi, body->gpsi, json(body->snssai), false)
                       : err;
        },
        sbi_core::http2::RouteAuth::None);
    // Nnef_Authentication_AuthNotify, TS 29.256 5.2.2.3, at the authNotificationURI of the UE.
    server.add_route(
        "POST",
        "/namf-callback/v1/uuaa/{supi}",
        [](const sbi_core::http2::Request& req) {
            const auto type = req.headers.find("content-type");
            const auto notice = uas::parse_uav_notice(
                type == req.headers.end() ? std::string{} : type->second, req.body);
            if (!notice.has_value()) {
                return problem_response(
                    400, "Bad Request", notice.error(), "MANDATORY_IE_INCORRECT");
            }
            if (!amf::ngap::uuaa_notice(req.path_params.at("supi"), *notice)) {
                return problem_response(
                    404, "Not Found", "No such UAV is authorized here", "CONTEXT_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);
    // ADR-0909, TS 29.673 5.2.2.6; the callback is this AMF's own, so there is no token.
    server.add_route(
        "POST",
        kRadioCapabilityIdsPath,
        [ucmf = peers.radio_capabilities](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!parse_json_body<sbi_gen::UcmfNotification>(req, err).has_value()) {
                return err;
            }
            if (ucmf == nullptr || !ucmf->notified(json::parse(req.body))) {
                return problem_response(404,
                                        "Not Found",
                                        "this AMF has no subscription at an UCMF",
                                        "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);
    server.add_route(
        "POST",
        kSliceRevocationPath,
        [slice_notice](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::SliceAuthRevocNotification>(req, err);
            return body.has_value() ? slice_notice(body->supi, body->gpsi, json(body->snssai), true)
                                    : err;
        },
        sbi_core::http2::RouteAuth::None);

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-contexts/{ueContextId}/n1-n2-messages",
        [&ue_contexts,
         &ue_ngap_registry,
         &n1n2_counter,
         &paging_store,
         &gnb_associations,
         &peers,
         paging_t3513](const sbi_core::http2::Request& req) {
            const auto ue_context_id = req.path_params.at("ueContextId");
            if (!ue_contexts.get(ue_context_id).has_value()) {
                return problem_response(404,
                                        "Not Found",
                                        "No UE context with id " + ue_context_id,
                                        "CONTEXT_NOT_FOUND");
            }

            // The N1 message and the N2 information are both optional (TS29518
            // N1N2MessageTransferReqData), and each comes as a binary part of a multipart/related
            // body. A request with neither that this AMF can relay is refused below.
            sbi_core::http2::Response err;
            auto body = parse_multipart_json_body<sbi_gen::N1N2MessageTransferReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }

            std::optional<std::vector<std::uint8_t>> n1_bytes;
            if (body->n1MessageContainer.has_value()) {
                const auto content_type_it = req.headers.find("content-type");
                if (content_type_it != req.headers.end()) {
                    if (auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
                        parts.has_value()) {
                        for (const auto& part : *parts) {
                            if (part.content_id.has_value() &&
                                *part.content_id ==
                                    body->n1MessageContainer->n1MessageContent.contentId) {
                                n1_bytes.emplace(part.body.begin(), part.body.end());
                                break;
                            }
                        }
                    }
                }
            }
            if (body->n1MessageContainer.has_value() && !n1_bytes.has_value()) {
                return problem_response(400,
                                        "Missing binary part",
                                        "n1MessageContainer referenced but its binary part was "
                                        "not found in the multipart body",
                                        "INVALID_MSG_FORMAT");
            }
            // ADR-0656, TS 23.502 4.2.3.3: pages an idle UE and keeps what it is to get.
            const auto page =
                [&](const amf::paging::PagingTarget& target,
                    amf::paging::PendingTransfer pending) -> sbi_core::http2::Response {
                // 4.2.3.3 step 3b: a request while the UE is paged is rejected. This AMF does not
                // compare ARPs, so the ongoing paging has the same priority.
                if (paging_store.paging(ue_context_id)) {
                    return problem_response(409,
                                            "Conflict",
                                            "Paging of this UE is already ongoing",
                                            "HIGHER_PRIORITY_REQUEST_ONGOING");
                }
                // Case A 5xx: no TAI to page in, or no gNB to page through.
                if (!target.last_tai.has_value()) {
                    return problem_response(504,
                                            "Gateway Timeout",
                                            "No NR tracking area is known for this UE",
                                            "UE_NOT_REACHABLE");
                }
                pending.location = peers.self_base + std::string(kApiRoot) + "/ue-contexts/" +
                                   ue_context_id + "/n1-n2-messages/" +
                                   paging_store.next_message_id();
                pending.failure_notify_uri = body->n1n2FailureTxfNotifURI;
                pending.deadline = std::chrono::steady_clock::now() + paging_t3513;
                const auto location = pending.location;
                // Stored before the Paging goes out, so a Service Request that answers it at once
                // finds the information.
                switch (paging_store.start(ue_context_id, std::move(pending))) {
                    case amf::paging::PagingStore::Start::PagingOngoing:
                        return problem_response(409,
                                                "Conflict",
                                                "Paging of this UE is already ongoing",
                                                "HIGHER_PRIORITY_REQUEST_ONGOING");
                    case amf::paging::PagingStore::Start::Full:
                        return problem_response(503,
                                                "Service Unavailable",
                                                "Too many UEs are being paged",
                                                "NF_CONGESTION");
                    case amf::paging::PagingStore::Start::Started:
                        break;
                }
                const auto ue = ue_contexts.get(ue_context_id);
                const auto for_paging =
                    ue.has_value() && ue->contains("radio")
                        ? amf::radio_from_json(ue->at("radio")).capability.for_paging
                        : std::vector<std::uint8_t>{};
                const auto paging_pdu =
                    amf::paging::encode_paging(target.s_tmsi, {*target.last_tai}, for_paging);
                if (paging_pdu.empty() || gnb_associations.send_to_all(paging_pdu) == 0) {
                    paging_store.take(ue_context_id);
                    return problem_response(504,
                                            "Gateway Timeout",
                                            "No NG-RAN node is connected to page the UE through",
                                            "UE_NOT_REACHABLE");
                }
                n1n2_counter->Add(1);
                sbi_gen::N1N2MessageTransferRspData attempting;
                attempting.cause.value = sbi_gen::N1N2MessageTransferCause::ATTEMPTING_TO_REACH_UE;
                auto resp = sbi_core::http2::Response::json(202, json(attempting).dump());
                resp.headers.emplace("location", location);
                return resp;
            };
            // ADR-0486: TS 23.502 4.13.3.3 steps 2c-2d / 6a-6b -- the SMSF's CP-ACK and RP reply
            // (n1MessageClass SMS) go to the UE as DL NAS TRANSPORT with payload container type
            // SMS; no PDU session is involved. lastMsgIndication is accepted but its AMF
            // behaviour is implementation specific (step 6a NOTE) and none is applied.
            if (body->n1MessageContainer.has_value() &&
                body->n1MessageContainer->n1MessageClass.value == sbi_gen::N1MessageClass::SMS) {
                if (!ue_ngap_registry.send_dl_nas_sms(ue_context_id, *n1_bytes)) {
                    return problem_response(404,
                                            "Not Found",
                                            "No live NGAP association registered for UE context " +
                                                ue_context_id,
                                            std::nullopt);
                }
                n1n2_counter->Add(1);
                sbi_gen::N1N2MessageTransferRspData sms_resp;
                sms_resp.cause.value = sbi_gen::N1N2MessageTransferCause::N1_N2_TRANSFER_INITIATED;
                return sbi_core::http2::Response::json(200, json(sms_resp).dump());
            }
            // ADR-0976, TS 23.502 4.2.4.3 steps 2 and 3: an idle UE is paged (ADR-0998).
            if (body->n1MessageContainer.has_value() &&
                body->n1MessageContainer->n1MessageClass.value == sbi_gen::N1MessageClass::UPDP) {
                if (!ue_ngap_registry.send_dl_nas_ue_policy(ue_context_id, *n1_bytes)) {
                    if (body->skipInd.value_or(false)) {
                        sbi_gen::N1N2MessageTransferRspData skipped;
                        skipped.cause.value =
                            sbi_gen::N1N2MessageTransferCause::N1_MSG_NOT_TRANSFERRED;
                        return sbi_core::http2::Response::json(200, json(skipped).dump());
                    }
                    if (const auto target = paging_store.target(ue_context_id)) {
                        amf::paging::PendingTransfer pending;
                        pending.ue_policy = true;
                        pending.n1 = *n1_bytes;
                        return page(*target, std::move(pending));
                    }
                    return problem_response(
                        504, "Gateway Timeout", "The UE is not connected", "UE_NOT_REACHABLE");
                }
                n1n2_counter->Add(1);
                sbi_gen::N1N2MessageTransferRspData told;
                told.cause.value = sbi_gen::N1N2MessageTransferCause::N1_N2_TRANSFER_INITIATED;
                return sbi_core::http2::Response::json(200, json(told).dump());
            }
            // ADR-0976, TS 23.287 6.5.7: the PC5 QoS parameters of the PCF, kept with the UE and
            // told to its gNB, now or when the UE connects.
            if (body->n2InfoContainer.has_value() &&
                body->n2InfoContainer->n2InformationClass.value ==
                    sbi_gen::N2InformationClass::V2X) {
                const auto& v2x = body->n2InfoContainer->v2xInfo;
                std::vector<std::uint8_t> qos;
                if (const auto type = req.headers.find("content-type");
                    type != req.headers.end() && v2x.has_value() && v2x->n2Pc5Pol.has_value()) {
                    const auto parts = sbi_core::multipart::parse(type->second, req.body);
                    for (const auto& part :
                         parts.has_value() ? *parts : std::vector<sbi_core::multipart::Part>{}) {
                        if (part.content_id == v2x->n2Pc5Pol->ngapData.contentId) {
                            qos.assign(part.body.begin(), part.body.end());
                        }
                    }
                }
                if (!amf::ngap::is_pc5_qos(qos)) {
                    return problem_response(400,
                                            "Bad Request",
                                            "n2Pc5Pol has no PC5 QoS parameters of TS 38.413",
                                            "INVALID_MSG_FORMAT");
                }
                const auto hex = amf::pc5_qos_hex(qos);
                amf::V2xForGnb now;
                ue_contexts.change(ue_context_id, [&](json& context) {
                    context[amf::kV2xPc5Qos] = hex;
                    now = amf::v2x_of(context);
                });
                const bool sent = ue_ngap_registry.send_v2x(ue_context_id, now);
                spdlog::info("amf: PC5 QoS parameters for SUPI {}{}",
                             ue_context_id,
                             sent ? "" : ", its gNB gets them once it is connected");
                n1n2_counter->Add(1);
                sbi_gen::N1N2MessageTransferRspData done;
                done.cause.value = sbi_gen::N1N2MessageTransferCause::N1_N2_TRANSFER_INITIATED;
                return sbi_core::http2::Response::json(200, json(done).dump());
            }
            if (!body->pduSessionId.has_value()) {
                // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0635): MANDATORY_IE_MISSING carries
                // invalidParams naming the absent N1N2MessageTransferReqData IE /pduSessionId
                // (TS29518_Namf_Communication.yaml).
                return problem_response(
                    400,
                    "Missing mandatory IE",
                    "This build requires pduSessionId to route the N1 message to a PDU session",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_body_ie(json::json_pointer("/pduSessionId"))});
            }

            // ADR-0643, TS 23.502 4.3.2.2.1 step 12: "If the N2 SM information is not included in
            // the step 11, an N2 Downlink NAS Transport message is used instead." With it, the
            // NAS message and the SMF's transfer go together in an NGAP PDU SESSION RESOURCE
            // SETUP REQUEST. Only the PDU_RES_SETUP_REQ transfer is relayed this way; any other
            // N2 SM information keeps the earlier behaviour (N1 only), a disclosed gap.
            std::optional<std::vector<std::uint8_t>> n2_bytes;
            std::optional<sbi_gen::Snssai> n2_snssai;
            // ADR-0745 phase 2: PDU_RES_MOD_REQ goes in an NGAP PDU SESSION RESOURCE MODIFY
            // REQUEST (TS 23.502 4.3.3.2 step 4).
            bool n2_is_modify = false;
            bool n2_is_release = false; // ADR-0872: PDU_RES_REL_CMD, 4.3.4.2 step 4
            if (body->n2InfoContainer.has_value() &&
                body->n2InfoContainer->n2InformationClass.value ==
                    sbi_gen::N2InformationClass::SM &&
                body->n2InfoContainer->smInfo.has_value() &&
                body->n2InfoContainer->smInfo->n2InfoContent.has_value()) {
                const auto& sm_info = *body->n2InfoContainer->smInfo;
                const auto& content = *sm_info.n2InfoContent;
                n2_is_modify = content.ngapIeType.has_value() &&
                               content.ngapIeType->value ==
                                   sbi_gen::NgapIeType_Namf_Communication::PDU_RES_MOD_REQ;
                n2_is_release = content.ngapIeType.has_value() &&
                                content.ngapIeType->value ==
                                    sbi_gen::NgapIeType_Namf_Communication::PDU_RES_REL_CMD;
                const bool is_setup_req =
                    !content.ngapIeType.has_value() ||
                    content.ngapIeType->value ==
                        sbi_gen::NgapIeType_Namf_Communication::PDU_RES_SETUP_REQ;
                if (is_setup_req || n2_is_modify || n2_is_release) {
                    const auto content_type_it = req.headers.find("content-type");
                    if (content_type_it != req.headers.end()) {
                        if (auto parts =
                                sbi_core::multipart::parse(content_type_it->second, req.body);
                            parts.has_value()) {
                            for (const auto& part : *parts) {
                                if (part.content_id.has_value() &&
                                    *part.content_id == content.ngapData.contentId) {
                                    n2_bytes.emplace(part.body.begin(), part.body.end());
                                    break;
                                }
                            }
                        }
                    }
                    if (!n2_bytes.has_value()) {
                        return problem_response(400,
                                                "Missing binary part",
                                                "n2InfoContainer referenced but its binary part "
                                                "was not found in the multipart body",
                                                "INVALID_MSG_FORMAT");
                    }
                    n2_snssai = sm_info.sNssai;
                }
            }

            // ADR-0865: N2 SM information alone is what an SMF sends to have an idle UE paged for
            // downlink data (TS 23.502 4.2.3.3 step 3a): there is no NAS message for the UE.
            if (!n1_bytes.has_value() && !n2_bytes.has_value()) {
                return problem_response(400,
                                        "Nothing to transfer",
                                        "The request has neither an N1 message nor N2 SM "
                                        "information of a type this AMF relays",
                                        "INVALID_MSG_FORMAT");
            }
            const std::vector<std::uint8_t> n1 = n1_bytes.value_or(std::vector<std::uint8_t>{});

            bool delivered = false;
            if (n2_bytes.has_value() && n2_is_modify) {
                delivered = ue_ngap_registry.send_pdu_session_resource_modify_request(
                    ue_context_id, static_cast<std::uint8_t>(*body->pduSessionId), n1, *n2_bytes);
            } else if (n2_bytes.has_value() && n2_is_release) {
                delivered = ue_ngap_registry.send_pdu_session_resource_release_command(
                    ue_context_id, static_cast<std::uint8_t>(*body->pduSessionId), n1, *n2_bytes);
            } else if (n2_bytes.has_value()) {
                // TS 38.413 9.2.1.1: S-NSSAI is mandatory in the list item. TS29518 N2SmInformation
                // makes sNssai optional; without it (or with an unparsable sd) the request is
                // refused rather than sent with a slice this AMF made up.
                std::optional<std::array<std::uint8_t, 3>> sd;
                if (n2_snssai.has_value() && n2_snssai->sd.has_value()) {
                    sd = amf::ngap::parse_sd(*n2_snssai->sd);
                }
                if (!n2_snssai.has_value() || n2_snssai->sst < 0 || n2_snssai->sst > 255 ||
                    (n2_snssai->sd.has_value() && !sd.has_value())) {
                    return problem_response(
                        400,
                        "Missing mandatory IE",
                        "PDU_RES_SETUP_REQ needs a valid smInfo.sNssai for the NGAP list item",
                        "MANDATORY_IE_MISSING",
                        {sbi_core::invalid_body_ie(
                            json::json_pointer("/n2InfoContainer/smInfo/sNssai"))});
                }
                delivered = ue_ngap_registry.send_pdu_session_resource_setup_request(
                    ue_context_id,
                    static_cast<std::uint8_t>(*body->pduSessionId),
                    static_cast<std::uint8_t>(n2_snssai->sst),
                    sd,
                    n1,
                    *n2_bytes);
            } else {
                delivered = ue_ngap_registry.send_dl_nas_transport(
                    ue_context_id, static_cast<std::uint8_t>(*body->pduSessionId), n1);
            }
            // ADR-0523, TS 29.518 5.2.2.3.1.2 Case A a): a UE with no NGAP association is the
            // CM-IDLE case; with skipInd the AMF answers 200 N1_MSG_NOT_TRANSFERRED.
            const bool cm_idle =
                !delivered && !ue_ngap_registry.has_live_association(ue_context_id);
            if (cm_idle && body->skipInd.value_or(false)) {
                sbi_gen::N1N2MessageTransferRspData skipped;
                skipped.cause.value = sbi_gen::N1N2MessageTransferCause::N1_MSG_NOT_TRANSFERRED;
                return sbi_core::http2::Response::json(200, json(skipped).dump());
            }
            // ADR-0656, Case A c) and TS 23.502 4.2.3.3 steps 3b/4b: a CM-IDLE UE registered
            // through this AMF's N2 is paged; the N1/N2 information is stored until it answers
            // with a Service Request.
            const auto target = cm_idle ? paging_store.target(ue_context_id) : std::nullopt;
            if (target.has_value()) {
                amf::paging::PendingTransfer pending;
                pending.pdu_session_id = static_cast<std::uint8_t>(*body->pduSessionId);
                pending.n1 = n1;
                // A PDU_RES_MOD_REQ or PDU_RES_REL_CMD is about radio resources an idle UE does not
                // have. Only its NAS message is kept.
                if (n2_bytes.has_value() && !n2_is_modify && !n2_is_release) {
                    pending.n2 = *n2_bytes;
                    pending.sst = static_cast<std::uint8_t>(n2_snssai->sst);
                    if (n2_snssai->sd.has_value()) {
                        pending.sd = amf::ngap::parse_sd(*n2_snssai->sd);
                    }
                }
                return page(*target, std::move(pending));
            }
            if (!delivered) {
                return problem_response(404,
                                        "Not Found",
                                        "No live NGAP association registered for UE context " +
                                            ue_context_id,
                                        std::nullopt);
            }

            n1n2_counter->Add(1);
            sbi_gen::N1N2MessageTransferRspData resp_data;
            resp_data.cause.value = sbi_gen::N1N2MessageTransferCause::N1_N2_TRANSFER_INITIATED;
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-contexts/{ueContextId}/n1-n2-messages/subscriptions",
        [&ue_n1n2_subs](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_json_body<sbi_gen::UeN1N2InfoSubscriptionCreateData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_context_id = req.path_params.at("ueContextId");
            // Implementation choice, disclosed: NOT gated on the UE context already existing --
            // the schema doesn't mandate that precondition, and gating on it would make this
            // operation permanently untestable until CreateUEContext lands (see file header).
            const auto id = ue_n1n2_subs.create(
                amf::UeN1N2Subscription{.ue_context_id = ue_context_id, .data = *body});
            sbi_gen::UeN1N2InfoSubscriptionCreatedData resp_data;
            resp_data.n1n2NotifySubscriptionId = id;
            json j = resp_data;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kApiRoot) + "/ue-contexts/" + ue_context_id +
                                     "/n1-n2-messages/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kApiRoot) +
            "/ue-contexts/{ueContextId}/n1-n2-messages/subscriptions/{subscriptionId}",
        [&ue_n1n2_subs](const sbi_core::http2::Request& req) {
            const auto ue_context_id = req.path_params.at("ueContextId");
            const auto sub_id = req.path_params.at("subscriptionId");
            auto existing = ue_n1n2_subs.get(sub_id);
            if (!existing.has_value() || existing->ue_context_id != ue_context_id) {
                return problem_response(
                    404, "Not Found", "No such N1N2 subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            ue_n1n2_subs.remove(sub_id);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/non-ue-n2-messages/transfer",
        [&non_ue_n2_counter, &warnings](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto type = req.headers.find("content-type");
            const bool multipart = type != req.headers.end() &&
                                   sbi_core::multipart::is_multipart_related(type->second);
            const auto body =
                multipart ? sbi_core::http2::parse_multipart_json_body<
                                sbi_gen::N2InformationTransferReqData>(req, err)
                          : parse_json_body<sbi_gen::N2InformationTransferReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            non_ue_n2_counter->Add(1);
            const json data = *body;
            if (data.at("n2Information").at("n2InformationClass") == "PWS") { // ADR-0910
                std::vector<std::uint8_t> ngap;
                const auto wanted = data.value(
                    "/n2Information/pwsInfo/pwsContainer/ngapData/contentId"_json_pointer, "");
                if (multipart) {
                    for (const auto& part :
                         sbi_core::multipart::parse(type->second, req.body).value()) {
                        if (part.content_id == wanted) {
                            ngap.assign(part.body.begin(), part.body.end());
                        }
                    }
                }
                return warnings.transfer(data, ngap);
            }
            // The other classes: "no real N2 delivery pipeline yet", as N1N2MessageTransfer above.
            sbi_gen::N2InformationTransferRspData resp_data;
            resp_data.result.value =
                sbi_gen::N2InformationTransferResult::N2_INFO_TRANSFER_INITIATED;
            return sbi_core::http2::Response::json(200, json(resp_data).dump());
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/non-ue-n2-messages/subscriptions",
        [&warnings](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_json_body<sbi_gen::NonUeN2InfoSubscriptionCreateData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto id = warnings.subscribe(*body);
            sbi_gen::NonUeN2InfoSubscriptionCreatedData resp_data;
            resp_data.n2NotifySubscriptionId = id;
            resp_data.n2InformationClass = body->n2InformationClass;
            json j = resp_data;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kApiRoot) + "/non-ue-n2-messages/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kApiRoot) + "/non-ue-n2-messages/subscriptions/{n2NotifySubscriptionId}",
        [&non_ue_n2_subs](const sbi_core::http2::Request& req) {
            const auto sub_id = req.path_params.at("n2NotifySubscriptionId");
            if (!non_ue_n2_subs.get(sub_id).has_value()) {
                return problem_response(
                    404, "Not Found", "No such non-UE N2 subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            non_ue_n2_subs.remove(sub_id);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/subscriptions",
        [&amf_status_subs](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_json_body<sbi_gen::SubscriptionData_Namf_Communication>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto id = amf_status_subs.create(*body);
            json j = *body; // Response body schema is SubscriptionData itself -- no id field in
                            // it (unlike NRF's SubscriptionData); id travels only via Location.
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("DELETE",
                     std::string(kApiRoot) + "/subscriptions/{subscriptionId}",
                     [&amf_status_subs](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subscriptionId");
                         if (!amf_status_subs.get(sub_id).has_value()) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No such AMF status subscription",
                                                     "SUBSCRIPTION_NOT_FOUND");
                         }
                         amf_status_subs.remove(sub_id);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route(
        "PUT",
        std::string(kApiRoot) + "/subscriptions/{subscriptionId}",
        [&amf_status_subs](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_json_body<sbi_gen::SubscriptionData_Namf_Communication>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto sub_id = req.path_params.at("subscriptionId");
            if (!amf_status_subs.update(sub_id, *body)) {
                return problem_response(
                    404, "Not Found", "No such AMF status subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            json j = *body;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // ---- TS29518_Namf_Location.yaml (ADR-0199) ----

    sbi_core::http2::Client location_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/amf/cert.pem",
        .key_path = CERTS_DIR "/amf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    server.add_route(
        "POST",
        std::string(kLocationApiRoot) + "/{ueContextId}/provide-pos-info",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_json_body<sbi_gen::RequestPosInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            provide_pos_info_counter->Add(1);
            const auto& supi = req.path_params.at("ueContextId");
            const auto location = ue_locations.of(supi);
            if (!location.has_value()) {
                return problem_response(
                    404, "Not Found", "no location is known of this UE here", "CONTEXT_NOT_FOUND");
            }
            const auto position = amf::ask_lmf(location_client,
                                               nrf_base,
                                               amf_instance_id,
                                               supi,
                                               json(*body),
                                               json(*location),
                                               ue_locations.since(supi));
            if (position.status != 200) {
                return problem_response(position.status,
                                        "No position",
                                        position.detail,
                                        position.cause.empty() ? std::nullopt
                                                               : std::optional(position.cause));
            }
            return sbi_core::http2::Response::json(200, position.body.dump());
        });

    server.add_route(
        "POST",
        std::string(kLocationApiRoot) + "/{ueContextId}/provide-loc-info",
        [&ue_contexts, &ue_locations, &provide_loc_info_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_json_body<sbi_gen::RequestLocInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_context_id = req.path_params.at("ueContextId");
            if (!ue_contexts.get(ue_context_id).has_value()) {
                return problem_response(404,
                                        "Not Found",
                                        "No UE context with id " + ue_context_id,
                                        "CONTEXT_NOT_FOUND");
            }
            provide_loc_info_counter->Add(1);
            const auto location = ue_locations.of(ue_context_id);
            return sbi_core::http2::Response::json(
                200, amf::location_info(json(*body), location ? json(*location) : json()).dump());
        });

    server.add_route("POST",
                     std::string(kLocationApiRoot) + "/{ueContextId}/cancel-pos-info",
                     [&cancel_location_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = parse_json_body<sbi_gen::CancelPosInfo>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         cancel_location_counter->Add(1);
                         // Disclosed: ProvidePositioningInfo above always 501s, so no real
                         // ldrReference is ever issued -- no cancellation request can ever match
                         // one. Same precedent as LMF/GMLC's own cancel-path gaps. TS 29.518 table
                         // 6.4.3.2.4.4.2-2 lists no 404 for cancel-pos-info: an unknown location
                         // session is 403 LOCATION_SESSION_UNKNOWN (table 6.4.7.3-1, ADR-0588).
                         return problem_response(403,
                                                 "Forbidden",
                                                 "No positioning request with ldrReference " +
                                                     body->ldrReference,
                                                 "LOCATION_SESSION_UNKNOWN");
                     });

    // ---- TS29518_Namf_EventExposure.yaml (ADR-0199) ----

    server.add_route(
        "POST",
        std::string(kEventExposureApiRoot) + "/subscriptions",
        [&amf_event_subs, &ue_locations, &area_presence, &event_subscribe_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_json_body<sbi_gen::AmfCreateEventSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (const auto why = amf::signalling_error(body->subscription)) {
                return problem_response(400, "Bad Request", *why, "OPTIONAL_IE_INCORRECT");
            }
            bool done = false;
            const auto id = amf_event_subs.create(body->subscription);
            auto reports = amf::immediate_reports(body->subscription,
                                                  ue_locations,
                                                  std::chrono::system_clock::now(),
                                                  done,
                                                  &area_presence,
                                                  id);
            if (done) {
                amf_event_subs.remove(id); // the answer holds its only report
            }
            event_subscribe_counter->Add(1);
            sbi_gen::AmfCreatedEventSubscription resp_data;
            if (!reports.empty()) {
                resp_data.reportList = std::move(reports);
            }
            resp_data.subscription = body->subscription;
            resp_data.subscriptionId = id;
            json j = resp_data;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kEventExposureApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kEventExposureApiRoot) + "/subscriptions/{subscriptionId}",
        [&amf_event_subs](const sbi_core::http2::Request& req) {
            const auto sub_id = req.path_params.at("subscriptionId");
            auto existing = amf_event_subs.get(sub_id);
            if (!existing.has_value()) {
                return problem_response(
                    404, "Not Found", "No such event subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response err;
            json patch_doc;
            try {
                patch_doc = json::parse(req.body);
            } catch (const std::exception& e) {
                return problem_response(400,
                                        "Bad Request",
                                        std::string("Invalid JSON: ") + e.what(),
                                        "INVALID_MSG_FORMAT");
            }
            json current = *existing;
            json patched;
            try {
                patched = current.patch(patch_doc);
            } catch (const std::exception& e) {
                return problem_response(400,
                                        "Bad Request",
                                        std::string("Invalid JSON Patch: ") + e.what(),
                                        "INVALID_MSG_FORMAT");
            }
            sbi_gen::AmfEventSubscription updated;
            try {
                updated = patched.get<sbi_gen::AmfEventSubscription>();
            } catch (const std::exception& e) {
                return problem_response(400,
                                        "Bad Request",
                                        std::string("Patched document invalid: ") + e.what(),
                                        "UNSPECIFIED_MSG_FAILURE");
            }
            amf_event_subs.update(sub_id, updated);
            sbi_gen::AmfUpdatedEventSubscription resp_data;
            resp_data.subscription = updated;
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kEventExposureApiRoot) + "/subscriptions/{subscriptionId}",
                     [&amf_event_subs](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subscriptionId");
                         if (!amf_event_subs.get(sub_id).has_value()) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No such event subscription",
                                                     "SUBSCRIPTION_NOT_FOUND");
                         }
                         amf_event_subs.remove(sub_id);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route(
        "POST",
        std::string(kEventExposureApiRoot) + "/set-subscriptions",
        [&amf_set_event_subs, &set_event_subscribe_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_json_body<sbi_gen::AmfCreateEventSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (const auto why = amf::signalling_error(body->subscription)) {
                return problem_response(400, "Bad Request", *why, "OPTIONAL_IE_INCORRECT");
            }
            const auto id = amf_set_event_subs.create(body->subscription);
            set_event_subscribe_counter->Add(1);
            sbi_gen::AmfCreatedEventSubscription resp_data;
            resp_data.subscription = body->subscription;
            resp_data.subscriptionId = id;
            json j = resp_data;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kEventExposureApiRoot) + "/set-subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("PATCH",
                     std::string(kEventExposureApiRoot) + "/set-subscriptions/{subscriptionId}",
                     [&amf_set_event_subs](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subscriptionId");
                         auto existing = amf_set_event_subs.get(sub_id);
                         if (!existing.has_value()) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No such AMF-Set-level event subscription",
                                                     "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response err;
                         json patch_doc;
                         try {
                             patch_doc = json::parse(req.body);
                         } catch (const std::exception& e) {
                             return problem_response(400,
                                                     "Bad Request",
                                                     std::string("Invalid JSON: ") + e.what(),
                                                     "INVALID_MSG_FORMAT");
                         }
                         json current = *existing;
                         json patched;
                         try {
                             patched = current.patch(patch_doc);
                         } catch (const std::exception& e) {
                             return problem_response(400,
                                                     "Bad Request",
                                                     std::string("Invalid JSON Patch: ") + e.what(),
                                                     "INVALID_MSG_FORMAT");
                         }
                         sbi_gen::AmfEventSubscription updated;
                         try {
                             updated = patched.get<sbi_gen::AmfEventSubscription>();
                         } catch (const std::exception& e) {
                             return problem_response(400,
                                                     "Bad Request",
                                                     std::string("Patched document invalid: ") +
                                                         e.what(),
                                                     "UNSPECIFIED_MSG_FAILURE");
                         }
                         amf_set_event_subs.update(sub_id, updated);
                         sbi_gen::AmfUpdatedEventSubscription resp_data;
                         resp_data.subscription = updated;
                         json j = resp_data;
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    server.add_route("DELETE",
                     std::string(kEventExposureApiRoot) + "/set-subscriptions/{subscriptionId}",
                     [&amf_set_event_subs](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subscriptionId");
                         if (!amf_set_event_subs.get(sub_id).has_value()) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No such AMF-Set-level event subscription",
                                                     "SUBSCRIPTION_NOT_FOUND");
                         }
                         amf_set_event_subs.remove(sub_id);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // ---- TS29518_Namf_AIoT.yaml (ADR-0200, ADR-0980) ----

    server.add_route("POST",
                     std::string(kAiotApiRoot) + "/transfer",
                     [&aiot_message_delivery_counter, &aiot](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         const auto type = req.headers.find("content-type");
                         const bool multipart =
                             type != req.headers.end() &&
                             sbi_core::multipart::is_multipart_related(type->second);
                         const auto body =
                             multipart
                                 ? parse_multipart_json_body<sbi_gen::AiotMessageReq>(req, err)
                                 : parse_json_body<sbi_gen::AiotMessageReq>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         aiot_message_delivery_counter->Add(1);
                         const json data = *body;
                         std::vector<std::uint8_t> ngap;
                         if (multipart) {
                             const auto wanted =
                                 data.value("/aiotMessage/aiotNgapData/contentId"_json_pointer, "");
                             for (const auto& part :
                                  sbi_core::multipart::parse(type->second, req.body).value()) {
                                 if (part.content_id == wanted) {
                                     ngap.assign(part.body.begin(), part.body.end());
                                 }
                             }
                         }
                         return aiot.transfer(data, ngap);
                     });

    // ---- TS29518_Namf_MBSCommunication.yaml (ADR-0200) ----

    server.add_route(
        "POST",
        std::string(kMbsCommApiRoot) + "/n2-messages/transfer",
        [&mbs_n2_message_transfer_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = parse_multipart_json_body<sbi_gen::MbsN2MessageTransferReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            mbs_n2_message_transfer_counter->Add(1);
            // Same "no real N2 delivery pipeline yet" disclosed simplification as
            // NonUeN2MessageTransfer above.
            sbi_gen::MbsN2MessageTransferRspData resp_data;
            resp_data.result.value =
                sbi_gen::N2InformationTransferResult::N2_INFO_TRANSFER_INITIATED;
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // ---- TS29518_Namf_MBSBroadcast.yaml (ADR-0200, ADR-1096) ----

    const auto mbs_contexts_path = std::string(kMbsBroadcastApiRoot) + "/mbs-contexts";
    // The body, and the binary part that its n2MbsSmInfo names.
    const auto n2_part = [](const sbi_core::http2::Request& req, const json& data) {
        std::vector<std::uint8_t> out;
        const auto wanted = data.value("/n2MbsSmInfo/ngapData/contentId"_json_pointer, "");
        const auto type = req.headers.find("content-type");
        if (wanted.empty() || type == req.headers.end() ||
            !sbi_core::multipart::is_multipart_related(type->second)) {
            return out;
        }
        if (const auto parts = sbi_core::multipart::parse(type->second, req.body)) {
            for (const auto& part : *parts) {
                if (part.content_id == wanted) {
                    out.assign(part.body.begin(), part.body.end());
                }
            }
        }
        return out;
    };
    server.add_route(
        "POST",
        mbs_contexts_path,
        [&broadcasts, &mbs_context_create_counter, n2_part, mbs_contexts_path](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body = parse_multipart_json_body<sbi_gen::ContextCreateReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            mbs_context_create_counter->Add(1);
            const json data = *body;
            return broadcasts->create(data, n2_part(req, data), [&](const std::string& ref) {
                return mbs_contexts_path + "/" + ref;
            });
        });
    server.add_route(
        "DELETE",
        mbs_contexts_path + "/{mbsContextRef}",
        [&broadcasts, &mbs_context_delete_counter](const sbi_core::http2::Request& req) {
            mbs_context_delete_counter->Add(1);
            return broadcasts->release(req.path_params.at("mbsContextRef"));
        });
    server.add_route(
        "POST",
        mbs_contexts_path + "/{mbsContextRef}/update",
        [&broadcasts, &mbs_context_update_counter, n2_part](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            using Changes = sbi_gen::ContextUpdateReqData_Namf_MBSBroadcast;
            const auto type = req.headers.find("content-type");
            // A change without N2 information is plain JSON (TS29518_Namf_MBSBroadcast.yaml).
            const bool multipart = type != req.headers.end() &&
                                   sbi_core::multipart::is_multipart_related(type->second);
            const auto body = multipart ? parse_multipart_json_body<Changes>(req, err)
                                        : sbi_core::http2::parse_json_body<Changes>(req, err);
            if (!body.has_value()) {
                return err;
            }
            mbs_context_update_counter->Add(1);
            const json data = *body;
            return broadcasts->update(
                req.path_params.at("mbsContextRef"), data, n2_part(req, data));
        });

    // ---- TS29518_Namf_MT.yaml (ADR-0200) ----

    server.add_route(
        "GET",
        std::string(kMtApiRoot) + "/ue-contexts/{ueContextId}",
        [&ue_contexts, &mt_domain_selection_counter](const sbi_core::http2::Request& req) {
            const auto ue_context_id = req.path_params.at("ueContextId");
            if (!ue_contexts.get(ue_context_id).has_value()) {
                return problem_response(404,
                                        "Not Found",
                                        "No UE context with id " + ue_context_id,
                                        "CONTEXT_NOT_FOUND");
            }
            mt_domain_selection_counter->Add(1);
            // Disclosed simplification: honestly-empty UeContextInfo -- same "UeContextStore only
            // ever persists {ueContextId}" gap as Namf_Location's ProvideLocationInfo above.
            sbi_gen::UeContextInfo resp_data;
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("PUT",
                     std::string(kMtApiRoot) + "/ue-contexts/{ueContextId}/ue-reachind",
                     [&ue_contexts, &ue_ngap_registry, &mt_enable_reachability_counter](
                         const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             parse_json_body<sbi_gen::EnableUeReachabilityReqData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto ue_context_id = req.path_params.at("ueContextId");
                         if (!ue_contexts.get(ue_context_id).has_value()) {
                             return problem_response(404,
                                                     "Not Found",
                                                     "No UE context with id " + ue_context_id,
                                                     "CONTEXT_NOT_FOUND");
                         }
                         mt_enable_reachability_counter->Add(1);
                         // ADR-0486 increment 4: a UE with a live NGAP association is CM-CONNECTED
                         // and so REACHABLE with no paging (TS 23.502 clause 4.13.3.7). Any other
                         // UE is reported UNREACHABLE -- disclosed: this AMF has no paging
                         // (TS 23.502 clause 4.2.3.3), so the CM-IDLE case of clause 4.13.3.6 step
                         // 4 ends here rather than in a page.
                         sbi_gen::EnableUeReachabilityRspData resp_data;
                         resp_data.reachability.value =
                             ue_ngap_registry.has_live_association(ue_context_id)
                                 ? sbi_gen::UeReachability::REACHABLE
                                 : sbi_gen::UeReachability::UNREACHABLE;
                         json j = resp_data;
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    server.add_route("POST",
                     std::string(kMtApiRoot) + "/ue-contexts/enable-group-reachability",
                     [&mt_enable_group_reachability_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             parse_json_body<sbi_gen::EnableGroupReachabilityReqData>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         mt_enable_group_reachability_counter->Add(1);
                         // Disclosed simplification: honestly-empty ueConnectedList -- no real
                         // per-UE reachability tracking exists to populate it from.
                         sbi_gen::EnableGroupReachabilityRspData resp_data;
                         json j = resp_data;
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    auto default_subscriptions = json::array();  // TS 29.510 table 6.1.6.2.4-1
    if (peers.slice_authentication != nullptr) { // ADR-0907
        default_subscriptions.push_back({{"notificationType", "NSSAA_REAUTH_NOTIFICATION"},
                                         {"callbackUri", peers.self_base + kSliceReauthPath}});
        default_subscriptions.push_back({{"notificationType", "NSSAA_REVOC_NOTIFICATION"},
                                         {"callbackUri", peers.self_base + kSliceRevocationPath}});
    }
    if (peers.reallocation != nullptr) { // ADR-0933
        default_subscriptions.push_back({{"notificationType", "N1_MESSAGES"},
                                         {"callbackUri", peers.self_base + kN1MessagePath},
                                         {"n1MessageClass", "5GMM"}});
    }
    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(
        run_nrf_lifecycle,
        amf_instance_id,
        nrf_base,
        profile_ipv4,
        port,
        json{{"amfRegionId", fmt::format("{:02x}", amf_region_id)},
             {"amfSetId", fmt::format("{:03x}", amf_set_id)},
             {"guamiList",
              json::array({amf::guami_json(
                  own_guami.mcc, own_guami.mnc, amf_region_id, amf_set_id, amf_pointer)})}},
        default_subscriptions);

    // LI IRI-POI (ADR-0377), disabled unless config/amf.json's li_poi.enabled is true. Lives for
    // the process lifetime (main blocks in run_multi_threaded below), so run_ngap_lifecycle's
    // detached thread may hold a raw pointer to it. nullptr keeps the AMF's behaviour unchanged.
    std::unique_ptr<amf::LiPoi> li_poi;
    if (config.contains("li_poi") && config.at("li_poi").value("enabled", false)) {
        const auto& lp = config.at("li_poi");
        amf::LiPoi::Config poi_cfg;
        poi_cfg.x1_bind_address = lp.at("x1_bind_address").get<std::string>();
        poi_cfg.x1_port = lp.at("x1_port").get<std::uint16_t>();
        poi_cfg.ne_identifier = lp.value("ne_identifier", std::string{"amf-poi"});
        poi_cfg.network_function_id = lp.value("network_function_id", amf_instance_id);
        poi_cfg.interception_point_id =
            lp.value("interception_point_id", std::string{"AMF-IRI-POI-1"});
        poi_cfg.mdf2_host = lp.at("mdf2_host").get<std::string>();
        poi_cfg.mdf2_port = lp.at("mdf2_port").get<std::uint16_t>();
        poi_cfg.mdf2_sni = lp.value("mdf2_sni", std::string{});
        poi_cfg.cert_path = CERTS_DIR "/amf/cert.pem";
        poi_cfg.key_path = CERTS_DIR "/amf/key.pem";
        poi_cfg.ca_path = CERTS_DIR "/ca/ca.crt";
        poi_cfg.x1_keepalive_p1_seconds = lp.value("x1_keepalive_p1_seconds", 60);
        poi_cfg.x1_keepalive_p2_seconds = lp.value("x1_keepalive_p2_seconds", 180);
        poi_cfg.x1_keepalive_p3_seconds = lp.value("x1_keepalive_p3_seconds", 300);
        poi_cfg.x1_allow_deactivate_all = lp.value("x1_allow_deactivate_all", true);
        li_poi = std::make_unique<amf::LiPoi>(std::move(poi_cfg));
        li_poi->start();
    }
    // Namf_EventExposure_Notify (ADR-0651): delivers to the subscriptions in amf_event_subs and
    // amf_set_event_subs from the NGAP registration/deregistration/mobility paths. Declared before
    // ngap_thread and destroyed after its join below. The queue bound is a resource limit, not
    // operator policy (REVIEW-5ae0ef1 SUS-02): a full queue drops the event with a warning.
    constexpr std::size_t kEventNotifyQueueCapacity = 1024;
    amf::EventExposureNotifier event_notifier(amf_event_subs,
                                              amf_set_event_subs,
                                              ue_locations,
                                              area_presence,
                                              sbi_core::http2::TlsConfig{
                                                  .cert_path = CERTS_DIR "/amf/cert.pem",
                                                  .key_path = CERTS_DIR "/amf/key.pem",
                                                  .ca_path = CERTS_DIR "/ca/ca.crt",
                                              },
                                              amf_instance_id,
                                              kEventNotifyQueueCapacity);

    // NGAP/N2 (SCTP), its own dedicated thread -- see docs/DECISIONS.md ADR-0030/ADR-0031.
    // ngap_bind_address/ngap_bind_port default (config/amf.json) to 127.0.0.5:38412, matching
    // simulators/ransim/config/gnb.yaml's pre-agreed AMF target exactly (ADR-0016) -- now a real
    // config value (ADR-0077), not an in-source literal.
    //
    // ADR-0394: NOT detached, unlike every other "own dedicated thread" in this file (run_nrf_
    // lifecycle above, or UPF's analogous run_pfcp_lifecycle). Joined below, after
    // run_multi_threaded(ioc) returns -- ue_contexts/ue_ngap_registry/ue_security_contexts/
    // amf_ue_id_index/gnb_associations/peers are all local to this function and about to be
    // destructed by `return 0`'s own stack unwind; run_ngap_lifecycle's own detached
    // per-association threads (unaffected by this join -- they were already real, coordinated
    // shutdown via NgapShutdownCoordinator before this line) read/write every one of those
    // through this same run_ngap_lifecycle thread's own reference parameters until it actually
    // returns. Detaching this thread the way it used to be would let main() destroy all of that
    // while run_ngap_lifecycle's own shutdown-drain (up to 5s, waiting for in-flight associations)
    // was still running -- exactly the race ADR-0394 found and root-caused, one level up from the
    // per-association fix itself.
    // ADR-0908: a peer may have to ask this AMF something before it can answer what an association
    // waits for (the SMF: Namf_Communication_N1N2MessageTransfer), so the SBI server goes on until
    // the associations are done.
    std::atomic<bool> stopping = false;
    sbi_core::on_shutdown_signal([&stopping] { stopping = true; });
    server.add_told_protocol({"NGAP", ::ngap::unknown_parameter}); // ADR-1046
    peers.told = [&server] { return server.told_parameters(); };
    server.add_told_protocol({"NAS", nas_json::unknown_parameter}); // ADR-1050
    amf::nas::on_opened([told = peers.told](const auto& pdu, const auto& plain) {
        amf::ToldMessages::opened(told, pdu, plain);
    });
    std::thread ngap_thread([&] {
        amf::ngap::run_ngap_lifecycle(ngap_bind_address,
                                      ngap_bind_port,
                                      amf_instance_id,
                                      nrf_base,
                                      peers,
                                      ue_contexts,
                                      ue_ngap_registry,
                                      ue_security_contexts,
                                      amf_ue_id_index,
                                      gnb_associations,
                                      amf_region_id,
                                      amf_set_id,
                                      amf_pointer,
                                      li_poi.get(),
                                      &event_notifier);
        sbi_core::stop_on_shutdown_signal(ioc); // N2 may have ended without a signal
        if (stopping) {
            ioc.stop();
        }
    });

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("amf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("amf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded_until_stopped(ioc);
    ngap_thread.join();
    return 0;
}
