// nfs/smf: SMF (Session Management Function), Nsmf_PDUSession /sm-contexts surface.
// Source: specs/5G_APIs-REL-19/TS29502_Nsmf_PDUSession.yaml (commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6). Phase 2's third NF (PROMPT.md/CLAUDE.md order:
// NRF -> AMF -> SMF -> UDM -> UDR -> AUSF -> PCF).
//
// In scope: the /sm-contexts collection -- CreateSMContext (PostSmContexts),
// RetrieveSMContext (RetrieveSmContext), UpdateSMContext (UpdateSmContext),
// ReleaseSMContext (ReleaseSmContext) -- the actual AMF-triggered PDU Session Establishment flow
// (TS 23.502 clause 4.3.2.2.1), agreed with the user as this turn's scope after
// docs/DECISIONS.md ADR-0020 (multipart/related codec) unblocked CreateSMContext, which is
// multipart/related-ONLY per spec (no application/json alternative exists for its request body).
// This turn (see ADR-0029) additionally wires CreateSMContext/ReleaseSMContext to a real PCF --
// SM Policy Association Establishment/Termination (Npcf_SMPolicyControl) -- now that PCF exists
// (ADR-0028); SMF is a real SBI client to PCF here, the same pattern AUSF's turn established for
// calling UDM (ADR-0027).
//
// Deliberately deferred, not dropped:
// - The /pdu-sessions collection (PostPduSessions/UpdatePduSession/ReleasePduSession/
//   RetrievePduSession) -- the I-SMF/inter-SMF roaming scenario, not the standard AMF-triggered
//   flow this turn targets.
// - SendMoData/TransferMoData -- small-data-over-NAS operations, multipart-only, peripheral to
//   the core session lifecycle.
// - UpdateSMContext still does NOT call PCF's UpdateSMPolicy -- kept out of this turn's scope
//   (only Create/Release wired, see ADR-0029) to keep the turn to the two operations CLAUDE.md's
//   stated PDU-session-establishment goal actually needs.
// - AMF is NOT wired to PCF this turn -- AMF has no real NAS/N1 Registration trigger in this
//   build (no NGAP, ADR-0016), so there is no correct place to attach AM Policy Association
//   Establishment yet; deferred rather than attached to the wrong procedure. See ADR-0029.
//
// Disclosed simplifications, real and not hidden:
// - SMF still has no real UPF (N4/PFCP is Phase 3) and no real UDM (subscription data retrieval).
// - CreateSMContext requires supi/pduSessionId/dnn/sNssai to be present even though
//   SmContextCreateData's schema allows them to be absent (e.g. unauthenticated-SUPI edge cases)
//   -- this build's PCF wiring has nothing to fall back to without them, so a request missing any
//   of them gets a 400, not a silent best-effort attempt. See ADR-0029.
// - The PduSessionType SMF sends to PCF is a fixed default (IPV4), not the UE's real requested
//   type -- that's negotiated inside the NAS SM message (n1SmMsg, an opaque binary blob this
//   build never decodes, same class of gap as every other NAS-decoding simplification here).
//   Update, ADR-0655: the SMF now decodes the requested PDU session type, selects IPv4, IPv6 or
//   IPv4v6 on the DNN's pools (pdu_session_type.hpp) and sends the selected type to the PCF.
// - ReleaseSMContext's DeleteSMPolicy call to PCF is best-effort: local release still succeeds
//   (204) even if PCF is unreachable, so a downstream PCF outage can't strand SMF's own cleanup
//   path -- disclosed, not silently swallowed (logged on failure). CreateSMContext, by contrast,
//   fails closed if PCF is unreachable or errors, matching TS 23.502's real intent that SM Policy
//   Association Establishment failure fails PDU session establishment.
// - UpdateSMContext acknowledges (204) without fabricating SmContextUpdatedData content (EBI
//   allocation, N1/N2 info, ...) for every N2SmInfoType except PATH_SWITCH_REQ -- there is
//   nothing real behind those other fields yet. UPDATE (gap-closure, docs/
//   CAPABILITY_GAP_ANALYSIS.md task #101, ADR-0092): PATH_SWITCH_REQ now has real behavior --
//   decodes the real, AMF-relayed PathSwitchRequestTransfer (n2SmInfo), issues a real PFCP
//   Session Modification creating this project's first-ever real downlink PDR/FAR (with a real
//   TS 29.244 §8.2.56 Outer Header Creation pointing GTP-U at the new gNB), and returns a real
//   PathSwitchRequestAcknowledgeTransfer carrying UPF's own real N3 uplink F-TEID. Real, disclosed
//   scope: the downlink PDR's own match criteria is SourceInterface-only (no UE IP Address IE --
//   this project has never allocated/tracked a real UE IP address anywhere, a real, deeper,
//   separate gap found while scoping this ADR); the other 20 real N2SmInfoType values (PDU_RES_*,
//   HANDOVER_*, ...) remain unreal. AMF's own PathSwitchRequest handler (ADR-0090) does NOT yet
//   call this endpoint -- that relay wiring (plus persisting the SM context ref somewhere AMF can
//   retrieve it across associations) is real, separate, deliberately deferred scope, not built
//   this pass.
// - Error responses use the generic ProblemDetails shape (sbi_core::http2::problem_response,
//   application/problem+json) rather than each operation's bespoke *Error schema
//   (SmContextCreateError, SmContextUpdateError) -- same simplification NRF/AMF already use.
//
// Phase 4 addition (see nfs/chf/src/main.cpp's own file header for CHF's approved scope): SMF
// calls CHF's real Nchf_ConvergedCharging_Create at N40, right after the N4 Session Establishment
// call, using a hardcoded base URL (kChfBase) -- matching this file's own existing pattern for
// PCF/AMF (kPcfBase/kAmfBase), not the Nnrf_NFDiscovery path Stage 2's UPF discovery used (that
// was explicitly the "first real use of this NRF capability", see ADR-0041; every other NF-to-NF
// call in this file, before and after, uses a hardcoded base URL). Best-effort/non-fatal, same
// discipline as the N4 Session Establishment call right above it in CreateSMContext's handler --
// no real billing/quota dependency exists yet for a charging-data failure to correctly block on.
//
// P4.2 rename (see nfs/chf/src/main.cpp's own file header for the full explanation): every
// `sbi_gen::ChargingDataRequest`/`ChargingDataResponse`/`MultipleUnitUsage`/`UsedUnitContainer`/
// `NFIdentification`/`NodeFunctionality` reference in this file is now suffixed
// `_Nchf_ConvergedCharging` -- a real sbi-codegen schema-name collision with the newly-added
// Nchf_OfflineOnlyCharging service, not a functional change. Verified via full rebuild + 146/146
// tests, including this file's own real integration test (test_smf_pdu_session.cpp).
//
// UPDATE (ADR-0201, gap-closure task #160): the two SMF services explicitly deferred above are
// now real, closing a Tier-A gap (neither YAML was in the sbi-codegen pilot set at all):
// - TS29508_Nsmf_EventExposure.yaml (api root /nsmf-event-exposure/v1): all 4 operations, real
//   full subscription CRUD backed by a new EventSubscriptionStore (event_subscription_store.hpp
//   -- same real assign-id/store/remove shape as SmContextStore above, kept as a separate type
//   since an event subscription is a genuinely distinct resource from an SM context). Real
//   structural validation via the generated `NsmfEventExposure` DTO (required
//   `notifId`/`notifUri`/`eventSubs`). Disclosed: no real event notification delivery exists (same
//   gap class as AMF's own subscription types, ADR-0199/ADR-0200) -- subscriptions are stored and
//   can be created/read/replaced/removed for real, but nothing in this build ever fires one, since
//   none of the real `SmfEvent` values (AC_TY_CH, UP_PATH_CH, PDU_SES_REL, ...) have a trigger
//   path wired to them.
// - TS29542_Nsmf_NIDD.yaml (api root /nsmf-nidd/v1): Deliver, real multipart-only structural
//   validation of `DeliverReqData`'s required `mtData`, then checks whether the path's
//   `pduSessionRef` matches a live SM context. Disclosed, deliberate simplification: this
//   project's only real concept of a "live PDU session" is `SmContextStore`'s own
//   `smContextRef`-keyed resource (TS29502_Nsmf_PDUSession.yaml) -- `Nsmf_NIDD`'s own
//   `pduSessionRef` path parameter is treated as referring to that same id space, since there is
//   no separate real "pdu-sessions" resource anywhere else in this build to check against instead.
//   Real 404 if no match; real 204 if found -- disclosed: no real NAS/5G-SM Non-IP-Data-Delivery
//   pipeline exists to actually push the MT data to a UE, same class of gap as every other
//   NAS-adjacent simplification in this file.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/charging_facts.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/told_parameters.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <sys/socket.h>
#include <thread>
#include <unordered_map>

#include "TS26510_CommonData_grp.hpp"
#include "TS29542_Nsmf_NIDD.hpp"
#include "TS29556_Neasdf_DNSContext.hpp"
#include "ambr.hpp"
#include "charging_sessions.hpp"
#include "charging_update_queue.hpp"
#include "chf_requests.hpp"
#include "congestion.hpp"
#include "dl_data_paging.hpp"
#include "downlink_rule.hpp"
#include "edge_dns.hpp"
#include "ee_relay.hpp"
#include "epco.hpp"
#include "event_subscription_store.hpp"
#include "handover.hpp"
#include "li_poi.hpp"
#include "n16.hpp"
#include "n2_sm_info.hpp"
#include "n4u.hpp"
#include "nas_5gsm_codec.hpp"
#include "nf_profile.hpp"
#include "ngap_core/ngap_codec.hpp"
#include "no_quota.hpp"
#include "offloading.hpp"
#include "pcc_flows.hpp"
#include "pdu_session_charging_info.hpp"
#include "pdu_session_modification.hpp"
#include "pdu_session_type.hpp"
#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/pfcp_json.hpp"
#include "pfcp_core/session_ies.hpp"
#include "pfcp_peer.hpp"
#include "policy_during_setup.hpp"
#include "qos_mon_producer.hpp"
#include "relay_rules.hpp"
#include "roaming_charging.hpp"
#include "session_subscription.hpp"
#include "slice_places.hpp"
#include "sm_context_store.hpp"
#include "told_messages.hpp"
#include "turns.hpp"
#include "ue_ip_pool.hpp"
#include "upf_pool.hpp"
#include "uplink_classifier.hpp"
#include "usage_reporting.hpp"
#include "uuaa.hpp"
#include "vn_groups.hpp"

// docs/DECISIONS.md ADR-0077 -- no hardcoded deployment literal in source.
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #101, ADR-0092): real NGAP PER codec for the
// PathSwitchRequestTransfer/PathSwitchRequestAcknowledgeTransfer transparent containers AMF
// relays verbatim as n2SmInfo -- see nfs/smf/CMakeLists.txt's own comment for why this is a real,
// legitimate shared-library dependency (ngap_generated), not an NF-private-header violation.
extern "C" {
#include <AssociatedQosFlowItem.h>
#include <AssociatedQosFlowList.h>
#include <Cause.h>
#include <GTPTunnel.h>
#include <HandoverCommandTransfer.h>
#include <HandoverPreparationUnsuccessfulTransfer.h>
#include <HandoverRequestAcknowledgeTransfer.h>
#include <HandoverResourceAllocationUnsuccessfulTransfer.h>
#include <NonDynamic5QIDescriptor.h>
#include <PDUSessionResourceModifyConfirmTransfer.h>
#include <PDUSessionResourceModifyIndicationTransfer.h>
#include <PDUSessionResourceModifyResponseTransfer.h>
#include <PDUSessionResourceModifyUnsuccessfulTransfer.h>
#include <PDUSessionResourceNotifyReleasedTransfer.h>
#include <PDUSessionResourceNotifyTransfer.h>
#include <PDUSessionResourceReleaseCommandTransfer.h>
#include <PDUSessionResourceReleaseResponseTransfer.h>
#include <PDUSessionResourceSetupRequestTransfer.h>
#include <PDUSessionResourceSetupResponseTransfer.h>
#include <PDUSessionResourceSetupUnsuccessfulTransfer.h>
#include <PDUSessionType.h>
#include <PathSwitchRequestAcknowledgeTransfer.h>
#include <PathSwitchRequestSetupFailedTransfer.h>
#include <PathSwitchRequestTransfer.h>
#include <PathSwitchRequestUnsuccessfulTransfer.h>
#include <QosFlowAcceptedItem.h>
#include <QosFlowAcceptedList.h>
#include <QosFlowAddOrModifyResponseItem.h>
#include <QosFlowAddOrModifyResponseList.h>
#include <QosFlowListWithCause.h>
#include <QosFlowModifyConfirmItem.h>
#include <QosFlowModifyConfirmList.h>
#include <QosFlowPerTNLInformation.h>
#include <QosFlowSetupRequestItem.h>
#include <QosFlowSetupRequestList.h>
#include <QosFlowWithCauseItem.h>
#include <SecondaryRATDataUsageReportTransfer.h>
#include <UEContextResumeRequestTransfer.h>
#include <UEContextResumeResponseTransfer.h>
#include <UEContextSuspendRequestTransfer.h>
#include <UPTransportLayerInformation.h>
#include <asn_application.h>
#include <per_decoder.h>
#include <per_encoder.h>
}

namespace {

// The UPF's PFCP port. Set ONCE in main() from config/smf.json (`upf_pfcp_port`, env
// SMF_UPF_PFCP_PORT) before the server starts; read by every N4 endpoint construction below.
// Was pfcp_core::kPfcpPort straight from the dictionary -- the IANA value, but a hardcoded port
// nonetheless, and the user's standing mandate is that every port is configurable outside code.
// A namespace-scope value rather than a parameter because the four sites sit in four lambdas with
// four capture lists, and this is written exactly once before any of them can run.
std::uint16_t g_upf_pfcp_port = 0;
// ADR-0806: the Inactivity Detection Time (TS 29.244 8.2.18, seconds) put in every URR that
// measures duration; config/smf.json usage_inactivity_detection_time_s, set once at start-up.
std::uint32_t g_usage_inactivity_detection_s = 2;

// Real Aligned PER (X.691) encode/decode of a single ASN.1 type -- the exact same underlying
// asn1c runtime entry points nfs/amf/src/ngap_codec.cpp's own per_encode/decode_value use (see
// its own comment on ADR-0031's Aligned PER patch), reimplemented locally here rather than
// reaching into AMF's private ngap_codec.{hpp,cpp} (CLAUDE.md's "no NF includes another NF's
// private headers" rule) -- both this project's own two real, independent uses of the shared
// ngap_generated library.
std::vector<std::uint8_t> ngap_per_encode(const asn_TYPE_descriptor_s* type_descriptor,
                                          const void* value) {
    void* buffer = nullptr;
    const ssize_t encoded = aper_encode_to_new_buffer(type_descriptor, nullptr, value, &buffer);
    if (encoded < 0 || buffer == nullptr) {
        return {};
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(encoded));
    std::memcpy(out.data(), buffer, out.size());
    std::free(buffer);
    return out;
}

void* ngap_per_decode(const asn_TYPE_descriptor_s* type_descriptor,
                      const std::vector<std::uint8_t>& bytes) {
    void* out = nullptr;
    const asn_dec_rval_t rv =
        aper_decode_complete(nullptr, type_descriptor, &out, bytes.data(), bytes.size());
    if (rv.code != RC_OK) {
        if (out != nullptr) {
            ASN_STRUCT_FREE(*type_descriptor, out);
        }
        return nullptr;
    }
    return out;
}

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/smf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/smf/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "SMF";
// No real service-to-rating-group mapping exists in this codebase (that's TS 32.298/32.299
// charging-characteristics configuration, not modeled here) -- every PDU session's usage is
// charged under this one fixed rating group, disclosed here and in ADR-0048, same category of
// simplification as PCF's own fixed-default policy (ADR-0028).
constexpr std::int64_t kDefaultRatingGroup = 1;
constexpr const char* kApiRoot = "/nsmf-pdusession/v1";
// ADR-0922: the resources that this SMF as V-SMF or I-SMF gives to the anchor SMF for its
// callbacks (vsmfPduSessionUri, ismfPduSessionUri: the serving SMF chooses their form).
constexpr const char* kPassedSessions = "/nsmf-pdusession/v1/passed-pdu-sessions";
constexpr const char* kSubscriptionChangeCallback = "/nsmf-callback/v1/sm-data-change"; // ADR-0876
// TS29508_Nsmf_EventExposure.yaml / TS29542_Nsmf_NIDD.yaml own real api roots (ADR-0201),
// confirmed via each YAML's own `servers:` block.
constexpr const char* kEventExposureApiRoot = "/nsmf-event-exposure/v1";
constexpr const char* kNiddApiRoot = "/nsmf-nidd/v1";
// This build only ever creates one URR per session (Stage 1) -- shared here, not redefined
// per-function, since Stage 5's real Update URR needs to reference the exact same ID Stage 1's
// Create URR used.
constexpr std::uint32_t kUrrId = 1;
// ADR-0308: this session's QER id. Distinct from kUrrId's namespace -- TS 29.244 gives QER, URR
// and FAR ids their own id spaces, so reusing the value 1 here is correct, not a collision.
constexpr std::uint32_t kQerId = smf::pcc::kSessionQerId;

// ADR-0878: in an SM context whose UPF on N3 is an uplink classifier, the N4 session at the anchor
// UPF: upSeid, cpSeid, upfIp, upfId. The keys of the same names beside it are the classifier's.
constexpr const char* kAnchorKey = "anchor";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/amf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019).
// The thread is a std::jthread that main() stops and joins before it returns, as the UDR's
// (ADR-0757): detached, it could still be inside OpenSSL while the exit handlers freed OpenSSL's
// locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& smf_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       std::uint16_t sbi_port,
                       const json& served_slices,
                       const json& served_tais) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", smf_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    const json profile = smf::nf_profile(
        smf_instance_id, profile_ipv4, sbi_port, kHeartbeatSeconds, served_slices, served_tais);

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + smf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();

        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("smf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("smf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = smf_instance_id,
                                   .profile = profile,
                                   .log_name = "smf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// The UPFs the NRF knows (Nnrf_NFDiscovery); nullopt when it does not answer.
std::optional<std::vector<smf::UpfProfile>> discover_upfs(sbi_core::http2::Client& http_client,
                                                          sbi_core::OAuth2Client& oauth,
                                                          const std::string& nrf_base) {
    const auto token = oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("smf: OAuth2 token fetch failed for UPF discovery: {}", token.error());
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = nrf_base + "/nnrf-disc/v1/nf-instances?target-nf-type=UPF&requester-nf-type=SMF";
    req.headers.emplace("authorization", "Bearer " + *token);
    const auto resp = http_client.send(req);
    if (!resp.has_value() || resp->status != 200) {
        spdlog::warn("smf: Nnrf_NFDiscovery for UPF failed, retrying");
        return std::nullopt;
    }
    try {
        return smf::upfs_from(json::parse(resp->body));
    } catch (const json::exception& e) {
        spdlog::warn("smf: malformed Nnrf_NFDiscovery response: {}", e.what());
        return std::nullopt;
    }
}

// Real PFCP/N4 Association Setup with UPF (TS 29.244 SS6.2.6.2/SS7.4.4.1-2) -- Stage 2 of
// docs/DECISIONS.md's Phase 3 staged plan (ADR-0041). Runs on its own dedicated thread doing
// blocking UDP I/O, same discipline as nfs/upf/src/main.cpp's own PFCP loop and every other
// blocking-transport thread in this project (ADR-0006/ADR-0030). Retries the whole procedure
// (T1 timer + N1 retries per TS 29.244 SS6.4, both this build's own reasonable fixed choices --
// the spec leaves the exact values implementation-specific) until UPF replies with Cause=accepted.
// ADR-0859: the SMF's PFCP Node ID and CP F-SEID address (config/smf.json `pfcp_advertised_ipv4`,
// env SMF_PFCP_ADVERTISED_IPV4), set once in main() before the PFCP threads start. It was a
// hardcoded 127.0.0.1, which a UPF on another host cannot use.
sbi_core::Ipv4 g_pfcp_node_ipv4{};

// The Recovery Time Stamp of this SMF (TS 29.244 8.2.65): when it started, the same in every
// message.
const std::time_t g_started_at = std::time(nullptr);

std::atomic<std::uint64_t> g_next_cp_seid{1};

// The SMF's own address as it appears in the CP F-SEID IE (dotted quad).
std::string smf_node_address() {
    return sbi_core::ipv4_to_string(g_pfcp_node_ipv4);
}

// ADR-0050 Stage 3: what a real Sx Session Report Request's SEID resolves to -- the pieces
// perform_n40_charging_data_update needs to build a real Nchf_ConvergedCharging_Update call.
// `cp_seid` is the same value perform_n4_session_establishment generated and sent as the CP
// F-SEID at Session Establishment (UPF's Stage 2 code echoes it back verbatim as the Session
// Report Request's header SEID, per TS 29.244's addressing rule already relied on elsewhere in
// this file). Written by CreateSMContext's handler (the ioc thread); read from PfcpPeer's own
// receive thread when a report arrives -- hence the mutex, same reasoning as
// nfs/upf/src/main.cpp's TeidSessionStore.
struct CpSeidSessionInfo {
    std::string supi;
    std::string charging_data_ref;
    // ADR-0050 Stage 5: what a later real Session Modification Request (pushing a re-authorized
    // quota back to UPF) needs -- the UP function's own F-SEID for this session (the header SEID
    // a CP-originated session-related message must carry, per this file's own established
    // addressing-rule comment) and the UPF IP to send it to.
    std::uint64_t up_seid = 0;
    std::string upf_ip;
    // ADR-0745: rating group per URR id (the session URR kUrrId plus one per charged SDF flow), so
    // a usage report is charged to its own rating group.
    std::map<std::uint32_t, std::int64_t> urr_rating_groups;
    std::map<std::uint32_t, std::uint32_t> urr_qers; // ADR-0830: the QER gating each URR's flow
    // ADR-0753: the session's PDU Session Charging Information, sent on every Update.
    std::optional<sbi_gen::PDUSessionChargingInformation_Nchf_ConvergedCharging> pdu_charging;
    // ADR-0806: the URRs provisioned with a time grant and no volume grant, re-armed on time only.
    std::set<std::uint32_t> time_only_urrs;
};

json to_json(const CpSeidSessionInfo& info) {
    json out{{"supi", info.supi},
             {"ref", info.charging_data_ref},
             {"upSeid", info.up_seid},
             {"upfIp", info.upf_ip},
             {"ratingGroups", info.urr_rating_groups},
             {"qers", info.urr_qers},
             {"timeOnly", info.time_only_urrs}};
    if (info.pdu_charging.has_value()) {
        out["pduCharging"] = json(*info.pdu_charging);
    }
    return out;
}

CpSeidSessionInfo cp_seid_session_from(const json& saved) {
    CpSeidSessionInfo info;
    saved.at("supi").get_to(info.supi);
    saved.at("ref").get_to(info.charging_data_ref);
    saved.at("upSeid").get_to(info.up_seid);
    saved.at("upfIp").get_to(info.upf_ip);
    saved.at("ratingGroups").get_to(info.urr_rating_groups);
    saved.at("qers").get_to(info.urr_qers);
    saved.at("timeOnly").get_to(info.time_only_urrs);
    if (const auto it = saved.find("pduCharging"); it != saved.end()) {
        info.pdu_charging =
            it->get<sbi_gen::PDUSessionChargingInformation_Nchf_ConvergedCharging>();
    }
    return info;
}

// With a StateMap it survives a restart (ADR-0873).
class CpSeidSessionStore {
public:
    explicit CpSeidSessionStore(nf_config::StateMap* state) : state_(state) {
        if (state_ != nullptr) {
            for (const auto& [seid, text] : state_->load()) {
                sessions_.emplace(std::stoull(seid), cp_seid_session_from(json::parse(text)));
            }
        }
    }

    void put(std::uint64_t cp_seid, CpSeidSessionInfo info) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = sessions_.insert_or_assign(cp_seid, std::move(info)).first;
        save(*it);
    }

    // std::nullopt if no session was ever registered for this cp_seid. Pure read -- the real
    // per-ChargingDataRef invocation-sequence counter this used to also track here has moved to
    // ChargingDataInvocationSeqStore (see its own comment for why: a session with no granted quota
    // never gets an entry here at all, but its ChargingDataRef can still be Released, so invocation
    // sequencing can't be keyed by cp_seid).
    std::optional<CpSeidSessionInfo> get(std::uint64_t cp_seid) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = sessions_.find(cp_seid);
        if (it == sessions_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    // ADR-0837: a charged SDF flow added to or taken from a running session, so its usage reports
    // are charged to its rating group and its gate can be closed. Nothing for an unknown session.
    void put_flow_urr(std::uint64_t cp_seid,
                      std::uint32_t urr_id,
                      std::int64_t rating_group,
                      std::uint32_t qer_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = sessions_.find(cp_seid); it != sessions_.end()) {
            it->second.urr_rating_groups[urr_id] = rating_group;
            it->second.urr_qers[urr_id] = qer_id;
            save(*it);
        }
    }
    void remove_flow_urr(std::uint64_t cp_seid, std::uint32_t urr_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = sessions_.find(cp_seid); it != sessions_.end()) {
            it->second.urr_rating_groups.erase(urr_id);
            it->second.urr_qers.erase(urr_id);
            save(*it);
        }
    }

    // ADR-0522: the N4 session is gone at release, so its entry goes too.
    void remove(std::uint64_t cp_seid) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (sessions_.erase(cp_seid) > 0 && state_ != nullptr) {
            state_->remove(std::to_string(cp_seid));
        }
    }

private:
    void save(const std::pair<const std::uint64_t, CpSeidSessionInfo>& entry) {
        if (state_ != nullptr) {
            state_->put(std::to_string(entry.first), to_json(entry.second).dump());
        }
    }

    std::mutex mutex_;
    std::unordered_map<std::uint64_t, CpSeidSessionInfo> sessions_;
    nf_config::StateMap* state_;
};

std::vector<std::uint8_t> pfcp_node_request(pfcp_core::MessageType type,
                                            std::uint32_t sequence_number,
                                            const std::vector<std::uint8_t>& ies) {
    pfcp_core::Header header;
    header.has_seid = false;
    header.message_type = type;
    header.sequence_number = sequence_number;
    auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
    pdu.insert(pdu.end(), ies.begin(), ies.end());
    return pdu;
}

std::optional<std::time_t> recovery_in(const std::vector<pfcp_core::Ie>& ies) {
    const auto* ie =
        pfcp_core::find_ie(ies, static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp));
    return ie != nullptr ? pfcp_core::decode_recovery_time_stamp(ie->value) : std::nullopt;
}

// TS 29.244 6.2.6.2 / 7.4.4.1. False when the UPF did not accept.
// ADR-0873, 6.2.6.2.1: when it has sessions of this SMF's earlier run, it is asked to keep them.
// `on_lost` is told when it has not.
bool associate_upf(smf::PfcpPeer& pfcp_peer,
                   smf::UpfPool& pool,
                   const smf::UpfPool::Upf& upf,
                   const std::function<void(const std::string&)>& on_lost) {
    if (g_pfcp_node_ipv4[0] == 127 && !boost::asio::ip::make_address(upf.ipv4).is_loopback()) {
        spdlog::error(
            "smf: pfcp_advertised_ipv4 is {}, which the UPF at {} cannot reach; set it to "
            "this SMF's address on N4",
            smf_node_address(),
            upf.ipv4);
    }
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                         pfcp_core::encode_node_id_ipv4(g_pfcp_node_ipv4));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                         pfcp_core::encode_recovery_time_stamp(g_started_at));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::CpFunctionFeatures),
                         pfcp_core::encode_cp_function_features_none());
    const bool retain = pool.has_restored(upf.ipv4);
    if (retain) { // Table 7.4.4.1-2: without an address in it, all sessions
        pfcp_core::encode_ie(
            ies, static_cast<std::uint16_t>(pfcp_core::IeType::SessionRetentionInformation), {});
    }
    const auto sequence_number = pfcp_peer.allocate_sequence_number();
    const auto answer = pfcp_peer.send_request_and_await_response(
        {boost::asio::ip::make_address(upf.ipv4), g_upf_pfcp_port},
        pfcp_node_request(pfcp_core::MessageType::AssociationSetupRequest, sequence_number, ies),
        pfcp_core::MessageType::AssociationSetupResponse,
        sequence_number,
        "Association Setup");
    const auto answer_ies = answer.has_value() ? pfcp_core::decode_ies(*answer) : std::nullopt;
    const auto* cause_ie =
        answer_ies.has_value()
            ? pfcp_core::find_ie(*answer_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Cause))
            : nullptr;
    const auto cause =
        cause_ie != nullptr ? pfcp_core::decode_cause(cause_ie->value) : std::nullopt;
    if (!cause.has_value() || *cause != pfcp_core::Cause::RequestAccepted) {
        spdlog::warn("smf: PFCP Association Setup with UPF {} at {} did not succeed (cause={})",
                     upf.id,
                     upf.ipv4,
                     cause.has_value() ? static_cast<int>(*cause) : -1);
        return false;
    }
    // Table 8.2.25-1: PDIU, octet 6 bit 2.
    const auto* features = pfcp_core::find_ie(
        *answer_ies, static_cast<std::uint16_t>(pfcp_core::IeType::UpFunctionFeatures));
    const bool traffic_endpoints =
        features != nullptr && features->value.size() > 1 && (features->value[1] & 0x02) != 0;
    // The same table: GCOM, octet 7 bit 8.
    const bool vn_groups =
        features != nullptr && features->value.size() > 2 && (features->value[2] & 0x80) != 0;
    pool.associated(upf.ipv4, recovery_in(*answer_ies), traffic_endpoints, vn_groups);
    spdlog::info("smf: PFCP Sx Association established with UPF at {} ({})", upf.ipv4, upf.id);
    if (retain) {
        pool.restored_settled(upf.ipv4);
        const auto* flags = pfcp_core::find_ie(
            *answer_ies, static_cast<std::uint16_t>(pfcp_core::IeType::PfcpAsRspFlags));
        if (flags != nullptr && pfcp_core::decode_sessions_retained(flags->value)) {
            spdlog::info("smf: the UPF at {} still has the sessions", upf.ipv4);
        } else {
            on_lost(upf.ipv4);
        }
    }
    return true;
}

// TS 29.244 6.2.2. False when the UPF does not answer, or answers that it started again.
bool upf_alive(smf::PfcpPeer& pfcp_peer, smf::UpfPool& pool, const smf::UpfPool::Upf& upf) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                         pfcp_core::encode_recovery_time_stamp(g_started_at));
    const auto sequence_number = pfcp_peer.allocate_sequence_number();
    const auto answer = pfcp_peer.send_request_and_await_response(
        {boost::asio::ip::make_address(upf.ipv4), g_upf_pfcp_port},
        pfcp_node_request(pfcp_core::MessageType::HeartbeatRequest, sequence_number, ies),
        pfcp_core::MessageType::HeartbeatResponse,
        sequence_number,
        "Heartbeat");
    if (!answer.has_value()) {
        spdlog::error("smf: UPF {} at {} is lost: no answer to PFCP Heartbeat", upf.id, upf.ipv4);
        return false;
    }
    const auto answer_ies = pfcp_core::decode_ies(*answer);
    const auto recovery = answer_ies.has_value() ? recovery_in(*answer_ies) : std::nullopt;
    if (recovery.has_value() && !pool.same_run(upf.ipv4, *recovery)) {
        spdlog::error(
            "smf: UPF {} at {} started again and has lost its sessions", upf.id, upf.ipv4);
        return false;
    }
    return true;
}

// ADR-0872: keeps the pool: looks at the NRF, associates, and sends heartbeats. `on_lost` gets the
// address of a UPF whose sessions are gone.
void run_pfcp_lifecycle(const std::string& smf_instance_id,
                        const std::string& nrf_base,
                        smf::UpfPool& pool,
                        smf::PfcpPeer& pfcp_peer,
                        std::chrono::seconds heartbeat_interval,
                        const std::function<void(const std::string&)>& on_lost,
                        std::atomic<bool>& stop_requested) {
    sbi_core::http2::Client http_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    sbi_core::OAuth2Client oauth(
        http_client, nrf_base + "/oauth2/token", smf_instance_id, "nnrf-disc", "NRF");
    using Clock = std::chrono::steady_clock;
    auto next_discovery = Clock::now();
    auto next_heartbeat = Clock::now() + heartbeat_interval;
    // ADR-0873: how long a UPF with sessions of the run before may take to come back.
    const auto wait_until = Clock::now() + 3 * heartbeat_interval;
    while (!stop_requested.load()) {
        if (Clock::now() >= next_discovery) {
            if (const auto upfs = discover_upfs(http_client, oauth, nrf_base); upfs.has_value()) {
                pool.discovered(*upfs);
            }
            for (const auto& upf : pool.without_association()) {
                if (stop_requested.load()) {
                    return;
                }
                if (!associate_upf(pfcp_peer, pool, upf, on_lost) && Clock::now() >= wait_until &&
                    pool.has_restored(upf.ipv4)) {
                    pool.restored_settled(upf.ipv4);
                    on_lost(upf.ipv4);
                }
            }
            const bool none = pool.with_association().empty();
            if (none) {
                spdlog::info("smf: no UPF registered with NRF and associated yet, looking again");
            }
            next_discovery = Clock::now() + (none ? std::chrono::seconds(2) : heartbeat_interval);
        }
        if (Clock::now() >= next_heartbeat) {
            for (const auto& upf : pool.with_association()) {
                if (stop_requested.load()) {
                    return;
                }
                if (!upf_alive(pfcp_peer, pool, upf)) {
                    pool.lost(upf.ipv4);
                    on_lost(upf.ipv4);
                    next_discovery = Clock::now();
                }
            }
            next_heartbeat = Clock::now() + heartbeat_interval;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
}

// Real N4 Session Establishment (TS 29.244 §7.5.2/§7.5.3, ADR-0042), SMF's side. Builds one
// uplink PDR (PDR ID=1, Source Interface=Access, F-TEID CH-requested so UPF allocates its own
// local GTP-U endpoint) associated with one FAR (FAR ID=1, Apply Action=FORW, Destination
// Interface=Core) -- the minimal real slice TS 23.502's PDU Session Establishment needs. No
// downlink PDR/FAR: that needs the gNB's N3 GTP-U endpoint (NGAP PDU Session Resource Setup,
// still not implemented -- see nfs/upf/src/main.cpp's own disclosure). Best-effort: failure is
// logged, not fatal to CreateSMContext's own 201 response, same discipline ADR-0038 already
// established for the N1N2MessageTransfer call below this one in the handler.
//
// ADR-0050 Stage 1: if granted_total_volume_octets is set (a real grant from CHF's rating engine,
// ADR-0048), also creates one URR (URR ID=1, volume-based measurement) and associates it with the
// uplink PDR via Create PDR's own optional URR ID field (TS 29.244 §7.5.2.2's real table -- "This
// IE shall be present if a measurement action shall be applied to packets matching this PDR"),
// with Volume Threshold set to quota_threshold_percent of the granted quota (ADR-0891) and Volume
// Quota set to the full granted amount.
//
// ADR-0050 Stage 3: returns the real CP F-SEID this call generated (instead of plain bool) on
// success, so CreateSMContext's handler can register it in CpSeidSessionStore -- the only way to
// resolve a later, real Session Report Request's header SEID back to this session's
// ChargingDataRef for a real Nchf_ConvergedCharging_Update call.
struct N4EstablishmentResult {
    std::uint64_t cp_seid = 0;
    // ADR-0050 Stage 5: the UP function's own F-SEID, needed to address a later real Session
    // Modification Request back to this exact session -- TS 29.244's addressing rule this file
    // already relies on elsewhere means a CP-originated session-related message's header SEID must
    // carry the *receiving* entity's own SEID, i.e. UPF's, not SMF's own cp_seid.
    std::uint64_t up_seid = 0;
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #101, ADR-0092): UPF's own real, allocated
    // N3 (uplink GTP-U) TEID + IPv4 -- computed by this function already (CreatedPdr's own
    // F-TEID) but, before this ADR, discarded after only being logged. Real, load-bearing use: a
    // real PathSwitchRequestAcknowledgeTransfer's own `uL-NGU-UP-TNLInformation` needs UPF's real
    // N3 receive endpoint, not a fabricated one -- see handle_update_sm_context's own
    // PATH_SWITCH_REQ branch.
    std::optional<std::uint32_t> ul_teid;
    std::optional<std::array<std::uint8_t, 4>> ul_ipv4;
    std::map<std::uint16_t, smf::ulcl::Tunnel> tunnels; // every allocated F-TEID, by PDR ID
};

// ADR-0260: rebuild a Cause for an outgoing transfer from a decoded incoming one, so SMF echoes
// the cause NG-RAN actually reported instead of inventing one. The five real CHOICE arms are
// enumerated longs, so this is a value copy. The sixth, `choice_Extensions`, is a pointer into
// the decoded structure: shallow-copying it would double-free on the outgoing transfer's own
// free, and this codec has no deep-copy helper. An extension-coded Cause therefore returns false
// and the caller answers 500 rather than substituting a cause value SMF made up.
bool copy_cause(const Cause_t& in, Cause_t& out) {
    switch (in.present) {
        case Cause_PR_radioNetwork:
            out.choice.radioNetwork = in.choice.radioNetwork;
            break;
        case Cause_PR_transport:
            out.choice.transport = in.choice.transport;
            break;
        case Cause_PR_nas:
            out.choice.nas = in.choice.nas;
            break;
        case Cause_PR_protocol:
            out.choice.protocol = in.choice.protocol;
            break;
        case Cause_PR_misc:
            out.choice.misc = in.choice.misc;
            break;
        default:
            return false;
    }
    out.present = in.present;
    return true;
}

// ADR-0260: the N2SmInfoType values SMF really receives, validates by decoding, and acknowledges
// with 204 because they carry no instruction SMF can act on beyond what it records. Decoding is
// not ceremony: it is what makes a malformed transfer a 400 instead of a silently accepted 204.
struct AckOnlyN2SmInfo {
    const std::string* type_value;
    asn_TYPE_descriptor_t* descriptor;
    const char* transfer_name;
};

// ADR-0259: a real NG-RAN GTP-U endpoint, read out of an NGAP UPTransportLayerInformation.
// Returns std::nullopt when the CHOICE is not a gTPTunnel or the address/TEID are not the real
// 4-octet IPv4 shape -- callers answer 400 rather than guessing at a tunnel.
struct GtpTunnelEndpoint {
    std::array<std::uint8_t, 4> ipv4{};
    std::uint32_t teid{};
};

std::optional<GtpTunnelEndpoint> read_gtp_tunnel(const UPTransportLayerInformation_t* tnl) {
    if (tnl == nullptr || tnl->present != UPTransportLayerInformation_PR_gTPTunnel ||
        tnl->choice.gTPTunnel == nullptr) {
        return std::nullopt;
    }
    const auto* gtp_tunnel = tnl->choice.gTPTunnel;
    if (gtp_tunnel->transportLayerAddress.size != 4 || gtp_tunnel->gTP_TEID.size != 4) {
        return std::nullopt;
    }
    GtpTunnelEndpoint endpoint;
    std::copy(gtp_tunnel->transportLayerAddress.buf,
              gtp_tunnel->transportLayerAddress.buf + 4,
              endpoint.ipv4.begin());
    endpoint.teid = (static_cast<std::uint32_t>(gtp_tunnel->gTP_TEID.buf[0]) << 24) |
                    (static_cast<std::uint32_t>(gtp_tunnel->gTP_TEID.buf[1]) << 16) |
                    (static_cast<std::uint32_t>(gtp_tunnel->gTP_TEID.buf[2]) << 8) |
                    static_cast<std::uint32_t>(gtp_tunnel->gTP_TEID.buf[3]);
    return endpoint;
}

// ADR-0259: every N2SmInfoType that hands SMF a new NG-RAN downlink endpoint needs exactly the
// same real UPF consequence -- repoint the downlink FAR's OuterHeaderCreation at it. ADR-0092
// built that inline for PATH_SWITCH_REQ; four more values need it verbatim, so it lives here once
// rather than five times. Returns an error string on refusal, std::nullopt on success.
//
// ADR-0642: the PFCP IEs (downlink PDR, FAR and, when the session has none yet, the session QER)
// are built by downlink_rule.cpp.

// ADR-0881: in the SM context, the F-TEIDs of N4-u: the SMF's TEID, and the UPF's TEID and address.
constexpr const char* kSmfN4uTeidKey = "n4uTeid";
constexpr const char* kUpfN4uTeidKey = "upfN4uTeid";
constexpr const char* kUpfN4uIpv4Key = "upfN4uIpv4";
// ADR-0929: the session's 5G VN group, {"instance", "n6"}.
constexpr const char* kVnGroupKey = "vnGroup";

// ADR-0642: what install_downlink_far needs from the SM context: the UE's addresses ("ueIpv4",
// ADR-0525, and "ueIpv6Prefix"), the default QoS flow's QFI ("qosFlow.qfi", stored at
// establishment) and whether the session QER exists yet ("qerInstalled", ADR-0328). A context from
// before ADR-0642 has no "qosFlow" and gets QFI 1, the value the handover path used to hard-code.
struct DownlinkMatch {
    pfcp_core::UeAddresses ue;
    // ADR-0881: the UPF has no F-TEID yet for what the SMF sends to the UE.
    bool needs_n4u = false;
    std::uint8_t qfi = 1;
    bool session_qer_installed = false;  // "qerInstalled", ADR-0328
    std::optional<std::uint32_t> urr_id; // the session URR, when this UPF has it
    // ADR-0745: Create PDR (downlink) per SDF flow, sent once with the first downlink FAR install
    // ("sdfDownlinkInstalled"); empty when the session has no SDF flows or they are installed.
    std::vector<std::uint8_t> sdf_ies;
    std::optional<smf::VnMember> vn; // ADR-0929
};
std::map<std::int64_t, std::uint64_t> granted_by_rg_from(const json& ctx) {
    std::map<std::int64_t, std::uint64_t> out;
    if (const auto it = ctx.find("grantedByRg"); it != ctx.end() && it->is_object()) {
        for (const auto& [rg, octets] : it->items()) {
            out[std::stoll(rg)] = octets.get<std::uint64_t>();
        }
    }
    return out;
}
// ADR-0806: the time grants (seconds) per rating group the SM context keeps ("grantedTimeByRg"),
// with the configured Inactivity Detection Time.
smf::pcc::TimeGrants time_grants_from(const json& ctx) {
    smf::pcc::TimeGrants out;
    out.inactivity_detection_s = g_usage_inactivity_detection_s;
    if (const auto it = ctx.find("grantedTimeByRg"); it != ctx.end() && it->is_object()) {
        for (const auto& [rg, seconds] : it->items()) {
            out.seconds[std::stoll(rg)] = seconds.get<std::uint32_t>();
        }
    }
    return out;
}
// ADR-0745: the session URR is the default rating group's; each charged SDF flow's URR is its own.
std::map<std::uint32_t, std::int64_t> urr_rating_groups_from(const json& ctx) {
    std::map<std::uint32_t, std::int64_t> out{{kUrrId, kDefaultRatingGroup}};
    if (const auto it = ctx.find("sdfFlows"); it != ctx.end()) {
        for (const auto& f : smf::pcc::flows_from_json(*it)) {
            if (f.rating_group.has_value()) {
                out[f.urr_id] = *f.rating_group;
            }
        }
    }
    return out;
}
pfcp_core::UeAddresses ue_addresses_from(const json& ctx) {
    return {smf::UeIpPool::parse(ctx.value("ueIpv4", std::string{})),
            smf::UeIpPool::parse_ipv6_prefix(ctx.value("ueIpv6Prefix", std::string{}))};
}
// The session URR exists when the default rating group has a grant
// (perform_n4_session_establishment).
std::optional<std::uint32_t> session_urr(const std::map<std::int64_t, std::uint64_t>& octets,
                                         const smf::pcc::TimeGrants& time) {
    const bool has_one =
        octets.contains(kDefaultRatingGroup) || time.seconds.contains(kDefaultRatingGroup);
    return has_one ? std::optional(kUrrId) : std::nullopt;
}
DownlinkMatch downlink_match_from(const json& ctx) {
    DownlinkMatch m;
    if (!ctx.contains(kAnchorKey)) { // with an uplink classifier, the anchor UPF has it
        m.urr_id = session_urr(granted_by_rg_from(ctx), time_grants_from(ctx));
    }
    m.ue = ue_addresses_from(ctx);
    m.needs_n4u = ctx.contains(kSmfN4uTeidKey) && !ctx.contains(kUpfN4uTeidKey);
    m.session_qer_installed = ctx.value("qerInstalled", false);
    if (!ctx.value("sdfDownlinkInstalled", false) && ctx.contains("sdfFlows")) {
        // ADR-0878: `ctx` is the N4 session towards the gNB; with an uplink classifier the other
        // flows are at the anchor UPF.
        auto flows = smf::pcc::flows_from_json(ctx.at("sdfFlows"));
        if (ctx.contains(kAnchorKey)) {
            flows = smf::pcc::flows_at(flows, /*local=*/true);
        }
        smf::pcc::append_downlink_ies(m.sdf_ies,
                                      flows,
                                      m.ue,
                                      granted_by_rg_from(ctx),
                                      time_grants_from(ctx)); // ADR-0806
    }
    if (const auto it = ctx.find("qosFlow"); it != ctx.end() && it->is_object()) {
        m.qfi = it->value("qfi", std::uint8_t{1});
    }
    if (const auto it = ctx.find(kVnGroupKey); it != ctx.end()) {
        m.vn = smf::VnMember{it->at("instance").get<std::string>(), it->at("n6").get<bool>()};
    }
    return m;
}

// By PDR ID, the F-TEIDs that a UPF's response has in its Created PDR IEs (TS 29.244 Table
// 7.5.3.2-1), in their order.
std::vector<std::pair<std::uint16_t, smf::ulcl::Tunnel>>
created_tunnels(const std::vector<pfcp_core::Ie>& ies) {
    std::vector<std::pair<std::uint16_t, smf::ulcl::Tunnel>> out;
    for (const auto& ie : ies) {
        if (ie.type != static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr)) {
            continue;
        }
        const auto created = pfcp_core::decode_ies(ie.value);
        const auto field = [&created](pfcp_core::IeType type) {
            return created.has_value()
                       ? pfcp_core::find_ie(*created, static_cast<std::uint16_t>(type))
                       : nullptr;
        };
        const auto* id_ie = field(pfcp_core::IeType::PdrId);
        const auto* f_teid_ie = field(pfcp_core::IeType::FTeid);
        const auto id = id_ie != nullptr ? pfcp_core::decode_pdr_id(id_ie->value) : std::nullopt;
        const auto allocated = f_teid_ie != nullptr
                                   ? pfcp_core::decode_f_teid_allocated_ipv4(f_teid_ie->value)
                                   : std::nullopt;
        if (id.has_value() && allocated.has_value()) {
            out.push_back({*id, {allocated->teid, allocated->ipv4}});
        }
    }
    return out;
}

// ADR-0881: the SMF's end of N4-u; null when no DNN has an IPv6 pool.
smf::n4u::Endpoint* g_n4u = nullptr;

// ADR-0883: the gNB's end of the session's N3 tunnel.
constexpr const char* kGnbTunnelKey = "gnbTunnel";

std::optional<smf::n4u::Session> n4u_session_from(const json& ctx) {
    const auto prefix = smf::UeIpPool::parse_ipv6_prefix(ctx.value("ueIpv6Prefix", std::string{}));
    const auto upf = smf::UeIpPool::parse(ctx.value(kUpfN4uIpv4Key, std::string{}));
    if (!prefix.has_value() || !upf.has_value() || !ctx.contains(kUpfN4uTeidKey) ||
        !ctx.contains(kSmfN4uTeidKey)) {
        return std::nullopt;
    }
    return smf::n4u::Session{{ctx.at(kUpfN4uTeidKey).get<std::uint32_t>(), *upf}, *prefix};
}

// TS 23.502 4.3.2.2.1 step 19: the way to the UE is open, so it gets its IPv6 prefix.
void start_router_advertisements(smf::SmContextStore& store,
                                 const std::string& sm_context_ref,
                                 const smf::ulcl::Tunnel& upf) {
    auto ctx = store.get(sm_context_ref);
    if (!ctx.has_value() || g_n4u == nullptr) {
        return;
    }
    (*ctx)[kUpfN4uTeidKey] = upf.teid;
    (*ctx)[kUpfN4uIpv4Key] = smf::UeIpPool::to_string(upf.ipv4);
    store.update(sm_context_ref, *ctx);
    if (const auto session = n4u_session_from(*ctx); session.has_value()) {
        g_n4u->start(ctx->at(kSmfN4uTeidKey).get<std::uint32_t>(), *session);
    }
}

// ADR-0642: install_downlink_far created the session QER (with the QFI) because establishment had
// not; later re-authorisations must then send Update QER, not Create QER (ADR-0328).
void record_session_qer_installed(smf::SmContextStore& store, const std::string& sm_context_ref) {
    if (auto ctx = store.get(sm_context_ref); ctx.has_value()) {
        (*ctx)["qerInstalled"] = true;
        if (ctx->contains("sdfFlows")) {
            (*ctx)["sdfDownlinkInstalled"] = true; // ADR-0745: sent with the same message
        }
        store.update(sm_context_ref, *ctx);
    }
}

std::optional<std::string> install_downlink_far(smf::PfcpPeer& pfcp_peer,
                                                std::uint64_t up_seid,
                                                const std::string& upf_ip,
                                                std::uint32_t gnb_teid,
                                                const std::array<std::uint8_t, 4>& gnb_ipv4,
                                                const char* label,
                                                const pfcp_core::UeAddresses& ue,
                                                std::uint8_t qfi,
                                                bool session_qer_installed,
                                                // The session URR counts this rule's packets
                                                // too (TS 29.244 Table 7.5.2.2-1 URR ID).
                                                std::optional<std::uint32_t> urr_id,
                                                const std::vector<std::uint8_t>& sdf_ies = {},
                                                // ADR-0881: asks the UPF for the F-TEID of the
                                                // SMF's packets to the UE, and gets it.
                                                std::optional<smf::ulcl::Tunnel>* n4u = nullptr,
                                                const std::optional<smf::VnMember>& vn = {}) {
    auto mod_ies = smf::build_downlink_rule_ies(
        gnb_teid, gnb_ipv4, ue, qfi, kQerId, /*create_qer=*/!session_qer_installed, urr_id, vn);
    mod_ies.insert(mod_ies.end(), sdf_ies.begin(), sdf_ies.end()); // ADR-0745
    if (n4u != nullptr) {
        smf::n4u::append_to_ue_rule(mod_ies);
    }

    pfcp_core::Header mod_header;
    mod_header.has_seid = true;
    mod_header.seid = up_seid;
    mod_header.message_type = pfcp_core::MessageType::SessionModificationRequest;
    mod_header.sequence_number = pfcp_peer.allocate_sequence_number();
    auto mod_pdu = pfcp_core::encode_header(mod_header, static_cast<std::uint16_t>(mod_ies.size()));
    mod_pdu.insert(mod_pdu.end(), mod_ies.begin(), mod_ies.end());

    const boost::asio::ip::udp::endpoint upf_endpoint(boost::asio::ip::make_address(upf_ip),
                                                      g_upf_pfcp_port);
    const std::string description = std::string("Session Modification (") + label + " real DL FAR)";
    const auto mod_resp_ies = pfcp_peer.send_request_and_await_response(
        upf_endpoint,
        mod_pdu,
        pfcp_core::MessageType::SessionModificationResponse,
        mod_header.sequence_number,
        description.c_str());
    const auto decoded_mod_resp_ies =
        mod_resp_ies.has_value() ? pfcp_core::decode_ies(*mod_resp_ies) : std::nullopt;
    const auto* mod_cause_ie =
        decoded_mod_resp_ies.has_value()
            ? pfcp_core::find_ie(*decoded_mod_resp_ies,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::Cause))
            : nullptr;
    const auto mod_cause =
        mod_cause_ie != nullptr ? pfcp_core::decode_cause(mod_cause_ie->value) : std::nullopt;
    if (!mod_cause.has_value() || *mod_cause != pfcp_core::Cause::RequestAccepted) {
        return std::string("UPF rejected the real PFCP Session Modification for ") + label +
               "'s new downlink FAR (UP F-SEID=" + std::to_string(up_seid) + ")";
    }
    spdlog::info("smf: {} real N4 Session Modification succeeded (UP F-SEID={:#x}, new gNB "
                 "TEID={:#x}) -- real downlink GTP-U tunnel now points at the new gNB",
                 label,
                 up_seid,
                 gnb_teid);
    if (n4u != nullptr) {
        for (const auto& [pdr_id, tunnel] : created_tunnels(*decoded_mod_resp_ies)) {
            if (pdr_id == smf::n4u::kToUePdrId) {
                *n4u = tunnel;
            }
        }
        if (!n4u->has_value()) {
            spdlog::warn("smf: the UPF gave no F-TEID for N4-u (UP F-SEID={:#x}): the UE gets no "
                         "IPv6 prefix",
                         up_seid);
        }
    }
    return std::nullopt;
}

// ADR-0522: the usage the UPF reported in its N4 Session Release Response (TS 29.244 7.5.7, Usage
// Report IE 79), carried in Charging Data Request [Termination] (TS 32.255 5.2.2.2.4 step 2ch-a).
// ADR-0837: also the one a Session Modification Response carries for a removed URR (7.5.5.2, IE
// 78).
using FinalUsage = smf::UsageFigure;

// The one of main(), for the N40 requests below.
smf::ChargingSessions* g_charging_sessions = nullptr;
smf::ChfRequests* g_chf_requests = nullptr;    // ADR-0963
smf::roaming::HomeChfs* g_home_chfs = nullptr; // N47, ADR-0919

// ADR-0745: one Usage Report per URR (TS 29.244 Table 7.5.7.1-1, the IE may repeat).
std::vector<FinalUsage> final_usages_from(const std::vector<pfcp_core::Ie>& ies,
                                          pfcp_core::IeType report_type,
                                          std::uint64_t up_seid) {
    std::vector<FinalUsage> usages;
    for (const auto& ie : ies) {
        if (ie.type != static_cast<std::uint16_t>(report_type)) {
            continue;
        }
        const auto report = pfcp_core::decode_ies(ie.value);
        const auto field = [&report](pfcp_core::IeType type) {
            return report.has_value()
                       ? pfcp_core::find_ie(*report, static_cast<std::uint16_t>(type))
                       : nullptr;
        };
        const auto* urr_ie = field(pfcp_core::IeType::UrrId);
        const auto* seqn_ie = field(pfcp_core::IeType::UrSeqn);
        const auto* volume_ie = field(pfcp_core::IeType::VolumeMeasurement);
        const auto urr = urr_ie != nullptr ? pfcp_core::decode_urr_id(urr_ie->value)
                                           : std::optional<std::uint32_t>(kUrrId);
        const auto seqn =
            seqn_ie != nullptr ? pfcp_core::decode_ur_seqn(seqn_ie->value) : std::nullopt;
        const auto volume =
            volume_ie != nullptr ? pfcp_core::decode_volume_total(volume_ie->value) : std::nullopt;
        if (!seqn.has_value() || !volume.has_value()) {
            spdlog::warn("smf: an N4 response (UP F-SEID={:#x}) has a malformed Usage Report, its "
                         "final usage is not charged",
                         up_seid);
            continue;
        }
        FinalUsage usage{*seqn, *volume, urr.value_or(kUrrId), std::nullopt};
        // ADR-0806: Duration Measurement (Tables 7.5.5.2-1 and 7.5.7.2-1), when the URR measures
        // duration: a call's seconds, also when its flow ends before the session.
        if (const auto* duration_ie = field(pfcp_core::IeType::DurationMeasurement);
            duration_ie != nullptr) {
            usage.duration_s = pfcp_core::decode_seconds(duration_ie->value);
        }
        usages.push_back(usage);
    }
    return usages;
}

// ADR-0660: one N4 Session Modification Request carrying `ies` to the session's UPF. True when the
// UPF answered Request accepted. ADR-0837: `removed_usage` gets the Usage Reports of removed URRs,
// also from a response that rejects part of the request. Blocking: never call it on PfcpPeer's
// receive thread.
bool send_n4_modification(
    smf::PfcpPeer& pfcp_peer,
    const json& ctx,
    const std::vector<std::uint8_t>& ies,
    const char* label,
    std::vector<FinalUsage>* removed_usage = nullptr,
    std::vector<std::pair<std::uint16_t, smf::ulcl::Tunnel>>* created = nullptr,
    std::vector<std::uint8_t>* answer = nullptr) { // the IEs of the response
    if (!ctx.contains("upSeid") || !ctx.contains("upfIp")) {
        spdlog::warn("smf: {}: no N4 session on record", label);
        return false;
    }
    pfcp_core::Header header;
    header.has_seid = true;
    header.seid = ctx.at("upSeid").get<std::uint64_t>();
    header.message_type = pfcp_core::MessageType::SessionModificationRequest;
    header.sequence_number = pfcp_peer.allocate_sequence_number();
    auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
    pdu.insert(pdu.end(), ies.begin(), ies.end());
    const boost::asio::ip::udp::endpoint upf_endpoint(
        boost::asio::ip::make_address(ctx.at("upfIp").get<std::string>()), g_upf_pfcp_port);
    const auto resp_ies = pfcp_peer.send_request_and_await_response(
        upf_endpoint,
        pdu,
        pfcp_core::MessageType::SessionModificationResponse,
        header.sequence_number,
        label);
    if (answer != nullptr && resp_ies.has_value()) {
        *answer = *resp_ies;
    }
    const auto decoded = resp_ies.has_value() ? pfcp_core::decode_ies(*resp_ies) : std::nullopt;
    if (removed_usage != nullptr && decoded.has_value()) {
        *removed_usage = final_usages_from(
            *decoded, pfcp_core::IeType::UsageReportSessionModification, header.seid);
    }
    if (created != nullptr && decoded.has_value()) {
        *created = created_tunnels(*decoded);
    }
    const auto* cause_ie =
        decoded.has_value()
            ? pfcp_core::find_ie(*decoded, static_cast<std::uint16_t>(pfcp_core::IeType::Cause))
            : nullptr;
    const auto cause =
        cause_ie != nullptr ? pfcp_core::decode_cause(cause_ie->value) : std::nullopt;
    return cause.has_value() && *cause == pfcp_core::Cause::RequestAccepted;
}

// ADR-0922, a PDU session of two SMFs (n16.hpp): the other SMF, {"uri", "anchor": whether it is the
// anchor, "homeRouted", "network": its network ID when that is another one, "key"}. The context of
// the serving SMF has also the QoS flows and the PDU session type that the anchor gave it.
constexpr const char* kPeerSmfKey = "peerSmf";
constexpr const char* kPassedFlowsKey = "passedQosFlows";
constexpr const char* kPassedTypeKey = "passedPduSessionType";
// N38: the SmContext (TS 29.502) that another serving SMF gets when it takes the session over.
constexpr const char* kPassedContextKey = "passedSmContext";

// This SMF is the V-SMF or I-SMF of the session.
bool is_passed_on(const json& ctx) {
    const auto peer = ctx.find(kPeerSmfKey);
    return peer != ctx.end() && peer->at("anchor").get<bool>();
}

// This SMF is the H-SMF, or the SMF behind an I-SMF.
bool is_anchored(const json& ctx) {
    return ctx.contains(kPeerSmfKey) && !is_passed_on(ctx);
}

// ADR-0924, local offloading by an I-SMF (offloading.hpp). At the I-SMF: the rules that the anchor
// has at its uplink classifier, and the anchor's SEID for them. At the anchor: the DNS server that
// the UE has from the I-SMF, and the sites with a way out there. The anchor treats that uplink
// classifier as one more UPF of the session (kAnchorKey), at an address that no UPF has: the
// discard prefix (RFC 6666) and the CP F-SEID.
constexpr const char* kOffloadedRulesKey = "offloadedRules";
constexpr const char* kOffloadedForSeidKey = "offloadedForSeid";
constexpr const char* kISmfDnsKey = "iSmfDnsServer";
constexpr const char* kISmfSitesKey = "iSmfSites";

std::string address_at_i_smf(std::uint64_t cp_seid) {
    boost::asio::ip::address_v6::bytes_type bytes{0x01, 0x00};
    for (std::size_t i = 0; i < 8; ++i) {
        bytes[15 - i] = static_cast<std::uint8_t>(cp_seid >> (8 * i));
    }
    return boost::asio::ip::address_v6(bytes).to_string();
}

std::optional<std::uint64_t> seid_of_address(const boost::asio::ip::address& address) {
    if (!address.is_v6()) {
        return std::nullopt;
    }
    std::uint64_t out = 0;
    const auto bytes = address.to_v6().to_bytes();
    for (std::size_t i = 8; i < 16; ++i) {
        out = out << 8U | bytes[i];
    }
    return out;
}

// ADR-0882: the session's downlink goes to the gNB tunnel `gnb` from here on, after a path switch
// or an N2 handover. The UPF has the rule already, so it is an Update FAR, with `end_marker`
// for the gNB the UE has just left; a session without one gets it as in the establishment.
std::optional<std::string> point_downlink_at(smf::PfcpPeer& pfcp_peer,
                                             smf::SmContextStore& store,
                                             const std::string& sm_context_ref,
                                             const smf::handover::Tunnel& gnb,
                                             const char* label,
                                             bool end_marker) {
    const auto ctx = store.get(sm_context_ref);
    if (!ctx.has_value() || !ctx->contains("upSeid") || !ctx->contains("upfIp")) {
        return "no N4 session on record for this SM context";
    }
    if (is_anchored(*ctx) && ctx->contains(kAnchorKey)) {
        // ADR-0924: the uplink classifier is the I-SMF's; only the way to it is this SMF's.
        if (!send_n4_modification(pfcp_peer,
                                  ctx->at(kAnchorKey),
                                  smf::handover::build_switch_ies(gnb, end_marker),
                                  label)) {
            return "the UPF did not accept the new tunnel of the downlink FAR";
        }
        if (auto now = store.get(sm_context_ref); now.has_value()) {
            (*now)[kGnbTunnelKey] = smf::handover::to_json(gnb);
            store.update(sm_context_ref, *now);
        }
        return std::nullopt;
    }
    const auto match = downlink_match_from(*ctx);
    std::optional<smf::ulcl::Tunnel> upf_n4u;
    if (ctx->value(smf::handover::kDownlinkInstalledKey, false) && match.session_qer_installed &&
        match.sdf_ies.empty() && !match.needs_n4u) {
        if (!send_n4_modification(
                pfcp_peer, *ctx, smf::handover::build_switch_ies(gnb, end_marker), label)) {
            return "the UPF did not accept the new gNB tunnel of the downlink FAR";
        }
        spdlog::info("smf: {}: downlink of smContextRef {} now goes to TEID {:#x}",
                     label,
                     sm_context_ref,
                     gnb.teid);
    } else {
        if (auto error = install_downlink_far(pfcp_peer,
                                              ctx->at("upSeid").get<std::uint64_t>(),
                                              ctx->at("upfIp").get<std::string>(),
                                              gnb.teid,
                                              gnb.ipv4,
                                              label,
                                              match.ue,
                                              match.qfi,
                                              match.session_qer_installed,
                                              match.urr_id,
                                              match.sdf_ies,
                                              match.needs_n4u ? &upf_n4u : nullptr,
                                              match.vn)) {
            return error;
        }
        if (!match.session_qer_installed || !match.sdf_ies.empty()) {
            record_session_qer_installed(store, sm_context_ref);
        }
    }
    if (upf_n4u.has_value()) {
        start_router_advertisements(store, sm_context_ref, *upf_n4u);
    }
    // ADR-0660: the downlink FAR forwards again; the user plane is active.
    if (auto now = store.get(sm_context_ref); now.has_value()) {
        (*now)[smf::handover::kDownlinkInstalledKey] = true;
        (*now)[kGnbTunnelKey] = smf::handover::to_json(gnb);
        if (now->contains(smf::dl_paging::kUpCnxStateKey)) {
            (*now)[smf::dl_paging::kUpCnxStateKey] = sbi_gen::UpCnxState::ACTIVATED;
            (*now)[smf::dl_paging::kPagingPendingKey] = false;
        }
        store.update(sm_context_ref, *now);
    }
    return std::nullopt;
}

// ADR-0882: the end of the forwarding tunnel number `number`, unless a later handover has its own.
void release_forwarding_tunnel(smf::PfcpPeer& pfcp_peer,
                               smf::SmContextStore& store,
                               const std::string& sm_context_ref,
                               std::uint64_t number) {
    const auto ctx = store.get(sm_context_ref);
    if (!ctx.has_value() || ctx->value(smf::handover::kForwardingKey, std::uint64_t{0}) != number) {
        return;
    }
    if (!send_n4_modification(pfcp_peer,
                              *ctx,
                              smf::handover::build_forwarding_removal_ies(),
                              "Session Modification (handover, forwarding ends)")) {
        spdlog::warn("smf: smContextRef {}: the UPF did not remove its forwarding tunnel",
                     sm_context_ref);
    }
}

// PATH SWITCH REQUEST ACKNOWLEDGE TRANSFER (TS 38.413 9.3.4.9) with the UPF's N3 tunnel; without
// one on record it has none, which is allowed.
std::vector<std::uint8_t> path_switch_acknowledge_from(const json& ctx) {
    PathSwitchRequestAcknowledgeTransfer_t transfer{};
    const auto ul_ipv4 = ctx.value("ulIpv4", std::vector<std::uint8_t>{});
    if (ctx.contains("ulTeid") && ul_ipv4.size() == 4) {
        const auto ul_teid = ctx.at("ulTeid").get<std::uint32_t>();
        auto* tunnel = static_cast<GTPTunnel_t*>(std::calloc(1, sizeof(GTPTunnel_t)));
        tunnel->gTP_TEID.buf = static_cast<std::uint8_t*>(std::malloc(4));
        tunnel->gTP_TEID.size = 4;
        for (int i = 0; i < 4; ++i) {
            tunnel->gTP_TEID.buf[i] = static_cast<std::uint8_t>(ul_teid >> (24 - 8 * i));
        }
        tunnel->transportLayerAddress.buf = static_cast<std::uint8_t*>(std::malloc(4));
        std::memcpy(tunnel->transportLayerAddress.buf, ul_ipv4.data(), 4);
        tunnel->transportLayerAddress.size = 4;
        transfer.uL_NGU_UP_TNLInformation = static_cast<UPTransportLayerInformation_t*>(
            std::calloc(1, sizeof(UPTransportLayerInformation_t)));
        transfer.uL_NGU_UP_TNLInformation->present = UPTransportLayerInformation_PR_gTPTunnel;
        transfer.uL_NGU_UP_TNLInformation->choice.gTPTunnel = tunnel;
    }
    auto bytes = ngap_per_encode(&asn_DEF_PathSwitchRequestAcknowledgeTransfer, &transfer);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PathSwitchRequestAcknowledgeTransfer, &transfer);
    return bytes;
}

// ADR-0660: "Buffering on" for a session whose user plane has no gNB any more.
bool deactivate_user_plane(smf::PfcpPeer& pfcp_peer, json& ctx, const char* label) {
    if (!send_n4_modification(pfcp_peer, ctx, smf::dl_paging::build_buffering_on_ies(), label)) {
        return false;
    }
    ctx[smf::dl_paging::kUpCnxStateKey] = sbi_gen::UpCnxState::DEACTIVATED;
    ctx[smf::dl_paging::kPagingPendingKey] = false;
    return true;
}

PDUSessionType_t ngap_pdu_session_type(const json& ctx) {
    if (const auto type = ctx.find(kPassedTypeKey); type != ctx.end()) {
        return *type == "IPV6"     ? PDUSessionType_ipv6
               : *type == "IPV4V6" ? PDUSessionType_ipv4v6
                                   : PDUSessionType_ipv4;
    }
    const auto ue = ue_addresses_from(ctx);
    if (!ue.ipv6_prefix.has_value()) {
        return PDUSessionType_ipv4;
    }
    return ue.ipv4.has_value() ? PDUSessionType_ipv4v6 : PDUSessionType_ipv6;
}

// ADR-0660: the PDU Session Resource Setup Request Transfer (TS 38.413 9.3.4.1) for re-activating
// the user plane, built from the SM context the same way the HANDOVER_REQUIRED branch builds it
// (UPF N3 F-TEID, the stored QoS flow and Session-AMBR). Empty when the context has no IPv4 N3
// F-TEID.
// ADR-1019: UpSecurity of the session, and whether the UE keeps up with it ("atFullRate").
constexpr const char* kUpSecurityKey = "upSecurity";

std::vector<std::uint8_t> setup_request_transfer_from(const json& ctx) {
    const auto ul_ipv4 = ctx.value("ulIpv4", std::vector<std::uint8_t>{});
    if (!ctx.contains("ulTeid") || ul_ipv4.size() != 4) {
        return {};
    }
    smf::n2::SetupRequestTransferInput n2_in;
    n2_in.ul_teid = ctx.at("ulTeid").get<std::uint32_t>();
    n2_in.pdu_session_type = ngap_pdu_session_type(ctx);
    std::copy(ul_ipv4.begin(), ul_ipv4.end(), n2_in.ul_ipv4.begin());
    if (const auto it = ctx.find("qosFlow"); it != ctx.end() && it->is_object()) {
        n2_in.flow.qfi = it->value("qfi", std::uint8_t{1});
        n2_in.flow.five_qi = it->value("fiveQi", 9L);
        n2_in.flow.arp_priority_level = it->value("arpPriorityLevel", 8L);
        n2_in.flow.arp_may_trigger_pre_emption = it->value("arpMayPreempt", false);
        n2_in.flow.arp_pre_emptable = it->value("arpPreemptable", false);
        if (it->contains("ambrUlBps") && it->contains("ambrDlBps")) {
            n2_in.ambr_ul_bps = it->at("ambrUlBps").get<std::uint64_t>();
            n2_in.ambr_dl_bps = it->at("ambrDlBps").get<std::uint64_t>();
        }
    }
    if (const auto it = ctx.find("sdfFlows"); it != ctx.end()) { // ADR-0745
        for (const auto& f : smf::pcc::flows_from_json(*it)) {
            n2_in.extra_flows.push_back(f.qos);
        }
    }
    if (const auto it = ctx.find(kPassedFlowsKey); it != ctx.end()) { // ADR-0922
        const auto flows = smf::n16::flows_from_context(*it);
        n2_in.extra_flows.insert(n2_in.extra_flows.end(), flows.begin(), flows.end());
    }
    if (const auto it = ctx.find(kUpSecurityKey); it != ctx.end() && it->is_object()) { // ADR-1019
        using Security = smf::n2::SetupRequestTransferInput::Security;
        const auto need = [&](const char* name) {
            const auto value = it->value(name, std::string{});
            return value == "REQUIRED"    ? Security::Need::Required
                   : value == "PREFERRED" ? Security::Need::Preferred
                                          : Security::Need::NotNeeded;
        };
        n2_in.security = Security{.integrity = need("upIntegr"),
                                  .confidentiality = need("upConfid"),
                                  .integrity_at_full_rate = it->value("atFullRate", false)};
    }
    return smf::n2::encode_setup_request_transfer(n2_in);
}

// "qosFlow" of an SM context: the default QoS flow, and the Session-AMBR for the gNB.
json qos_flow_record(const smf::n2::QosFlowSetup& flow,
                     const std::string& ambr_uplink,
                     const std::string& ambr_downlink) {
    json out{{"qfi", flow.qfi},
             {"fiveQi", flow.five_qi},
             {"arpPriorityLevel", flow.arp_priority_level},
             {"arpMayPreempt", flow.arp_may_trigger_pre_emption},
             {"arpPreemptable", flow.arp_pre_emptable}};
    const auto ul_kbps = smf::ambr_to_kbps(ambr_uplink);
    const auto dl_kbps = smf::ambr_to_kbps(ambr_downlink);
    if (ul_kbps.has_value() && dl_kbps.has_value()) {
        out["ambrUlBps"] = *ul_kbps * 1000;
        out["ambrDlBps"] = *dl_kbps * 1000;
    }
    return out;
}

// ADR-0660, TS 23.502 4.2.3.3 step 3a: Namf_Communication_N1N2MessageTransfer with the PDU
// Session ID and the N2 SM information (PDU_RES_SETUP_REQ), no N1 SM container, and the
// N1N2TransferFailure Notification Target Address. The callback URI is the SMF's own choice
// (TS 29.518 lets the consumer pick it); the YAML's callback is '{n1n2FailureTxfNotifURI}' with
// nothing appended.
// ADR-0903: the AMF of a PDU session, once another one than the SMF's own has taken the UE over.
std::string amf_of(const json& ctx, const std::string& configured) {
    return ctx.value("amfBase", configured);
}

smf::dl_paging::AmfAnswer request_paging_via_amf(sbi_core::http2::Client& amf_client,
                                                 sbi_core::OAuth2Client& amf_oauth,
                                                 const std::string& amf_base_url,
                                                 const std::string& self_base_url,
                                                 const std::string& sm_context_ref,
                                                 const json& ctx,
                                                 const std::vector<std::uint8_t>& n2_bytes) {
    using smf::dl_paging::AmfAnswer;
    auto token = amf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("smf: no AMF token for the downlink-data N1N2MessageTransfer: {}",
                     token.error());
        return AmfAnswer::kFailed;
    }
    sbi_gen::N1N2MessageTransferReqData req{};
    const auto pdu_session_id = ctx.value("pduSessionId", 0);
    req.pduSessionId = pdu_session_id;
    sbi_gen::N2InfoContainer n2_container{};
    n2_container.n2InformationClass.value = sbi_gen::N2InformationClass::SM;
    sbi_gen::N2SmInformation sm_info{};
    sm_info.pduSessionId = pdu_session_id;
    if (const auto it = ctx.find("sNssai"); it != ctx.end() && it->is_object()) {
        sm_info.sNssai = it->get<sbi_gen::Snssai>();
    }
    sbi_gen::N2InfoContent n2_content{};
    n2_content.ngapIeType = sbi_gen::NgapIeType_Namf_Communication{};
    n2_content.ngapIeType->value = sbi_gen::NgapIeType_Namf_Communication::PDU_RES_SETUP_REQ;
    n2_content.ngapData.contentId = "n2SmInfo";
    sm_info.n2InfoContent = n2_content;
    n2_container.smInfo = sm_info;
    req.n2InfoContainer = n2_container;
    req.n1n2FailureTxfNotifURI =
        self_base_url + std::string(kApiRoot) + "/sm-contexts/" + sm_context_ref + "/n1n2-failure";

    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json(req).dump();
    sbi_core::multipart::Part n2_part;
    n2_part.content_type = "application/vnd.3gpp.ngap";
    n2_part.content_id = "n2SmInfo";
    n2_part.body.assign(n2_bytes.begin(), n2_bytes.end());
    const auto encoded = sbi_core::multipart::encode({json_part, n2_part});

    sbi_core::http2::ClientRequest r;
    r.method = "POST";
    r.url = amf_of(ctx, amf_base_url) + "/namf-comm/v1/ue-contexts/" +
            sbi_core::uri::encode_path_segment(ctx.value("supi", std::string{})) +
            "/n1-n2-messages";
    r.headers.emplace("content-type", encoded.content_type_header);
    r.headers.emplace("authorization", "Bearer " + *token);
    r.body = encoded.body;
    const auto resp = amf_client.send(r);
    if (!resp.has_value()) {
        spdlog::warn("smf: downlink-data N1N2MessageTransfer failed: {}", resp.error());
        return AmfAnswer::kFailed;
    }
    return smf::dl_paging::classify_amf_answer(resp->status, resp->body);
}

// ADR-0308: ambr_to_kbps lives in nfs/smf/src/ambr.{hpp,cpp} so it is testable without
// linking the whole SMF binary.

// Sends an N4 Session Establishment Request with these rules to the UPF and reads the answer.
std::optional<N4EstablishmentResult>
send_n4_session_establishment(smf::PfcpPeer& pfcp_peer,
                              const std::string& upf_ip,
                              std::uint8_t pdu_session_id,
                              const std::vector<std::uint8_t>& rules,
                              const pfcp_core::UeAddresses& ue,
                              const std::function<void(std::uint64_t)>& before_send) {
    const boost::asio::ip::udp::endpoint upf_endpoint(boost::asio::ip::make_address(upf_ip),
                                                      g_upf_pfcp_port);
    const std::uint64_t cp_seid = g_next_cp_seid++;
    pfcp_core::FSeid cp_f_seid;
    cp_f_seid.seid = cp_seid;
    cp_f_seid.ipv4 = g_pfcp_node_ipv4;

    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                         pfcp_core::encode_node_id_ipv4(g_pfcp_node_ipv4));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::FSeid),
                         pfcp_core::encode_f_seid_ipv4(cp_f_seid));
    ies.insert(ies.end(), rules.begin(), rules.end());
    if (!ue.empty()) { // Table 7.5.2.1-1
        pfcp_core::encode_ie(ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::PdnType),
                             pfcp_core::encode_pdn_type(ue));
    }

    pfcp_core::Header req_header;
    // Sx Session Establishment Request always has S=1 with SEID=0 -- UP's own SEID for this
    // session doesn't exist yet (TS 29.244 §7.2.2.4.2's explicit list of when SEID=0 is used).
    req_header.has_seid = true;
    req_header.seid = 0;
    req_header.message_type = pfcp_core::MessageType::SessionEstablishmentRequest;
    req_header.sequence_number = pfcp_peer.allocate_sequence_number();

    auto pdu = pfcp_core::encode_header(req_header, static_cast<std::uint16_t>(ies.size()));
    pdu.insert(pdu.end(), ies.begin(), ies.end());

    if (before_send) {
        before_send(cp_seid);
    }
    const auto resp_ie_bytes = pfcp_peer.send_request_and_await_response(
        upf_endpoint,
        pdu,
        pfcp_core::MessageType::SessionEstablishmentResponse,
        req_header.sequence_number,
        "Session Establishment");
    if (!resp_ie_bytes.has_value()) {
        return std::nullopt;
    }
    const auto resp_ies = pfcp_core::decode_ies(*resp_ie_bytes);
    const auto* cause_ie =
        resp_ies.has_value()
            ? pfcp_core::find_ie(*resp_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Cause))
            : nullptr;
    const auto cause =
        cause_ie != nullptr ? pfcp_core::decode_cause(cause_ie->value) : std::nullopt;
    if (!cause.has_value() || *cause != pfcp_core::Cause::RequestAccepted) {
        spdlog::warn("smf: UPF rejected N4 Session Establishment for pduSessionId {} (cause={})",
                     pdu_session_id,
                     cause.has_value() ? static_cast<int>(*cause) : -1);
        return std::nullopt;
    }

    std::optional<pfcp_core::FSeid> up_f_seid;
    if (const auto* up_f_seid_ie =
            pfcp_core::find_ie(*resp_ies, static_cast<std::uint16_t>(pfcp_core::IeType::FSeid));
        up_f_seid_ie != nullptr) {
        up_f_seid = pfcp_core::decode_f_seid_ipv4(up_f_seid_ie->value);
    }
    // By PDR ID; the first is the session's own uplink PDR.
    std::optional<std::uint32_t> allocated_teid;
    std::optional<std::array<std::uint8_t, 4>> allocated_ipv4;
    std::map<std::uint16_t, smf::ulcl::Tunnel> tunnels;
    for (const auto& [pdr_id, tunnel] : created_tunnels(*resp_ies)) {
        if (!allocated_teid.has_value()) {
            allocated_teid = tunnel.teid;
            allocated_ipv4 = tunnel.ipv4;
        }
        tunnels[pdr_id] = tunnel;
    }

    // ADR-0883: or that of its Traffic Endpoint.
    if (const auto* created = pfcp_core::find_ie(
            *resp_ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreatedTrafficEndpoint));
        created != nullptr) {
        const auto inner = pfcp_core::decode_ies(created->value);
        const auto* f_teid =
            inner.has_value()
                ? pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(pfcp_core::IeType::FTeid))
                : nullptr;
        if (const auto allocated = f_teid != nullptr
                                       ? pfcp_core::decode_f_teid_allocated_ipv4(f_teid->value)
                                       : std::nullopt;
            allocated.has_value()) {
            allocated_teid = allocated->teid;
            allocated_ipv4 = allocated->ipv4;
        }
    }

    spdlog::info("smf: N4 Session Establishment succeeded for pduSessionId {}, UPF F-SEID={:#x}, "
                 "allocated uplink F-TEID={:#x}",
                 pdu_session_id,
                 up_f_seid.has_value() ? up_f_seid->seid : 0,
                 allocated_teid.value_or(0));
    if (!up_f_seid.has_value()) {
        // Real spec: a successful (Cause=RequestAccepted) Establishment Response always carries
        // the UP F-SEID -- this is a malformed-but-accepted response, not a normal outcome.
        // Establishment itself already succeeded (logged above), but Stage 5's later real Session
        // Modification has no way to address this session without it -- disclosed as std::nullopt
        // here rather than fabricating a SEID.
        spdlog::warn("smf: N4 Session Establishment response for pduSessionId {} had no UP F-SEID, "
                     "quota re-authorization won't be able to reach UPF for this session",
                     pdu_session_id);
        return std::nullopt;
    }
    return N4EstablishmentResult{
        cp_seid, up_f_seid->seid, allocated_teid, allocated_ipv4, std::move(tunnels)};
}

// The Session-AMBR as a QER's Maximum Bitrate; none when neither rate can be read.
std::optional<pfcp_core::Mbr> mbr_from(const std::optional<std::string>& uplink,
                                       const std::optional<std::string>& downlink) {
    const auto ul = uplink.has_value() ? smf::ambr_to_kbps(*uplink) : std::nullopt;
    const auto dl = downlink.has_value() ? smf::ambr_to_kbps(*downlink) : std::nullopt;
    if (!ul.has_value() && !dl.has_value()) {
        return std::nullopt;
    }
    pfcp_core::Mbr mbr{};
    mbr.ul_kbps = ul.value_or(0);
    mbr.dl_kbps = dl.value_or(0);
    return mbr;
}

std::optional<N4EstablishmentResult> perform_n4_session_establishment(
    smf::PfcpPeer& pfcp_peer,
    const std::string& upf_ip,
    std::uint8_t pdu_session_id,
    std::optional<std::uint64_t> granted_total_volume_octets,
    // ADR-0308: PCF's own authorised session AMBR, so UPF actually
    // ENFORCES the throttle PCF decided. Absent = no QER sent, which
    // is exactly the previous behaviour.
    const std::optional<std::string>& ambr_uplink = std::nullopt,
    const std::optional<std::string>& ambr_downlink = std::nullopt,
    // ADR-0464: called with the CP SEID just before the Session
    // Establishment Request leaves, for the LI CC-TF (TS 33.128
    // 6.2.3.3.1: it triggers when the request is sent). Null = no-op.
    const std::function<void(std::uint64_t)>& before_send = nullptr,
    // ADR-0525: the UE's IPv4 address, matched as the source of
    // uplink packets (UE IP Address IE in the PDI, TS 29.244 8.2.62).
    // ADR-0881: and its /64.
    const pfcp_core::UeAddresses& ue = {},
    // ADR-0642: the default QoS flow's QFI, put on the session QER (TS 29.244 8.2.89) so the
    // downlink PDR that references it marks downlink packets with this QFI.
    std::uint8_t qfi = 1,
    // ADR-0745: the session's SDF flows (PCC rules with flowInfos) and CHF's grant per rating
    // group, which decides whether a flow gets a URR.
    const std::vector<smf::pcc::SdfFlow>& sdf_flows = {},
    const std::map<std::int64_t, std::uint64_t>& granted_by_rg = {},
    // ADR-0830: the session QER's gate; it needs one whether or not the PCF gave an AMBR.
    std::optional<bool> session_gate_closed = std::nullopt,
    // ADR-0806: the default rating group's time grant (seconds), for the session URR, and every
    // rating group's, for the SDF flows' URRs.
    std::optional<std::uint32_t> granted_time_s = std::nullopt,
    const smf::pcc::TimeGrants& time_grants = {},
    // ADR-0881: the SMF's end of N4-u, for a session with IPv6.
    const std::optional<smf::ulcl::Tunnel>& smf_n4u = std::nullopt,
    // ADR-0890: the N3 tunnel is a Traffic Endpoint, for the uplink PDRs of flows that come later.
    bool traffic_endpoint = false,
    // ADR-0893: from the gNB's N3 straight to N6 at this UPF. Open5GS's UPF forwards nothing
    // without the interface types.
    bool n3_to_n6 = false,
    // ADR-0929: to the 5G VN group with this Network Instance, not to N6.
    const std::string& vn_instance = "") {

    std::vector<std::uint8_t> pdi;
    pfcp_core::encode_ie(pdi,
                         static_cast<std::uint16_t>(pfcp_core::IeType::SourceInterface),
                         pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Access));
    if (n3_to_n6) {
        pfcp_core::encode_ie(pdi,
                             static_cast<std::uint16_t>(pfcp_core::IeType::InterfaceType3gpp),
                             {pfcp_core::kInterfaceTypeN3For3gppAccess});
    }
    // ADR-0745: with SDF flows, every uplink PDR asks for the same F-TEID by CHOOSE ID (TS 29.244
    // 8.2.3), so the voice PDR detects packets on the session's one N3 tunnel.
    if (traffic_endpoint) { // it has the F-TEID and the UE's address
        pfcp_core::encode_ie(pdi,
                             static_cast<std::uint16_t>(pfcp_core::IeType::TrafficEndpointId),
                             {smf::pcc::kN3EndpointId});
    } else {
        pfcp_core::encode_ie(pdi,
                             static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                             sdf_flows.empty() && !smf_n4u.has_value()
                                 ? pfcp_core::encode_f_teid_choose_ipv4()
                                 : pfcp_core::encode_f_teid_choose_ipv4(smf::pcc::kChooseId));
    }
    if (!ue.empty() && !traffic_endpoint) {
        pfcp_core::encode_ie(
            pdi,
            static_cast<std::uint16_t>(pfcp_core::IeType::UeIpAddress),
            pfcp_core::encode_ue_ip_address({.ipv4 = ue.ipv4, .ipv6 = ue.ipv6_prefix}));
    }

    std::vector<std::uint8_t> create_pdr;
    pfcp_core::encode_ie(create_pdr,
                         static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                         pfcp_core::encode_pdr_id(1));
    pfcp_core::encode_ie(create_pdr,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Precedence),
                         pfcp_core::encode_precedence(100));
    pfcp_core::encode_ie(create_pdr, static_cast<std::uint16_t>(pfcp_core::IeType::Pdi), pdi);
    pfcp_core::encode_ie(create_pdr,
                         static_cast<std::uint16_t>(pfcp_core::IeType::FarId),
                         pfcp_core::encode_far_id(1));
    if (granted_total_volume_octets.has_value() || granted_time_s.has_value()) {
        pfcp_core::encode_ie(create_pdr,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UrrId),
                             pfcp_core::encode_urr_id(kUrrId));
    }

    std::vector<std::uint8_t> forwarding_parameters;
    pfcp_core::encode_ie(forwarding_parameters,
                         static_cast<std::uint16_t>(pfcp_core::IeType::DestinationInterface),
                         pfcp_core::encode_destination_interface(
                             vn_instance.empty()
                                 ? pfcp_core::InterfaceValue::Core
                                 : pfcp_core::InterfaceValue::VnInternalDestination));
    if (!vn_instance.empty()) { // 8.2.118 NOTE 4: this interface has no type
        pfcp_core::encode_ie(forwarding_parameters,
                             static_cast<std::uint16_t>(pfcp_core::IeType::NetworkInstance),
                             {vn_instance.begin(), vn_instance.end()});
    } else if (n3_to_n6) {
        pfcp_core::encode_ie(forwarding_parameters,
                             static_cast<std::uint16_t>(pfcp_core::IeType::InterfaceType3gpp),
                             {pfcp_core::kInterfaceTypeN6});
    }

    std::vector<std::uint8_t> create_far;
    pfcp_core::encode_ie(create_far,
                         static_cast<std::uint16_t>(pfcp_core::IeType::FarId),
                         pfcp_core::encode_far_id(1));
    pfcp_core::encode_ie(create_far,
                         static_cast<std::uint16_t>(pfcp_core::IeType::ApplyAction),
                         pfcp_core::encode_apply_action_forward());
    pfcp_core::encode_ie(create_far,
                         static_cast<std::uint16_t>(pfcp_core::IeType::ForwardingParameters),
                         forwarding_parameters);

    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreatePdr), create_pdr);
    pfcp_core::encode_ie(ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreateFar), create_far);

    // ADR-0806: the session URR for a volume grant, a time grant or both (smf::pcc::urr_body; with
    // a volume grant only, the same URR as before).
    if (granted_total_volume_octets.has_value() || granted_time_s.has_value()) {
        pfcp_core::encode_ie(ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::CreateUrr),
                             smf::pcc::urr_body(kUrrId,
                                                granted_total_volume_octets,
                                                granted_time_s,
                                                g_usage_inactivity_detection_s));
        spdlog::info(
            "smf: provisioning URR {} for pduSessionId {}: volume quota={} octets, "
            "time quota={} s",
            kUrrId,
            pdu_session_id,
            granted_total_volume_octets.has_value() ? std::to_string(*granted_total_volume_octets)
                                                    : std::string("none"),
            granted_time_s.has_value() ? std::to_string(*granted_time_s) : std::string("none"));
    }

    // ADR-0308: the QER that makes PCF's throttle real on the user plane.
    //
    // README listed tiered/fair-use throttling as "decided, not enforced": PCF's `authSessAmbr`
    // reached the UE in the NAS Establishment Accept and was recorded, but never reached UPF, so
    // nothing rate-limited anything. UPF has had real QER enforcement in its datapath since
    // ADR-0071 (`register_qer` with an MBR); SMF simply never sent one. This closes that.
    //
    // Gate status is OPEN/OPEN: this QER exists to apply a RATE limit, not to block traffic.
    // Closing a gate here would drop the session's packets entirely, which is a different policy
    // decision (and one PCF expresses differently), so it is not inferred from an AMBR.
    if (ambr_uplink.has_value() || ambr_downlink.has_value() || session_gate_closed.has_value()) {
        const auto ul_kbps =
            ambr_uplink.has_value() ? smf::ambr_to_kbps(*ambr_uplink) : std::nullopt;
        const auto dl_kbps =
            ambr_downlink.has_value() ? smf::ambr_to_kbps(*ambr_downlink) : std::nullopt;
        const bool no_rate = !ul_kbps.has_value() && !dl_kbps.has_value();
        if (no_rate && !session_gate_closed.has_value()) {
            spdlog::warn("smf: PCF's authSessAmbr (ul={}, dl={}) is not a rate this build can "
                         "parse -- NO QER sent, so the session is UNTHROTTLED rather than "
                         "throttled by a guessed value",
                         ambr_uplink.value_or("<none>"),
                         ambr_downlink.value_or("<none>"));
        } else {
            std::vector<std::uint8_t> create_qer;
            pfcp_core::encode_ie(create_qer,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::QerId),
                                 pfcp_core::encode_qer_id(kQerId));
            pfcp_core::GateStatus gate{};
            gate.ul_closed = session_gate_closed.value_or(false);
            gate.dl_closed = gate.ul_closed;
            pfcp_core::encode_ie(create_qer,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::GateStatus),
                                 pfcp_core::encode_gate_status(gate));
            pfcp_core::Mbr mbr{};
            mbr.ul_kbps = ul_kbps.value_or(0);
            mbr.dl_kbps = dl_kbps.value_or(0);
            if (!no_rate) {
                pfcp_core::encode_ie(create_qer,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::Mbr),
                                     pfcp_core::encode_mbr(mbr));
            }
            pfcp_core::encode_ie(create_qer,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::Qfi),
                                 pfcp_core::encode_qfi(qfi));
            pfcp_core::encode_ie(
                ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreateQer), create_qer);
            spdlog::info("smf: provisioning QER {} for pduSessionId {}: MBR ul={} kbps dl={} kbps "
                         "(from PCF authSessAmbr ul='{}' dl='{}')",
                         kQerId,
                         pdu_session_id,
                         mbr.ul_kbps,
                         mbr.dl_kbps,
                         ambr_uplink.value_or("<none>"),
                         ambr_downlink.value_or("<none>"));
        }
    }

    // ADR-0745: per SDF flow, the uplink PDR, its QER and its rating group's URR.
    smf::pcc::append_establishment_ies(ies,
                                       sdf_flows,
                                       ue,
                                       granted_by_rg,
                                       time_grants,
                                       session_gate_closed.has_value() ||
                                           mbr_from(ambr_uplink, ambr_downlink).has_value(),
                                       traffic_endpoint,
                                       n3_to_n6);
    if (traffic_endpoint) {
        pfcp_core::encode_ie(ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::CreateTrafficEndpoint),
                             smf::pcc::n3_endpoint(ue));
    }

    if (smf_n4u.has_value()) {
        smf::n4u::append_from_ue_rules(ies, *smf_n4u);
    }

    return send_n4_session_establishment(pfcp_peer, upf_ip, pdu_session_id, ies, ue, before_send);
}

// Real Nchf_ConvergedCharging_Create (TS 32.291, N40, ADR-0044), SMF's side -- see this file's own
// header for the approved Phase 4 scope. Sends the 3 mandatory ChargingDataRequest fields plus
// subscriberIdentifier and, since ADR-0753, pDUSessionChargingInformation (pduSessionID, dnnId,
// S-NSSAI from `sm_context`): it was left unset while the CHF had no rating engine, and stayed
// unset after the CHF began scoping prices on dnnId/sNSSAI (ADR-0303), so such prices never
// matched on N40. invocationSequenceNumber is always 1: this is the first (and, this stage, only)
// charging data invocation SMF ever sends for a given PDU session -- see chf's own file header for
// why the response doesn't get independently sequenced either. Best-effort: see file header.
// Returns the allocated ChargingDataRef (parsed from CHF's `location` header, same extraction
// pattern already used for PCF's smPolicyId above) plus, if CHF granted one, the real
// GrantedUnit.totalVolume octet count (ADR-0050, Stage 1) -- so perform_n4_session_establishment
// can provision a real Create URR with that exact quota rather than a fabricated one.
struct ChargingDataCreateResult {
    std::string charging_data_ref;
    std::optional<std::uint64_t> granted_total_volume_octets; // kDefaultRatingGroup's grant
    std::map<std::int64_t, std::uint64_t> granted_by_rg;      // ADR-0745: every grant
    std::string result_code; // kDefaultRatingGroup's, empty if the CHF sent none
    std::map<std::int64_t, std::uint32_t> granted_time_by_rg; // ADR-0806: GrantedUnit.time
};

// ADR-0888, TS 29.500 5.2.8: with an idempotency key the CHF, or the one that takes over from it,
// knows a request that comes again. While the first one is still being worked on it says so with
// 503 and Retry-After; when its CHF has died that ends with the claim (idempotency_claim_seconds of
// the CHF, 10 by default).
// ADR-0919: `network` names a partner network whose CHF gets the request over N47; empty: the CHF
// of this network. `never_sent` is set when no CHF can have got it.
tl::expected<sbi_core::http2::ClientResponse, std::string>
send_to_chf(sbi_core::http2::Client& client,
            sbi_core::OAuth2Client& oauth,
            const std::string& chf_base,
            const std::string& network,
            const std::string& path,
            const json& charging_data,
            const std::string& idempotency_key,
            bool* never_sent = nullptr) {
    constexpr int kAsksAgain = 15;
    using Answer = tl::expected<sbi_core::http2::ClientResponse, std::string>;
    sbi_core::http2::ClientRequest request;
    request.method = "POST";
    request.url = "/nchf-convergedcharging/v3/chargingdata" + path;
    request.headers.emplace("content-type", "application/json");
    request.headers.emplace(std::string(sbi_core::headers::kRequestInfo),
                            "idempotency-key=" + idempotency_key);
    request.body = charging_data.dump();

    std::function<Answer()> send;
    if (network.empty()) {
        const auto token = oauth.get_bearer_token();
        if (!token.has_value()) {
            if (never_sent != nullptr) {
                *never_sent = true;
            }
            return tl::make_unexpected("no token: " + token.error());
        }
        request.url = chf_base + request.url;
        request.headers.emplace("authorization", "Bearer " + *token);
        send = [&] { return client.send(request); };
    } else {
        const auto* home = g_home_chfs == nullptr ? nullptr : g_home_chfs->at(network);
        if (home == nullptr) {
            if (never_sent != nullptr) {
                *never_sent = true;
            }
            return tl::make_unexpected("network " + network + " is no partner any more");
        }
        send = [&, home] { return g_home_chfs->client.send(*home, request); };
    }
    for (int again = 0;; ++again) {
        auto response = send();
        if (!response && never_sent != nullptr) {
            *never_sent = sbi_core::roaming::PartnerClient::never_sent(response.error());
        }
        if (!response || response->status != 503 || again == kAsksAgain ||
            std::ranges::none_of(response->headers, [](const auto& h) {
                return strcasecmp(h.first.c_str(), "retry-after") == 0;
            })) {
            return response;
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

// ADR-0963: a Create or a Release, which is sent again later when the CHF does not answer.
tl::expected<sbi_core::http2::ClientResponse, std::string>
send_to_chf_until_answered(sbi_core::http2::Client& client,
                           sbi_core::OAuth2Client& oauth,
                           const std::string& chf_base,
                           const smf::ChfRequests::Request& request,
                           const std::string& idempotency_key) {
    g_chf_requests->begin(idempotency_key, request);
    bool never_sent = false;
    auto response = send_to_chf(client,
                                oauth,
                                chf_base,
                                request.network,
                                request.path,
                                request.body,
                                idempotency_key,
                                &never_sent);
    // A Create that no CHF can have got opened no session.
    if (response.has_value() ? smf::ChfRequests::decided(response->status)
                             : never_sent && request.path.empty()) {
        g_chf_requests->answered(idempotency_key);
    } else {
        g_chf_requests->not_answered(idempotency_key);
    }
    return response;
}

std::string charging_request_key(const std::string& smf_instance_id,
                                 const std::string& charging_data_ref,
                                 std::int64_t invocation) {
    return smf_instance_id + "-" + charging_data_ref + "-" + std::to_string(invocation);
}

std::optional<ChargingDataCreateResult>
perform_n40_charging_data_create(sbi_core::http2::Client& chf_client,
                                 sbi_core::OAuth2Client& chf_oauth,
                                 const std::string& chf_base,
                                 const std::string& smf_instance_id,
                                 const std::string& supi,
                                 std::uint8_t pdu_session_id,
                                 const json& sm_context,
                                 const std::vector<std::int64_t>& extra_rating_groups = {},
                                 // ADR-0919: the visitor's home network, whose CHF is asked.
                                 const std::string& network = {},
                                 // ADR-0919: for the QoS flows only, without quota.
                                 bool qos_flows_only = false) {
    sbi_gen::NFIdentification_Nchf_ConvergedCharging nf_id{};
    nf_id.nFName = smf_instance_id;
    nf_id.nFIPv4Address = "127.0.0.1";
    nf_id.nodeFunctionality.value = sbi_gen::NodeFunctionality_Nchf_ConvergedCharging::SMF;

    sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging chf_req{};
    chf_req.nfConsumerIdentification = nf_id;
    chf_req.invocationTimeStamp = sbi_core::format_rfc3339(std::chrono::system_clock::now());
    chf_req.invocationSequenceNumber = 1;
    chf_req.subscriberIdentifier = supi;
    // ADR-0753: the session's DNN and S-NSSAI, so the CHF can rate DNN- or slice-scoped prices.
    chf_req.pDUSessionChargingInformation = smf::pdu_session_charging_information_from(sm_context);
    // ADR-0048: a real online-charging quota request. ratingGroup is TS 32.291's one mandatory
    // field on MultipleUnitUsage (confirmed directly against the vendored YAML's `required:`
    // block); requestedUnit is deliberately omitted -- this build has no real traffic-volume
    // estimator to request against, so CHF grants a full quota from its own rate-plan lookup
    // rather than SMF requesting a specific amount (see nfs/chf/src/main.cpp's own comment).
    sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging unit_usage{};
    unit_usage.ratingGroup = kDefaultRatingGroup;
    std::optional<std::string> upf_id; // ADR-0851
    if (const auto it = sm_context.find("upfId"); it != sm_context.end()) {
        upf_id = it->get<std::string>();
    }
    unit_usage.uPFID = upf_id;
    if (qos_flows_only) {
        chf_req.roamingQBCInformation.emplace().uPFID = upf_id;
    } else {
        chf_req.multipleUnitUsage =
            std::vector<sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging>{unit_usage};
    }
    // ADR-0745: one MultipleUnitUsage (a units request) per further rating group, e.g. voice.
    for (const auto rating_group : extra_rating_groups) {
        if (rating_group == kDefaultRatingGroup || qos_flows_only) {
            continue;
        }
        sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging extra{};
        extra.ratingGroup = rating_group;
        extra.uPFID = upf_id;
        chf_req.multipleUnitUsage->push_back(extra);
    }

    auto chf_resp = send_to_chf_until_answered(chf_client,
                                               chf_oauth,
                                               chf_base,
                                               {.network = network, .path = "", .body = chf_req},
                                               sbi_core::generate_uuid_v4());
    if (!chf_resp.has_value()) {
        spdlog::warn("smf: could not reach CHF for Nchf_ConvergedCharging_Create, pduSessionId "
                     "{}: {}",
                     pdu_session_id,
                     chf_resp.error());
        return std::nullopt;
    }
    if (chf_resp->status != 201) {
        spdlog::warn("smf: CHF Nchf_ConvergedCharging_Create returned unexpected status {} for "
                     "pduSessionId {}",
                     chf_resp->status,
                     pdu_session_id);
        return std::nullopt;
    }
    std::string charging_data_ref;
    if (const auto location_it = chf_resp->headers.find("location");
        location_it != chf_resp->headers.end()) {
        const auto& location = location_it->second;
        charging_data_ref = location.substr(location.find_last_of('/') + 1);
        if (!charging_data_ref.empty() && !network.empty()) {
            charging_data_ref = smf::roaming::ref_at(charging_data_ref, network);
        }
    }
    if (charging_data_ref.empty()) {
        spdlog::warn("smf: CHF Nchf_ConvergedCharging_Create succeeded but returned no usable "
                     "location header for pduSessionId {}, Release will not be possible for this "
                     "session",
                     pdu_session_id);
        return std::nullopt;
    }
    // ADR-0050 Stage 1: extract the real granted quota (if any) so N4 Session Establishment can
    // provision a real Create URR with it. Best-effort parse -- an empty/malformed body still
    // leaves the ChargingDataRef usable, just with no URR provisioned this call (same "grants
    // nothing" fallback ADR-0048 already established for a catalog with no matching offering).
    std::optional<std::uint64_t> granted_total_volume_octets;
    std::map<std::int64_t, std::uint64_t> granted_by_rg;
    std::string result_code;
    std::map<std::int64_t, std::uint32_t> granted_time_by_rg; // ADR-0806
    try {
        const auto resp_body =
            json::parse(chf_resp->body).get<sbi_gen::ChargingDataResponse_Nchf_ConvergedCharging>();
        // ADR-0745: each MultipleUnitInformation names its ratingGroup; the default rating group's
        // grant drives the session URR as before.
        if (resp_body.multipleUnitInformation.has_value()) {
            for (const auto& info : *resp_body.multipleUnitInformation) {
                if (info.ratingGroup == kDefaultRatingGroup && info.resultCode.has_value()) {
                    result_code = info.resultCode->value;
                }
                // ADR-0806: GrantedUnit.time (TS 32.291, Uint32 seconds) is kept per rating group;
                // zero seconds count as nothing, as zero octets do (TS 32.255 5.2.1.8).
                if (info.grantedUnit.has_value() && info.grantedUnit->time.value_or(0) > 0) {
                    granted_time_by_rg[info.ratingGroup] =
                        static_cast<std::uint32_t>(*info.grantedUnit->time);
                }
                if (!info.grantedUnit.has_value() ||
                    info.grantedUnit->totalVolume.value_or(0) <= 0) { // TS 32.255 5.2.1.8
                    continue;
                }
                granted_by_rg[info.ratingGroup] =
                    static_cast<std::uint64_t>(*info.grantedUnit->totalVolume);
                if (info.ratingGroup == kDefaultRatingGroup) {
                    granted_total_volume_octets = granted_by_rg[info.ratingGroup];
                }
            }
        }
    } catch (const json::exception& e) {
        spdlog::warn("smf: could not parse CHF's ChargingDataResponse body for pduSessionId {}: {}",
                     pdu_session_id,
                     e.what());
    }

    spdlog::info("smf: Nchf_ConvergedCharging_Create succeeded for pduSessionId {}, "
                 "ChargingDataRef={}, granted total volume={}",
                 pdu_session_id,
                 charging_data_ref,
                 granted_total_volume_octets.has_value()
                     ? std::to_string(*granted_total_volume_octets) + " octets"
                     : "none");
    ChargingDataCreateResult result{
        charging_data_ref, granted_total_volume_octets, granted_by_rg, result_code};
    result.granted_time_by_rg = granted_time_by_rg; // ADR-0806
    return result;
}

// Real Nchf_ConvergedCharging_Release (TS 32.291, N40, ADR-0046), SMF's side.
// POST /chargingdata/{ChargingDataRef}/release, same real spec shape as Create's request body
// (ChargingDataRequest) -- sent with the same content as Create: the 3 mandatory fields,
// subscriberIdentifier and the session's pDUSessionChargingInformation (ADR-0753). Best-effort:
// matches DeleteSMPolicy's discipline in ReleaseSMContext's handler -- local session release must
// not get stuck on CHF being unreachable.
//
// `invocation_sequence_number` is real, caller-supplied (via ChargingDataInvocationSeqStore), not
// a hardcoded literal -- see that store's own comment for the real TS 32.291 "strictly increasing
// per invocation" violation this closes (a session that had at least one Update before Release
// would previously send invocationSequenceNumber=2 for Release even after Update already used 2,
// 3, ... for the same ChargingDataRef).

bool perform_n40_charging_data_release(
    sbi_core::http2::Client& chf_client,
    sbi_core::OAuth2Client& chf_oauth,
    const std::string& chf_base,
    const std::string& smf_instance_id,
    const std::string& supi,
    const std::string& charging_data_ref,
    std::int64_t invocation_sequence_number,
    const std::vector<FinalUsage>& final_usages,
    const std::map<std::uint32_t, std::int64_t>& urr_rating_groups,
    const std::optional<sbi_gen::PDUSessionChargingInformation_Nchf_ConvergedCharging>&
        pdu_charging,
    // ADR-0919: what the QoS flows of a visitor carried, for the CHF of this network.
    const std::optional<sbi_gen::RoamingQBCInformation_Nchf_ConvergedCharging>& qos_flows =
        std::nullopt) {
    sbi_gen::NFIdentification_Nchf_ConvergedCharging nf_id{};
    nf_id.nFName = smf_instance_id;
    nf_id.nFIPv4Address = "127.0.0.1";
    nf_id.nodeFunctionality.value = sbi_gen::NodeFunctionality_Nchf_ConvergedCharging::SMF;

    sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging chf_req{};
    chf_req.nfConsumerIdentification = nf_id;
    chf_req.invocationTimeStamp = sbi_core::format_rfc3339(std::chrono::system_clock::now());
    chf_req.invocationSequenceNumber = invocation_sequence_number;
    chf_req.subscriberIdentifier = supi;
    chf_req.pDUSessionChargingInformation = pdu_charging; // ADR-0753
    chf_req.roamingQBCInformation = qos_flows;
    // ADR-0522, TS 32.255 5.2.2.2.4 step 2ch-a: trigger "End of PDU session", which TS 32.291
    // encodes as triggerType FINAL on session level; reported immediately (TS 32.255 table
    // 5.2.1.4.1).
    sbi_gen::Trigger_Nchf_ConvergedCharging end_of_session{};
    end_of_session.triggerType = "FINAL"; // TriggerType is an opaque anyOf (json) in sbi_gen
    end_of_session.triggerCategory.value =
        sbi_gen::TriggerCategory_Nchf_ConvergedCharging::IMMEDIATE_REPORT;
    chf_req.triggers = std::vector<sbi_gen::Trigger_Nchf_ConvergedCharging>{end_of_session};
    // ADR-0745: one MultipleUnitUsage per final usage report, under its URR's rating group.
    for (const auto& final_usage : final_usages) {
        const auto rg = urr_rating_groups.find(final_usage.urr_id);
        sbi_gen::UsedUnitContainer_Nchf_ConvergedCharging used_unit{};
        used_unit.localSequenceNumber = final_usage.ur_seqn;
        used_unit.totalVolume = static_cast<std::int64_t>(final_usage.total_volume_octets);
        // ADR-0806: UsedUnitContainer.time (TS 32.291, Uint32 seconds) from the Duration
        // Measurement.
        if (final_usage.duration_s.has_value()) {
            used_unit.time = *final_usage.duration_s;
        }
        sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging unit_usage{};
        unit_usage.ratingGroup = final_usage.rating_group.value_or(
            rg != urr_rating_groups.end() ? rg->second : kDefaultRatingGroup);
        unit_usage.uPFID = g_charging_sessions->upf(charging_data_ref, unit_usage.ratingGroup);
        unit_usage.usedUnitContainer =
            std::vector<sbi_gen::UsedUnitContainer_Nchf_ConvergedCharging>{used_unit};
        if (!chf_req.multipleUnitUsage.has_value()) {
            chf_req.multipleUnitUsage.emplace();
        }
        chf_req.multipleUnitUsage->push_back(unit_usage);
    }

    const auto where = smf::roaming::charging_ref(charging_data_ref);
    auto chf_resp = send_to_chf_until_answered(
        chf_client,
        chf_oauth,
        chf_base,
        {.network = where.network, .path = "/" + where.at_chf + "/release", .body = chf_req},
        charging_request_key(smf_instance_id, charging_data_ref, invocation_sequence_number));
    if (!chf_resp.has_value()) {
        spdlog::warn("smf: could not reach CHF for Nchf_ConvergedCharging_Release, "
                     "ChargingDataRef={}: {}",
                     charging_data_ref,
                     chf_resp.error());
        return false;
    }
    if (chf_resp->status != 204) {
        spdlog::warn("smf: CHF Nchf_ConvergedCharging_Release returned unexpected status {} for "
                     "ChargingDataRef={}",
                     chf_resp->status,
                     charging_data_ref);
        return false;
    }
    spdlog::info("smf: Nchf_ConvergedCharging_Release succeeded for ChargingDataRef={}",
                 charging_data_ref);
    return true;
}

// Real Nchf_ConvergedCharging_Update (TS 32.291, N40, ADR-0050 Stage 3), SMF's side. POST
// /chargingdata/{ChargingDataRef}/update -- confirmed directly against the real, vendored
// TS32291_Nchf_ConvergedCharging.yaml (the path exists verbatim, sharing Create's own
// ChargingDataRequest/ChargingDataResponse schemas). Reports real consumed usage via
// multipleUnitUsage[0].usedUnitContainer[0]: MultipleUnitUsage's one mandatory field is
// ratingGroup (confirmed from the same YAML's `required:` block, same discipline as Create's own
// comment); UsedUnitContainer's one mandatory field is localSequenceNumber (confirmed
// independently), populated here with the real UR-SEQN this Usage Report carried (TS 29.244's own
// per-URR report counter -- this build has no separate CHF-facing usage-report sequence concept
// of its own, and reusing it is a real, traceable value rather than an arbitrary counter).
//
// invocation_sequence_number is real, caller-supplied (via ChargingDataInvocationSeqStore, shared
// with Create and Release) -- the interaction this comment used to flag as unfixed (Release's own
// hardcoded literal 2 potentially colliding with an Update's real counter) is closed; see
// ChargingDataInvocationSeqStore's own comment.
//
// ADR-0050 Stage 5: also returns the real re-authorized GrantedUnit.totalVolume (when CHF's real
// Update endpoint, now built, returns one) -- the exact grant Stage 5 needs to compute the new,
// absolute Volume Threshold/Volume Quota values for a follow-on Session Modification Request.
struct ChargingDataUpdateResult {
    std::optional<std::uint64_t> granted_total_volume_octets; // never 0
    std::string result_code; // MultipleUnitInformation.resultCode, empty if the CHF sent none
    std::optional<std::uint32_t> granted_time_s; // ADR-0806: GrantedUnit.time
};

std::optional<ChargingDataUpdateResult> perform_n40_charging_data_update(
    sbi_core::http2::Client& chf_client,
    sbi_core::OAuth2Client& chf_oauth,
    const std::string& chf_base,
    const std::string& smf_instance_id,
    const std::string& supi,
    const std::string& charging_data_ref,
    std::int64_t invocation_sequence_number,
    std::int64_t rating_group,
    std::int64_t local_sequence_number,
    // ADR-0830: std::nullopt asks for quota without reporting usage (requestedUnit).
    std::optional<std::uint64_t> used_total_volume_octets,
    const std::optional<sbi_gen::PDUSessionChargingInformation_Nchf_ConvergedCharging>&
        pdu_charging,
    bool retransmission = false,
    // ADR-0837: the last usage of a rating group whose last service data flow ended.
    bool rating_group_ended = false,
    // ADR-0806: the report's Duration Measurement, sent as UsedUnitContainer.time.
    std::optional<std::uint32_t> used_time_s = std::nullopt,
    // ADR-0889: set when a CHF may have got the request, whatever became of the answer.
    bool* may_have_arrived = nullptr) {
    sbi_gen::NFIdentification_Nchf_ConvergedCharging nf_id{};
    nf_id.nFName = smf_instance_id;
    nf_id.nFIPv4Address = "127.0.0.1";
    nf_id.nodeFunctionality.value = sbi_gen::NodeFunctionality_Nchf_ConvergedCharging::SMF;

    sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging unit_usage{};
    unit_usage.ratingGroup = rating_group;
    unit_usage.uPFID = g_charging_sessions->upf(charging_data_ref, rating_group);
    if (used_total_volume_octets.has_value()) {
        sbi_gen::UsedUnitContainer_Nchf_ConvergedCharging used_unit{};
        used_unit.localSequenceNumber = local_sequence_number;
        used_unit.totalVolume = static_cast<std::int64_t>(*used_total_volume_octets);
        if (used_time_s.has_value()) {
            used_unit.time = *used_time_s; // ADR-0806
        }
        if (rating_group_ended) {
            // TS 32.255 V19.7.0 table 5.2.1.4.1 "Termination of service data flow", level RG,
            // reported immediately. TS 32.291's TriggerType has no value of that name; FINAL at
            // container level is this build's reading of it.
            sbi_gen::Trigger_Nchf_ConvergedCharging ended{};
            ended.triggerType = "FINAL";
            ended.triggerCategory.value =
                sbi_gen::TriggerCategory_Nchf_ConvergedCharging::IMMEDIATE_REPORT;
            used_unit.triggers = std::vector<sbi_gen::Trigger_Nchf_ConvergedCharging>{ended};
        }
        unit_usage.usedUnitContainer =
            std::vector<sbi_gen::UsedUnitContainer_Nchf_ConvergedCharging>{used_unit};
    } else {
        unit_usage.requestedUnit.emplace();
    }

    sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging chf_req{};
    chf_req.nfConsumerIdentification = nf_id;
    chf_req.invocationTimeStamp = sbi_core::format_rfc3339(std::chrono::system_clock::now());
    chf_req.invocationSequenceNumber = invocation_sequence_number;
    chf_req.pDUSessionChargingInformation = pdu_charging; // ADR-0753
    // ADR-0668: a retry of an Update whose answer never arrived carries the same
    // invocationSequenceNumber and says so (ChargingDataRequest.retransmissionIndicator,
    // TS32291_Nchf_ConvergedCharging.yaml).
    if (retransmission) {
        chf_req.retransmissionIndicator = true;
    }
    chf_req.subscriberIdentifier = supi;
    chf_req.multipleUnitUsage =
        std::vector<sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging>{unit_usage};

    const auto where = smf::roaming::charging_ref(charging_data_ref);
    bool never_sent = false;
    auto chf_resp = send_to_chf(
        chf_client,
        chf_oauth,
        chf_base,
        where.network,
        "/" + where.at_chf + "/update",
        chf_req,
        charging_request_key(smf_instance_id, charging_data_ref, invocation_sequence_number),
        &never_sent);
    if (!chf_resp.has_value()) {
        spdlog::warn("smf: could not reach CHF for Nchf_ConvergedCharging_Update, "
                     "ChargingDataRef={}: {}",
                     charging_data_ref,
                     chf_resp.error());
        if (may_have_arrived != nullptr && !never_sent) {
            *may_have_arrived = true;
        }
        return std::nullopt;
    }
    if (may_have_arrived != nullptr) {
        *may_have_arrived = true;
    }
    if (chf_resp->status != 200) {
        spdlog::warn("smf: CHF Nchf_ConvergedCharging_Update returned unexpected status {} for "
                     "ChargingDataRef={}",
                     chf_resp->status,
                     charging_data_ref);
        return std::nullopt;
    }

    // Same best-effort parse discipline as perform_n40_charging_data_create's own grant parsing --
    // an empty/malformed body still means the Update itself succeeded (logged below), just with no
    // re-authorized quota to push to UPF this call.
    std::optional<std::uint64_t> granted_total_volume_octets;
    std::string result_code;
    std::optional<std::uint32_t> granted_time_s; // ADR-0806
    try {
        const auto resp_body =
            json::parse(chf_resp->body).get<sbi_gen::ChargingDataResponse_Nchf_ConvergedCharging>();
        if (resp_body.multipleUnitInformation.has_value() &&
            !resp_body.multipleUnitInformation->empty()) {
            const auto& info = resp_body.multipleUnitInformation->front();
            if (info.resultCode.has_value()) {
                result_code = info.resultCode->value;
            }
            // TS 32.255 5.2.1.8: zero units granted is the same as no quota.
            if (info.grantedUnit.has_value() && info.grantedUnit->totalVolume.value_or(0) > 0) {
                granted_total_volume_octets =
                    static_cast<std::uint64_t>(*info.grantedUnit->totalVolume);
            }
            // ADR-0806: GrantedUnit.time; zero seconds count as nothing (TS 32.255 5.2.1.8).
            if (info.grantedUnit.has_value() && info.grantedUnit->time.value_or(0) > 0) {
                granted_time_s = static_cast<std::uint32_t>(*info.grantedUnit->time);
            }
        }
    } catch (const json::exception& e) {
        spdlog::warn(
            "smf: could not parse CHF's ChargingDataResponse body for ChargingDataRef={}: {}",
            charging_data_ref,
            e.what());
    }

    spdlog::info("smf: Nchf_ConvergedCharging_Update succeeded for ChargingDataRef={}, reported {} "
                 "octets and {} used, re-authorized {} and {}",
                 charging_data_ref,
                 used_total_volume_octets.value_or(0),
                 used_time_s.has_value() ? std::to_string(*used_time_s) + " s" : "no time",
                 granted_total_volume_octets.has_value()
                     ? std::to_string(*granted_total_volume_octets) + " octets"
                     : "no volume",
                 granted_time_s.has_value() ? std::to_string(*granted_time_s) + " s" : "no time");
    return ChargingDataUpdateResult{granted_total_volume_octets, result_code, granted_time_s};
}

// Real Sx Session Modification Request (TS 29.244 §7.5.4, ADR-0050 Stage 5), SMF's side. Pushes a
// real, updated Volume Threshold/Volume Quota for the session's already-created URR via an Update
// URR IE (real type=13, confirmed against TS 29.244 Table 7.5.4.4-1) -- only URR ID (mandatory)
// plus the two fields actually being changed are sent, matching that table's own "present if X
// needs to be modified" convention (Measurement Method/Reporting Triggers are omitted: unchanged
// since Create). Header SEID is `up_seid` (the UP function's own F-SEID for this session, per this
// file's own established addressing-rule comment), not `cp_seid`.
// ADR-0328: the authSessAmbr PCF decided, as a pair of raw 3GPP BitRate strings.
//
// Establishment already did exactly this inline to build the session QER. Enforcement of a LATER
// decision has to derive the rate the same way or the two paths can disagree about what PCF asked
// for, so the logic lives here once and both call it. Returns nullopt/nullopt when the decision
// carries no session rule or the rule carries no AMBR -- an absent AMBR is not a request to
// throttle to zero.
struct AuthSessAmbr {
    std::optional<std::string> uplink;
    std::optional<std::string> downlink;
};

AuthSessAmbr auth_sess_ambr_from(const sbi_gen::SmPolicyDecision& decision) {
    AuthSessAmbr out;
    if (!decision.sessRules.has_value() || !decision.sessRules->is_object() ||
        decision.sessRules->empty()) {
        return out;
    }
    try {
        const auto rule = decision.sessRules->begin().value().get<sbi_gen::SessionRule>();
        if (rule.authSessAmbr.has_value()) {
            out.uplink = rule.authSessAmbr->uplink;
            out.downlink = rule.authSessAmbr->downlink;
        }
    } catch (const json::exception&) {
        // Malformed sessRules: left absent, so the caller sends nothing rather than enforcing a
        // rate it had to guess at.
    }
    return out;
}

// ADR-0642: the default QoS flow from PCF's first session rule (authDefQos 5QI and ARP), or the
// defaults of smf::n2::QosFlowSetup (5QI 9, ARP 8) if there is none. Disclosed, unchanged from
// before: the QFI is derived as 5QI & 0x3F; TS 23.501 lets the SMF assign any QFI.
smf::n2::QosFlowSetup default_qos_flow_from(const sbi_gen::SmPolicyDecision& decision) {
    smf::n2::QosFlowSetup flow;
    if (decision.sessRules.has_value() && decision.sessRules->is_object() &&
        !decision.sessRules->empty()) {
        try {
            const auto rule = decision.sessRules->begin().value().get<sbi_gen::SessionRule>();
            if (rule.authDefQos.has_value() && rule.authDefQos->n5qi.has_value()) {
                flow.five_qi = static_cast<long>(*rule.authDefQos->n5qi);
                flow.qfi = static_cast<std::uint8_t>(*rule.authDefQos->n5qi & 0x3F);
            }
            if (rule.authDefQos.has_value() && rule.authDefQos->arp.has_value()) {
                const auto& arp = *rule.authDefQos->arp;
                flow.arp_priority_level = static_cast<long>(arp.priorityLevel);
                flow.arp_may_trigger_pre_emption =
                    arp.preemptCap.value == sbi_gen::PreemptionCapability::MAY_PREEMPT;
                flow.arp_pre_emptable =
                    arp.preemptVuln.value == sbi_gen::PreemptionVulnerability::PREEMPTABLE;
            }
        } catch (const json::exception&) {
            // Malformed sessRules entry: the defaults stand.
        }
    }
    return flow;
}

// ADR-0522: TS 23.502 4.3.4.2 steps 2a-2b, N4 Session Release = PFCP Session Deletion (TS 29.244
// 7.5.6/7.5.7). The request is the header alone (addressed by the UP F-SEID); the response carries
// the Cause and, for a session with a URR, the final Usage Report (IE 79).
struct N4DeletionResult {
    bool accepted = false;
    bool unknown = false;                  // "Session context not found": the UPF does not have it
    std::optional<FinalUsage> final_usage; // the first report (log line)
    std::vector<FinalUsage> final_usages;  // ADR-0745: every URR's report
};

N4DeletionResult perform_n4_session_deletion(smf::PfcpPeer& pfcp_peer,
                                             const std::string& upf_ip,
                                             std::uint64_t up_seid) {
    N4DeletionResult result;
    const boost::asio::ip::udp::endpoint upf_endpoint(boost::asio::ip::make_address(upf_ip),
                                                      g_upf_pfcp_port);
    pfcp_core::Header req_header;
    req_header.has_seid = true;
    req_header.seid = up_seid;
    req_header.message_type = pfcp_core::MessageType::SessionDeletionRequest;
    req_header.sequence_number = pfcp_peer.allocate_sequence_number();
    const auto pdu = pfcp_core::encode_header(req_header, 0);

    const auto resp_ie_bytes =
        pfcp_peer.send_request_and_await_response(upf_endpoint,
                                                  pdu,
                                                  pfcp_core::MessageType::SessionDeletionResponse,
                                                  req_header.sequence_number,
                                                  "Session Deletion");
    if (!resp_ie_bytes.has_value()) {
        return result;
    }
    const auto resp_ies = pfcp_core::decode_ies(*resp_ie_bytes);
    if (!resp_ies.has_value()) {
        return result;
    }
    const auto* cause_ie =
        pfcp_core::find_ie(*resp_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Cause));
    const auto cause =
        cause_ie != nullptr ? pfcp_core::decode_cause(cause_ie->value) : std::nullopt;
    if (!cause.has_value() || *cause != pfcp_core::Cause::RequestAccepted) {
        spdlog::warn("smf: UPF rejected N4 Session Deletion (UP F-SEID={:#x}, cause={})",
                     up_seid,
                     cause.has_value() ? static_cast<int>(*cause) : -1);
        result.unknown = cause == pfcp_core::Cause::SessionContextNotFound;
        return result;
    }
    result.accepted = true;

    result.final_usages =
        final_usages_from(*resp_ies, pfcp_core::IeType::UsageReportSessionDeletion, up_seid);
    if (!result.final_usages.empty()) {
        result.final_usage = result.final_usages.front();
    }
    spdlog::info("smf: UPF released N4 session (UP F-SEID={:#x}){}",
                 up_seid,
                 result.final_usage.has_value()
                     ? ", final usage " + std::to_string(result.final_usage->total_volume_octets) +
                           " octets"
                     : std::string{});
    return result;
}

// ADR-0929: what the 5G VN groups ask of the UPFs.
smf::vn::N4 vn_n4(smf::PfcpPeer& pfcp_peer) {
    return {
        .establish = [&pfcp_peer](const std::string& upf_ip, const std::vector<std::uint8_t>& rules)
            -> std::optional<smf::vn::Established> {
            const auto made = send_n4_session_establishment(
                pfcp_peer, upf_ip, /*pdu_session_id=*/0, rules, {}, nullptr);
            if (!made.has_value()) {
                return std::nullopt;
            }
            const auto n19 = made->tunnels.find(smf::vn::kN19PdrId);
            if (n19 == made->tunnels.end()) {
                spdlog::warn("smf: the UPF at {} gave no F-TEID for N19", upf_ip);
                perform_n4_session_deletion(pfcp_peer, upf_ip, made->up_seid);
                return std::nullopt;
            }
            return smf::vn::Established{made->up_seid, n19->second};
        },
        .modify =
            [&pfcp_peer](const std::string& upf_ip,
                         std::uint64_t up_seid,
                         const std::vector<std::uint8_t>& rules) {
                return send_n4_modification(pfcp_peer,
                                            json{{"upSeid", up_seid}, {"upfIp", upf_ip}},
                                            rules,
                                            "Session Modification (5G VN group)");
            },
        .remove =
            [&pfcp_peer](const std::string& upf_ip, std::uint64_t up_seid) {
                const auto answer = perform_n4_session_deletion(pfcp_peer, upf_ip, up_seid);
                return answer.accepted || answer.unknown;
            },
    };
}

// ADR-0878, TS 23.502 4.3.5.4 steps 3 and 4 during the establishment: the uplink classifier with
// the way to the anchor UPF, then the anchor with the way back. nullopt: neither UPF has a part of
// it left, except that the anchor may have the downlink rule.
std::optional<N4EstablishmentResult>
insert_uplink_classifier(smf::PfcpPeer& pfcp_peer,
                         const smf::UpfPool::Upf& anchor_upf,
                         const N4EstablishmentResult& anchor,
                         const smf::UpfPool::Upf& classifier_upf,
                         std::uint8_t pdu_session_id,
                         smf::ulcl::Session session,
                         const std::vector<smf::pcc::SdfFlow>& anchor_flows,
                         bool anchor_qer_installed,
                         const std::function<void(std::uint64_t)>& before_send) {
    if (!anchor.ul_teid.has_value() || !anchor.ul_ipv4.has_value()) {
        return std::nullopt;
    }
    session.anchor = {*anchor.ul_teid, *anchor.ul_ipv4};
    auto classifier = send_n4_session_establishment(pfcp_peer,
                                                    classifier_upf.ipv4,
                                                    pdu_session_id,
                                                    smf::ulcl::establishment_rules(session),
                                                    session.ue,
                                                    before_send);
    if (!classifier.has_value()) {
        return std::nullopt;
    }
    const auto from_anchor = classifier->tunnels.find(smf::ulcl::kFromAnchorPdrId);
    std::optional<std::string> error;
    if (from_anchor == classifier->tunnels.end()) {
        error = "the UPF gave no F-TEID for N9";
    } else {
        std::vector<std::uint8_t> flow_ies;
        smf::pcc::append_downlink_ies(
            flow_ies, anchor_flows, session.ue, session.granted_octets, session.time_grants);
        error = install_downlink_far(pfcp_peer,
                                     anchor.up_seid,
                                     anchor_upf.ipv4,
                                     from_anchor->second.teid,
                                     from_anchor->second.ipv4,
                                     "uplink classifier",
                                     session.ue,
                                     session.qfi,
                                     anchor_qer_installed,
                                     session_urr(session.granted_octets, session.time_grants),
                                     flow_ies);
    }
    if (error.has_value()) {
        spdlog::warn("smf: uplink classifier at {}: {}", classifier_upf.ipv4, *error);
        perform_n4_session_deletion(pfcp_peer, classifier_upf.ipv4, classifier->up_seid);
        return std::nullopt;
    }
    spdlog::info("smf: pduSessionId {}: uplink classifier at UPF {}, {} flow(s) leave there, the "
                 "others at UPF {}",
                 pdu_session_id,
                 classifier_upf.ipv4,
                 session.flows.size(),
                 anchor_upf.ipv4);
    return classifier;
}

// ADR-0328: re-authorise the session QER on the user plane after PCF changes its mind.
//
// TS 29.244 Session Modification Request carries Update QER; the QER id is the same kQerId the
// establishment path installs, so this re-rates the session that already exists rather than
// adding a second, competing rate limit. `create_instead` sends Create QER for the case where
// establishment installed none (PCF's original decision carried no parsable AMBR): updating a QER
// that was never created would be rejected by UPF, and silently doing nothing would leave a
// subscriber who hit their spending limit running at full rate.
bool perform_n4_session_modification_update_qer(smf::PfcpPeer& pfcp_peer,
                                                const std::string& upf_ip,
                                                std::uint64_t up_seid,
                                                std::uint32_t qer_id,
                                                const std::optional<pfcp_core::Mbr>& mbr,
                                                bool create_instead,
                                                bool gate_closed) {
    const boost::asio::ip::udp::endpoint upf_endpoint(boost::asio::ip::make_address(upf_ip),
                                                      g_upf_pfcp_port);

    std::vector<std::uint8_t> qer;
    pfcp_core::encode_ie(qer,
                         static_cast<std::uint16_t>(pfcp_core::IeType::QerId),
                         pfcp_core::encode_qer_id(qer_id));
    // The gate is closed only for a flow the CHF refused quota for (ADR-0830). A rate change never
    // closes it: that is a different policy decision, not inferred from an AMBR.
    pfcp_core::GateStatus gate{};
    gate.ul_closed = gate_closed;
    gate.dl_closed = gate_closed;
    pfcp_core::encode_ie(qer,
                         static_cast<std::uint16_t>(pfcp_core::IeType::GateStatus),
                         pfcp_core::encode_gate_status(gate));
    if (mbr.has_value()) {
        pfcp_core::encode_ie(
            qer, static_cast<std::uint16_t>(pfcp_core::IeType::Mbr), pfcp_core::encode_mbr(*mbr));
    }

    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(create_instead ? pfcp_core::IeType::CreateQer
                                                                   : pfcp_core::IeType::UpdateQer),
                         qer);

    pfcp_core::Header req_header;
    req_header.has_seid = true;
    req_header.seid = up_seid;
    req_header.message_type = pfcp_core::MessageType::SessionModificationRequest;
    req_header.sequence_number = pfcp_peer.allocate_sequence_number();

    auto pdu = pfcp_core::encode_header(req_header, static_cast<std::uint16_t>(ies.size()));
    pdu.insert(pdu.end(), ies.begin(), ies.end());

    const auto resp_ie_bytes = pfcp_peer.send_request_and_await_response(
        upf_endpoint,
        pdu,
        pfcp_core::MessageType::SessionModificationResponse,
        req_header.sequence_number,
        "Session Modification");
    if (!resp_ie_bytes.has_value()) {
        return false;
    }
    const auto resp_ies = pfcp_core::decode_ies(*resp_ie_bytes);
    const auto* cause_ie =
        resp_ies.has_value()
            ? pfcp_core::find_ie(*resp_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Cause))
            : nullptr;
    const auto cause =
        cause_ie != nullptr ? pfcp_core::decode_cause(cause_ie->value) : std::nullopt;
    if (!cause.has_value() || *cause != pfcp_core::Cause::RequestAccepted) {
        spdlog::warn("smf: UPF rejected N4 Session Modification for QER {} (UP F-SEID={:#x}, "
                     "cause={})",
                     qer_id,
                     up_seid,
                     cause.has_value() ? static_cast<int>(*cause) : -1);
        return false;
    }
    if (mbr.has_value()) {
        spdlog::info("smf: UPF accepted QER {} re-authorisation (UP F-SEID={:#x}) -- ul={} kbps "
                     "dl={} kbps",
                     qer_id,
                     up_seid,
                     mbr->ul_kbps,
                     mbr->dl_kbps);
    }
    return true;
}

// ADR-0830: closes or opens both gates of the flow `urr_id` measures (TS 29.244 8.2.7).
bool set_flow_gate(smf::PfcpPeer& pfcp_peer,
                   const CpSeidSessionInfo& info,
                   std::uint32_t urr_id,
                   bool closed) {
    const auto qer = info.urr_qers.find(urr_id);
    const bool done = qer != info.urr_qers.end() &&
                      perform_n4_session_modification_update_qer(pfcp_peer,
                                                                 info.upf_ip,
                                                                 info.up_seid,
                                                                 qer->second,
                                                                 std::nullopt,
                                                                 /*create_instead=*/false,
                                                                 closed);
    if (done) {
        spdlog::info("smf: URR {} of ChargingDataRef={}: packets {}",
                     urr_id,
                     info.charging_data_ref,
                     closed ? "dropped, no quota" : "pass again");
    } else {
        spdlog::error("smf: could not {} the gate of URR {} of ChargingDataRef={}",
                      closed ? "close" : "open",
                      urr_id,
                      info.charging_data_ref);
    }
    return done;
}

bool perform_n4_session_modification_update_urr(
    smf::PfcpPeer& pfcp_peer,
    const std::string& upf_ip,
    std::uint64_t up_seid,
    std::uint32_t urr_id,
    std::uint64_t new_volume_threshold_octets,
    std::uint64_t new_volume_quota_octets,
    // ADR-0806: the Time Threshold / Time Quota to
    // set, and whether the volume pair is sent at all
    // (not for a URR that has no volume grant).
    std::optional<smf::usage::TimeRearm> time = std::nullopt,
    bool include_volume = true) {
    const boost::asio::ip::udp::endpoint upf_endpoint(boost::asio::ip::make_address(upf_ip),
                                                      g_upf_pfcp_port);

    std::vector<std::uint8_t> update_urr;
    pfcp_core::encode_ie(update_urr,
                         static_cast<std::uint16_t>(pfcp_core::IeType::UrrId),
                         pfcp_core::encode_urr_id(urr_id));
    if (include_volume) {
        pfcp_core::encode_ie(update_urr,
                             static_cast<std::uint16_t>(pfcp_core::IeType::VolumeThreshold),
                             pfcp_core::encode_volume_total(new_volume_threshold_octets));
        pfcp_core::encode_ie(update_urr,
                             static_cast<std::uint16_t>(pfcp_core::IeType::VolumeQuota),
                             pfcp_core::encode_volume_total(new_volume_quota_octets));
    }
    if (time.has_value()) { // ADR-0806: TS 29.244 Table 7.5.4.4-1
        pfcp_core::encode_ie(update_urr,
                             static_cast<std::uint16_t>(pfcp_core::IeType::TimeThreshold),
                             pfcp_core::encode_seconds(time->threshold_s));
        pfcp_core::encode_ie(update_urr,
                             static_cast<std::uint16_t>(pfcp_core::IeType::TimeQuota),
                             pfcp_core::encode_seconds(time->quota_s));
    }

    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies, static_cast<std::uint16_t>(pfcp_core::IeType::UpdateUrr), update_urr);

    pfcp_core::Header req_header;
    req_header.has_seid = true;
    req_header.seid = up_seid;
    req_header.message_type = pfcp_core::MessageType::SessionModificationRequest;
    req_header.sequence_number = pfcp_peer.allocate_sequence_number();

    auto pdu = pfcp_core::encode_header(req_header, static_cast<std::uint16_t>(ies.size()));
    pdu.insert(pdu.end(), ies.begin(), ies.end());

    const auto resp_ie_bytes = pfcp_peer.send_request_and_await_response(
        upf_endpoint,
        pdu,
        pfcp_core::MessageType::SessionModificationResponse,
        req_header.sequence_number,
        "Session Modification");
    if (!resp_ie_bytes.has_value()) {
        return false;
    }
    const auto resp_ies = pfcp_core::decode_ies(*resp_ie_bytes);
    const auto* cause_ie =
        resp_ies.has_value()
            ? pfcp_core::find_ie(*resp_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Cause))
            : nullptr;
    const auto cause =
        cause_ie != nullptr ? pfcp_core::decode_cause(cause_ie->value) : std::nullopt;
    if (!cause.has_value() || *cause != pfcp_core::Cause::RequestAccepted) {
        spdlog::warn("smf: UPF rejected N4 Session Modification for URR {} (UP F-SEID={:#x}, "
                     "cause={})",
                     urr_id,
                     up_seid,
                     cause.has_value() ? static_cast<int>(*cause) : -1);
        return false;
    }
    spdlog::info("smf: N4 Session Modification succeeded for URR {} (UP F-SEID={:#x}): "
                 "threshold={} octets, quota={} octets, time threshold={} s, time quota={} s",
                 urr_id,
                 up_seid,
                 include_volume ? std::to_string(new_volume_threshold_octets) : "unchanged",
                 include_volume ? std::to_string(new_volume_quota_octets) : "unchanged",
                 time.has_value() ? std::to_string(time->threshold_s) : "unchanged",
                 time.has_value() ? std::to_string(time->quota_s) : "unchanged");
    return true;
}

// ADR-0279. 0x45, from simulators/ransim/vendor/UERANSIM/src/lib/nas/enums.hpp's
// ESmCause::INSUFFICIENT_RESOURCES_FOR_SPECIFIC_SLICE (0b01000101) -- the same real source
// nas_5gsm_codec.cpp reads its message types from.
constexpr std::uint8_t kSmCauseInsufficientResourcesForSlice = 0x45;

// The PTI the UE used, so the reject can echo it. Re-extracts the n1SmMsg part rather than
// hoisting the whole (much later) Accept-building block up here: this runs only on the refusal
// path, and moving that block would restructure the success path for the sake of an error one.
// A PTI of 0 is what the UE sent if there is no decodable request, which is also what the spec's
// "no procedure transaction identity assigned" value is.
// ADR-0655: the decoded PDU Session Establishment Request in the n1SmMsg part, if any.
std::optional<smf::nas5gsm::EstablishmentRequestInfo>
extract_establishment_request(const sbi_core::http2::Request& req) {
    const auto content_type_it = req.headers.find("content-type");
    if (content_type_it == req.headers.end() ||
        !sbi_core::multipart::is_multipart_related(content_type_it->second)) {
        return std::nullopt;
    }
    auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
    if (!parts.has_value()) {
        return std::nullopt;
    }
    for (const auto& part : *parts) {
        if (!part.content_id.has_value()) {
            continue;
        }
        const std::vector<std::uint8_t> bytes(part.body.begin(), part.body.end());
        if (auto info = smf::nas5gsm::decode_establishment_request(bytes)) {
            return info;
        }
    }
    return std::nullopt;
}

// SmContextCreateError with a PDU SESSION ESTABLISHMENT REJECT for the UE.
sbi_core::http2::Response refuse_session(const std::string& supi,
                                         std::uint8_t pdu_session_id,
                                         std::uint8_t pti,
                                         std::uint8_t sm_cause,
                                         const std::string& title,
                                         const std::string& detail,
                                         const smf::congestion::Refusal* congested = nullptr) {
    const auto reject = smf::nas5gsm::encode_establishment_reject(
        pdu_session_id,
        pti,
        sm_cause,
        congested != nullptr ? std::optional(congested->back_off.octet) : std::nullopt);
    sbi_gen::ExtProblemDetails_Nsmf_PDUSession problem{};
    problem.status = congested != nullptr ? 503 : 403; // TS 29.502 table 6.1.7.3-1
    if (congested != nullptr) {
        problem.cause = congested->error();
    }
    problem.title = title;
    problem.detail = detail;
    sbi_gen::SmContextCreateError error{};
    error.error = problem;
    sbi_gen::RefToBinaryData n1_ref{};
    n1_ref.contentId = "n1SmMsg";
    error.n1SmMsg = n1_ref;
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/problem+json";
    json_part.body = json(error).dump();
    sbi_core::multipart::Part n1_part;
    n1_part.content_type = "application/vnd.3gpp.5gnas";
    n1_part.content_id = "n1SmMsg";
    n1_part.body = std::string(reject.begin(), reject.end());
    const auto encoded = sbi_core::multipart::encode({json_part, n1_part});
    spdlog::warn("smf: PDU SESSION REFUSED for SUPI {} pduSessionId {} -- {} (5GSM cause #{})",
                 supi,
                 pdu_session_id,
                 detail,
                 static_cast<int>(sm_cause));
    sbi_core::http2::Response resp;
    resp.status = static_cast<int>(*problem.status);
    resp.headers.emplace("content-type", encoded.content_type_header);
    resp.body = encoded.body;
    return resp;
}

// ADR-0922: what the anchor's session set-up gets from the serving SMF's request, and what it
// gives back for the answer.
struct AnchorCall {
    json peer; // kPeerSmfKey
    smf::ulcl::Tunnel serving;
    bool home_routed = false;
    // ADR-0924: the DNS server of an I-SMF with local offloading management.
    std::optional<smf::edge::Ipv4> easdf = std::nullopt;
    json created; // PduSessionCreatedData
    smf::n16::Bytes n1_info;
};

// TS 23.256 5.2.3.2 step 7: the USS has authorized the drone, its session goes on with the SM
// context it has.
struct AuthorizedDrone {
    std::string ref;
    json record;       // kUuaaKey
    smf::Bytes for_ue; // Service-level-AA container
};
// Of an SM context: the authorization, or "pending" before it.
constexpr const char* kUuaaKey = "uuaa";
// Of the PDU session, as TS 29.571 IpAddr.
std::optional<json> address_of(const json& stored) {
    for (const auto& [key, name] :
         {std::pair{"ueIpv4", "ipv4Addr"}, std::pair{"ueIpv6Prefix", "ipv6Prefix"}}) {
        if (const auto address = stored.value(key, std::string{}); !address.empty()) {
            return std::optional<json>(std::in_place, json{{name, address}});
        }
    }
    return std::nullopt;
}
bool waits_for_uss(const json& stored) {
    return stored.contains(kUuaaKey) && stored.at(kUuaaKey).value("pending", false);
}

std::optional<uas::ServiceLevelAa> drone_of(const sbi_core::http2::Request& req) {
    const auto type = req.headers.find("content-type");
    if (type == req.headers.end() || !sbi_core::multipart::is_multipart_related(type->second)) {
        return std::nullopt;
    }
    const auto parts = sbi_core::multipart::parse(type->second, req.body);
    if (parts.has_value()) {
        for (const auto& part : *parts) {
            if (const auto contents =
                    smf::service_level_aa_of_request({part.body.begin(), part.body.end()})) {
                return uas::decode_service_level_aa(*contents);
            }
        }
    }
    return std::nullopt;
}

std::optional<std::uint8_t> extract_request_pti(const sbi_core::http2::Request& req) {
    const auto content_type_it = req.headers.find("content-type");
    if (content_type_it == req.headers.end() ||
        !sbi_core::multipart::is_multipart_related(content_type_it->second)) {
        return std::nullopt;
    }
    auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
    if (!parts.has_value()) {
        return std::nullopt;
    }
    for (const auto& part : *parts) {
        if (!part.content_id.has_value()) {
            continue;
        }
        const std::vector<std::uint8_t> bytes(part.body.begin(), part.body.end());
        const auto info = smf::nas5gsm::decode_establishment_request(bytes);
        if (info.has_value()) {
            return info->pti;
        }
    }
    return std::nullopt;
}

// ADR-0279: distinguishes "this slice is full" from "this slice is not mine".
//
// TS 29.536's AcuFailureReason carries both: EXCEED_MAX_* means the quota is exhausted, while
// SLICE_NOT_FOUND means NSACF holds no admission configuration for that S-NSSAI at all. Only the
// first is a refusal. Treating the second as one would let an NSACF that simply does not manage a
// slice block every session on it -- the same reasoning as the fail-open on an unreachable NSACF,
// applied to an answer rather than to a failure to answer.
//
// Found by a test regression, not by review: the Sx-association gate creates sessions on sst=1
// with no SD, a different S-NSSAI from the configured sst=1/sd=000001, so NSACF correctly answered
// SLICE_NOT_FOUND and a blanket refusal turned that into a 403.
bool acu_failure_is_a_real_refusal(const std::string& body) {
    try {
        const auto parsed = json::parse(body);
        // A map: SUPI -> AcuFailureItem array (TS29536_Nnsacf_NSAC.yaml).
        for (const auto& [supi, failures] :
             parsed.value("acuFailureList", json::object()).items()) {
            for (const auto& item : failures) {
                if (item.value("reason", std::string{}).starts_with("EXCEED_MAX")) {
                    return true;
                }
            }
        }
    } catch (const json::exception&) {
        // An unparseable failure list is not evidence of a refusal.
        return false;
    }
    return false;
}

// ADR-0279: ask NSACF whether this PDU session may be established. Returns false ONLY on a real
// refusal -- unreachable, no token, or an unexpected status all admit, the same deliberate
// fail-open AMF's own report_ue_to_nsacf documents and for the same reason: NSAC is an operator
// quota mechanism with no authority over a session it could not evaluate.
bool admit_pdu_session_with_nsacf(sbi_core::http2::Client& nsacf_client,
                                  sbi_core::OAuth2Client& nsacf_oauth,
                                  const std::string& nsacf_base_url,
                                  const std::string& supi,
                                  std::int32_t pdu_session_id,
                                  const std::string& an_type,
                                  const sbi_gen::Snssai& snssai) {
    if (nsacf_base_url.empty()) {
        return true;
    }
    const auto token = nsacf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("smf: could not obtain an NSACF token for slice admission control: {}",
                      token.error());
        return true;
    }

    json snssai_json{{"sst", snssai.sst}};
    if (snssai.sd.has_value()) {
        snssai_json["sd"] = *snssai.sd;
    }
    json request;
    request["pduACRequestInfo"] = json::array(
        {json{{"supi", supi},
              {"anType", an_type},
              {"pduSessionId", pdu_session_id},
              {"acuOperationList",
               json::array({json{{"updateFlag", "INCREASE"}, {"snssai", snssai_json}}})}}});

    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = nsacf_base_url + "/nnsacf-nsac/v1/slices/pdus";
    http_req.headers.emplace("content-type", "application/json");
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = request.dump();

    auto resp = nsacf_client.send(http_req);
    if (!resp.has_value()) {
        spdlog::warn("smf: NSACF NumOfPDUsUpdate call failed for SUPI {} pduSessionId {}: {} -- "
                     "admitting, see this function's own fail-open note",
                     supi,
                     pdu_session_id,
                     resp.error());
        return true;
    }
    if (resp->status == 204) {
        spdlog::info("smf: NSACF admitted pduSessionId {} for SUPI {} on slice sst={}",
                     pdu_session_id,
                     supi,
                     snssai.sst);
        return true;
    }
    if (resp->status == 200) {
        // Only an EXCEED_MAX_* reason is a refusal -- see acu_failure_is_a_real_refusal.
        if (acu_failure_is_a_real_refusal(resp->body)) {
            spdlog::warn("smf: NSACF REFUSED pduSessionId {} for SUPI {}: {}",
                         pdu_session_id,
                         supi,
                         resp->body);
            return false;
        }
        spdlog::info("smf: NSACF reported a non-quota ACU failure for pduSessionId {} ({}) -- "
                     "admitting, it holds no quota for this slice",
                     pdu_session_id,
                     resp->body);
        return true;
    }
    spdlog::warn("smf: NSACF NumOfPDUsUpdate returned unexpected status {} for SUPI {} -- "
                 "admitting, see this function's own fail-open note",
                 resp->status,
                 supi);
    return true;
}

// ADR-0959: gives places back that sessions had. False when the NSACF has to be asked again.
bool give_places_back_to_nsacf(sbi_core::http2::Client& nsacf_client,
                               sbi_core::OAuth2Client& nsacf_oauth,
                               const std::string& nsacf_base_url,
                               const json& request) {
    if (nsacf_base_url.empty()) {
        return true;
    }
    const auto token = nsacf_oauth.get_bearer_token();
    if (!token.has_value()) {
        return false;
    }
    sbi_core::http2::ClientRequest http_req;
    http_req.method = "POST";
    http_req.url = nsacf_base_url + "/nnsacf-nsac/v1/slices/pdus";
    http_req.headers.emplace("content-type", "application/json");
    http_req.headers.emplace("authorization", "Bearer " + *token);
    http_req.body = request.dump();
    const auto resp = nsacf_client.send(http_req);
    if (!resp.has_value() || resp->status >= 500 || resp->status == 401 || resp->status == 429) {
        return false;
    }
    if (resp->status != 204) {
        spdlog::warn("smf: NSACF answered {} to places given back: {}", resp->status, resp->body);
    }
    return true;
}

// TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0621): the binary part that SmContextUpdateData's
// `n2SmInfo` (RefToBinaryData, TS29502_Nsmf_PDUSession.yaml) refers to did not decode as the
// NGAP transfer its n2SmInfoType declares. invalidParams names `/n2SmInfo`, the JSON body member
// that refers to the part; the part itself has no JSON Pointer. Title, detail and cause are what
// each of the six call sites sent before this ADR.
sbi_core::http2::Response n2_sm_info_not_decodable(const std::string& transfer_name) {
    return sbi_core::http2::problem_response(
        400,
        "Bad Request",
        "n2SmInfo is not a valid " + transfer_name,
        "MANDATORY_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer("/n2SmInfo"),
                                   "the referenced binary part is not a valid " + transfer_name)});
}

} // namespace

// ---- ADR-0523: PDU session release, TS 23.502 4.3.4.2 (non-roaming) ----
//
// One set of steps, three triggers: 1a (UE PDU SESSION RELEASE REQUEST via UpdateSMContext), 1b
// (PCF SM Policy Association termination request) and 1c (AMF ReleaseSMContext). What each trigger
// does is in its own route; the steps are here.
// ADR-0662: what the Nsmf_EventExposure session events and the UPF_EVENT relay need.
struct EeDeps {
    sbi_core::http2::Client& client;
    sbi_core::OAuth2Client& disc_oauth; // nnrf-disc, to find the UPF's nupf-ee endpoint
    sbi_core::OAuth2Client& upf_oauth;  // nupf-ee
    const std::string& nrf_base;
    smf::EventSubscriptionStore& event_subs;
    smf::ee::UpfLinks& upf_links;
    smf::ee::Dispatcher& dispatcher;
    // PDU_SES_EST and PDU_SES_REL reports per subscription. Only the dispatcher's thread uses it.
    std::unordered_map<std::string, std::int64_t> session_reports = {};
};

std::string ee_timestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&now, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

// TS29508 callback myNotification: POST {notifUri}, NsmfEventExposureNotification, 204 expected.
// Not retried; notifications carry no token (TS 33.501 13.4.1.0).
void ee_notify(sbi_core::http2::Client& client, const smf::ee::Notification& n) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = n.uri;
    req.headers.emplace(sbi_core::headers::kCallback, "Nsmf_EventExposure_myNotification");
    req.headers.emplace("content-type", "application/json");
    req.body = n.body.dump();
    const auto resp = client.send(req);
    if (!resp.has_value() || resp->status != 204) {
        spdlog::warn("smf: Nsmf_EventExposure notification to {} not accepted ({})",
                     n.uri,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
}

// The UPF's nupf-ee base URL, by Nnrf_NFDiscovery with service-names=nupf-ee.
std::optional<std::string> discover_nupf_ee(EeDeps& d, const std::string& upf_ip) {
    const auto token = d.disc_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("smf: no nnrf-disc token for nupf-ee discovery: {}", token.error());
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url =
        d.nrf_base +
        "/nnrf-disc/v1/nf-instances?target-nf-type=UPF&requester-nf-type=SMF&service-names=nupf-ee";
    req.headers.emplace("authorization", "Bearer " + *token);
    const auto resp = d.client.send(req);
    if (!resp.has_value() || resp->status != 200) {
        return std::nullopt;
    }
    try {
        return smf::ee::nupf_ee_base(json::parse(resp->body), upf_ip);
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

// The outcome of relaying one session's UPF_EVENT subscriptions (TS 23.502 4.15.4.5.2 step 4).
struct RelayFailure {
    int status = 500; // 400: the UPF refused the subscription; 502: no UPF answered
    std::string detail;
};

std::optional<RelayFailure> relay_upf_event(EeDeps& d,
                                            const std::string& sub_id,
                                            const json& sub,
                                            const smf::ee::SessionInfo& session) {
    const auto bodies = smf::ee::upf_subscription_bodies(sub, session);
    if (bodies.empty()) {
        return std::nullopt;
    }
    const auto base = discover_nupf_ee(d, session.upf_ip);
    if (!base.has_value()) {
        return RelayFailure{502, "no UPF Nupf_EventExposure endpoint found at the NRF"};
    }
    for (const auto& body : bodies) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = *base + "/nupf-ee/v1/ee-subscriptions";
        req.headers.emplace("content-type", "application/json");
        if (const auto token = d.upf_oauth.get_bearer_token(); token.has_value()) {
            req.headers.emplace("authorization", "Bearer " + *token);
        }
        req.body = body.dump();
        const auto resp = d.client.send(req);
        if (!resp.has_value()) {
            return RelayFailure{502, "the UPF did not answer: " + resp.error()};
        }
        if (resp->status != 201) {
            std::string detail =
                "the UPF refused the subscription (HTTP " + std::to_string(resp->status) + ")";
            try {
                const auto problem = json::parse(resp->body);
                if (problem.contains("detail")) {
                    detail += ": " + problem.at("detail").get<std::string>();
                }
            } catch (const json::exception&) {
            }
            return RelayFailure{resp->status == 400 ? 400 : 502, detail};
        }
        const auto loc = resp->headers.find("location");
        if (loc == resp->headers.end()) {
            return RelayFailure{502, "the UPF answered 201 without a Location"};
        }
        // The UPF's Location is relative to its API root ({apiRoot}/nupf-ee/v1/...).
        const std::string url =
            loc->second.rfind("http", 0) == 0 ? loc->second : *base + loc->second;
        d.upf_links.add(sub_id, smf::ee::UpfLinks::Link{session.sm_context_ref, url});
    }
    return std::nullopt;
}

void unsubscribe_upf(EeDeps& d, const std::vector<smf::ee::UpfLinks::Link>& links) {
    for (const auto& link : links) {
        sbi_core::http2::ClientRequest req;
        req.method = "DELETE";
        req.url = link.upf_subscription_url;
        if (const auto token = d.upf_oauth.get_bearer_token(); token.has_value()) {
            req.headers.emplace("authorization", "Bearer " + *token);
        }
        const auto resp = d.client.send(req);
        if (!resp.has_value() || (resp->status != 204 && resp->status != 404)) {
            spdlog::warn("smf: UPF unsubscription {} failed ({})",
                         link.upf_subscription_url,
                         resp.has_value() ? std::to_string(resp->status) : resp.error());
        }
    }
}

// Reports a session event to its subscribers. Ends the subscriptions that have expired or have
// sent their maxReportNbr reports (TS 29.508 4.2.3.1). On the dispatcher.
void report_session_event(EeDeps& d, const char* event, const smf::ee::SessionInfo& session) {
    auto subs = d.event_subs.snapshot();
    std::erase_if(subs, [&](const json& sub) {
        const bool over = smf::ee::expired(sub, std::chrono::system_clock::now());
        if (over) {
            const auto id = sub.value("subId", std::string{});
            d.event_subs.remove(id);
            unsubscribe_upf(d, d.upf_links.take_subscription(id));
        }
        return over;
    });
    for (const auto& n :
         smf::ee::session_event_notifications(subs, event, session, ee_timestamp())) {
        ee_notify(d.client, n);
        if (n.max_reports.has_value() && ++d.session_reports[n.sub_id] >= *n.max_reports) {
            d.event_subs.remove(n.sub_id);
        }
    }
    std::erase_if(d.session_reports,
                  [&](const auto& sent) { return !d.event_subs.get(sent.first).has_value(); });
}

// PDU session establishment (TS 23.502 4.3.2.2.1) done: PDU_SES_EST notifications, and the UPF
// subscriptions of every UPF_EVENT subscription that targets this session. On the dispatcher.
void on_session_established(EeDeps& d, smf::ee::SessionInfo session) {
    const bool queued = d.dispatcher.post([&d, session = std::move(session)] {
        report_session_event(d, smf::ee::kPduSesEst, session);
        const auto subs = d.event_subs.snapshot();
        for (const auto& sub : subs) {
            if (smf::ee::has_upf_event(sub) && smf::ee::targets(sub, session)) {
                if (const auto failure =
                        relay_upf_event(d, sub.value("subId", std::string{}), sub, session)) {
                    spdlog::warn("smf: UPF_EVENT relay for {} failed: {}",
                                 session.sm_context_ref,
                                 failure->detail);
                }
            }
        }
    });
    if (!queued) {
        spdlog::warn("smf: event exposure queue full, PDU_SES_EST work dropped");
    }
}

// ADR-0939: SMCC_EXP, what the UE asked for and, under congestion control, what it was told.
void on_session_asked_for(EeDeps& d,
                          smf::ee::SessionInfo session,
                          const std::optional<smf::congestion::Refusal>& refusal) {
    // The YAML leaves smNasType open; these are the names of the messages in TS 24.501.
    const auto now = ee_timestamp();
    session.more["smNasFromUe"] = {{"smNasType", "PDU SESSION ESTABLISHMENT REQUEST"},
                                   {"timeStamp", now}};
    if (refusal) {
        session.more["smNasFromSmf"] = {{"smNasType", "PDU SESSION ESTABLISHMENT REJECT"},
                                        {"timeStamp", now},
                                        {"backoffTimer", refusal->back_off.time.count()},
                                        {"appliedSmccType", refusal->type()}};
    }
    if (!d.dispatcher.post([&d, session = std::move(session)] {
            report_session_event(d, smf::ee::kSmccExp, session);
        })) {
        spdlog::warn("smf: event exposure queue full, SMCC_EXP work dropped");
    }
}

// PDU session release: PDU_SES_REL notifications, and the session's UPF subscriptions removed.
void on_session_released(EeDeps& d, smf::ee::SessionInfo session) {
    const bool queued = d.dispatcher.post([&d, session = std::move(session)] {
        report_session_event(d, smf::ee::kPduSesRel, session);
        unsubscribe_upf(d, d.upf_links.take_session(session.sm_context_ref));
    });
    if (!queued) {
        spdlog::warn("smf: event exposure queue full, PDU_SES_REL work dropped");
    }
}

sbi_core::http2::Response ee_rejection(const smf::ee::Rejection& r) {
    return sbi_core::http2::problem_response(
        400,
        "Bad Request",
        r.reason,
        "OPTIONAL_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(r.pointer), r.reason)});
}

// Create/replace with UPF_EVENT: relay for every live session the subscription targets. On a
// failure every UPF subscription made for it is withdrawn and the failure is the answer.
std::optional<sbi_core::http2::Response> relay_for_live_sessions(EeDeps& d,
                                                                 smf::SmContextStore& sm_contexts,
                                                                 const std::string& sub_id,
                                                                 const json& sub) {
    if (!smf::ee::has_upf_event(sub)) {
        return std::nullopt;
    }
    for (const auto& [ref, ctx] : sm_contexts.snapshot_with_refs()) {
        const auto session = smf::ee::session_info(ref, ctx);
        if (!smf::ee::targets(sub, session)) {
            continue;
        }
        if (const auto failure = relay_upf_event(d, sub_id, sub, session)) {
            unsubscribe_upf(d, d.upf_links.take_subscription(sub_id));
            if (failure->status == 400) {
                return ee_rejection(smf::ee::Rejection{"/eventSubs", failure->detail});
            }
            return sbi_core::http2::problem_response(
                502, "Bad Gateway", failure->detail, "INBOUND_SERVER_ERROR");
        }
    }
    return std::nullopt;
}

// The CP SEIDs of a session's N4 sessions: one, or two with an uplink classifier (ADR-0878).
std::vector<std::uint64_t> cp_seids_of(const json& stored) {
    std::vector<std::uint64_t> seids;
    const json anchor = stored.value(kAnchorKey, json::object());
    for (const json* n4 : {&stored, &anchor}) {
        if (n4->contains("cpSeid")) {
            seids.push_back(n4->at("cpSeid").get<std::uint64_t>());
        }
    }
    return seids;
}

// ADR-0913: the session's DNS context at the EASDF, and the sites whose DNS answers wait there
// until the way to them is ready.
constexpr const char* kDnsContextKey = "dnsContext";
constexpr const char* kSitesInWorkKey = "edgeSitesInWork";

// ADR-0922: requests to the other SMF of a session, and what this one waits for on its behalf.
class PeerSmfs {
public:
    // The anchor waits for the serving SMF, which waits for the gNB and the UE.
    static constexpr std::chrono::seconds kAnswerWithin{10};
    static constexpr std::chrono::seconds kServingTimeout{15};
    // How often the anchor asks again for a modification that an idle UE did not get.
    static constexpr std::chrono::seconds kAskAgain{30};

    PeerSmfs(sbi_core::roaming::Settings networks,
             sbi_core::roaming::PartnerClient::Service service,
             sbi_core::http2::Client& client)
        : networks_(std::move(networks)),
          partners_(networks_,
                    std::move(service),
                    [&client](const auto& request) { return client.send(request); }),
          client_(client) {}

    // `body` with `n1_info` as the part "n1SmInfo...", which it names, to the peer's resource.
    tl::expected<sbi_core::http2::ClientResponse, std::string>
    send(const json& peer,
         const std::string& operation, // "/modify", "/release", "" or, of an API URI, a path
         const json& body,
         const char* n1_id = "",
         const smf::n16::Bytes& n1_info = {},
         const char* callback = nullptr,
         const std::vector<smf::offload::N4Message>& n4 = {}) {
        sbi_core::http2::ClientRequest request;
        request.method = "POST";
        request.timeout = kServingTimeout;
        if (callback != nullptr) {
            request.headers.emplace(sbi_core::headers::kCallback, callback);
        }
        if (n1_info.empty() && n4.empty()) {
            request.headers.emplace("content-type", "application/json");
            request.body = body.dump();
        } else {
            std::vector<sbi_core::multipart::Part> parts(1);
            if (!n1_info.empty()) {
                sbi_core::multipart::Part n1_part;
                n1_part.content_type = "application/vnd.3gpp.5gnas";
                n1_part.content_id = n1_id;
                n1_part.body.assign(n1_info.begin(), n1_info.end());
                parts.push_back(std::move(n1_part));
            }
            auto with_n4 = body;
            smf::offload::add_to(with_n4, parts, n4);
            parts.front().content_type = "application/json";
            parts.front().body = with_n4.dump();
            const auto encoded = sbi_core::multipart::encode(parts);
            request.headers.emplace("content-type", encoded.content_type_header);
            request.body = encoded.body;
        }
        const auto url = peer.at("uri").get<std::string>() + operation;
        const auto network = peer.value("network", std::string{});
        if (network.empty()) {
            request.url = url;
            return client_.send(request);
        }
        const auto* known = partner(network);
        const auto host = url.find("://");
        if (known == nullptr || host == std::string::npos) {
            return tl::make_unexpected("no partner network " + network + " for " + url);
        }
        const auto path = std::min(url.find('/', host + 3), url.size());
        auto at = *known;
        at.api_root = url.substr(0, path);
        request.url = url.substr(path);
        return partners_.send(at, std::move(request));
    }

    const sbi_core::roaming::Settings& networks() const { return networks_; }
    const sbi_core::roaming::Partner* partner(const std::string& network) const {
        const auto plmn = sbi_core::roaming::plmn_of_network_id(network);
        return plmn.has_value() ? networks_.partner(*plmn) : nullptr;
    }

    // One session after the other, each on the same of a few threads.
    bool post(const std::string& ref, std::function<void()> work) {
        return workers_[std::hash<std::string>{}(ref) % workers_.size()].try_post(std::move(work));
    }

    // ADR-0924: the I-SMF has the PFCP session of its uplink classifier for this one of ours.
    // Not known after a restart, when it is taken as there.
    bool first_rules(std::uint64_t cp_seid) {
        const std::lock_guard lock(offloaded_mutex_);
        return offloaded_new_.contains(cp_seid);
    }
    void expect_first_rules(std::uint64_t cp_seid, bool expect) {
        const std::lock_guard lock(offloaded_mutex_);
        if (expect) {
            offloaded_new_.insert(cp_seid);
        } else {
            offloaded_new_.erase(cp_seid);
        }
    }

    // The PFCP Session Report Request of the I-SMF that came with the end of the session, or what
    // there is without one. It is there while the anchor releases the session.
    std::optional<smf::offload::Bytes> last_report(std::uint64_t cp_seid) {
        const std::lock_guard lock(offloaded_mutex_);
        const auto it = last_reports_.find(cp_seid);
        return it == last_reports_.end() ? std::nullopt : std::optional(it->second);
    }
    void keep_last_report(std::uint64_t cp_seid, std::optional<smf::offload::Bytes> ies) {
        const std::lock_guard lock(offloaded_mutex_);
        if (ies.has_value()) {
            last_reports_[cp_seid] = std::move(*ies);
        } else {
            last_reports_.erase(cp_seid);
        }
    }

    smf::n16::Answers answers{std::max(1U, sbi_core::worker_thread_count() / 2)};
    smf::n16::Sessions sessions;

private:
    static constexpr std::size_t kWaiting = 256; // per thread
    std::mutex offloaded_mutex_;
    std::set<std::uint64_t> offloaded_new_;
    std::map<std::uint64_t, smf::offload::Bytes> last_reports_;
    sbi_core::roaming::Settings networks_;
    sbi_core::roaming::PartnerClient partners_;
    sbi_core::http2::Client& client_;
    std::array<sbi_core::BoundedWorker, 4> workers_{sbi_core::BoundedWorker(kWaiting),
                                                    sbi_core::BoundedWorker(kWaiting),
                                                    sbi_core::BoundedWorker(kWaiting),
                                                    sbi_core::BoundedWorker(kWaiting)};
};

// The JSON part of a message that may be multipart/related, and the N1 part that `ref_key` of it
// refers to. nullopt: not readable.
struct WithN1 {
    json body;
    smf::n16::Bytes n1;
};
std::optional<WithN1>
read_with_n1(const std::string& content_type, const std::string& text, const char* ref_key) {
    WithN1 out;
    std::vector<sbi_core::multipart::Part> parts;
    if (sbi_core::multipart::is_multipart_related(content_type)) {
        auto parsed = sbi_core::multipart::parse(content_type, text);
        if (!parsed.has_value() || parsed->empty()) {
            return std::nullopt;
        }
        parts = std::move(*parsed);
        out.body = json::parse(parts.front().body, nullptr, false);
    } else {
        out.body = json::parse(text, nullptr, false);
    }
    if (!out.body.is_object()) {
        return std::nullopt;
    }
    const auto ref = out.body.find(ref_key);
    if (ref != out.body.end() && ref->is_object()) {
        const auto id = ref->value("contentId", std::string{});
        for (const auto& part : parts) {
            if (part.content_id == id) {
                out.n1.assign(part.body.begin(), part.body.end());
            }
        }
    }
    return out;
}

// The same for a request, whose JSON has to be a T.
template <typename T>
std::optional<std::pair<T, smf::n16::Bytes>> read_request_with_n1(
    const sbi_core::http2::Request& req, const char* ref_key, sbi_core::http2::Response& err) {
    const auto type = req.headers.find("content-type");
    auto read =
        read_with_n1(type == req.headers.end() ? std::string{} : type->second, req.body, ref_key);
    if (!read.has_value()) {
        err = sbi_core::http2::problem_response(400,
                                                "Malformed body",
                                                "neither JSON nor multipart/related with JSON",
                                                "INVALID_MSG_FORMAT");
        return std::nullopt;
    }
    try {
        return std::pair(read->body.get<T>(), std::move(read->n1));
    } catch (const json::exception& e) {
        err = sbi_core::http2::problem_response(
            400, "Missing or invalid mandatory IE", e.what(), sbi_core::http2::dto_error_cause(e));
        return std::nullopt;
    }
}

struct ReleaseDeps {
    smf::SmContextStore& sm_contexts;
    smf::UeIpPool& ue_ip_pool;
    smf::PfcpPeer& pfcp_peer;
    CpSeidSessionStore& cp_seid_sessions;
    sbi_core::http2::Client& pcf_client;
    sbi_core::OAuth2Client& pcf_oauth;
    const std::string& pcf_base_url;
    sbi_core::http2::Client& chf_client;
    sbi_core::OAuth2Client& chf_oauth;
    const std::string& chf_base_url;
    sbi_core::http2::Client& amf_client;
    sbi_core::OAuth2Client& amf_oauth;
    const std::string& amf_base_url;
    sbi_core::http2::Client& notify_client;
    const std::string& smf_instance_id;
    smf::ChargingSessions& charging_sessions;        // ADR-0873
    smf::ChargingUpdateQueue& charging_update_queue; // ADR-0668
    std::unique_ptr<smf::SmfLiPoi>& li_poi;
    opentelemetry::metrics::Counter<std::uint64_t>& n4_session_deletion_counter;
    opentelemetry::metrics::Counter<std::uint64_t>& pcf_sm_policy_delete_counter;
    opentelemetry::metrics::Counter<std::uint64_t>& chf_charging_data_release_counter;
    opentelemetry::metrics::Counter<std::uint64_t>& release_command_counter;
    opentelemetry::metrics::Counter<std::uint64_t>& release_completed_counter;
    EeDeps& ee;                                     // ADR-0662
    smf::dl_paging::SessionRefBySeid& dl_refs;      // ADR-0660
    smf::usage::ReportingMode usage_reporting_mode; // ADR-0803
    smf::no_quota::BlockedFlows& blocked_flows;     // ADR-0830
    int charging_update_retries;                    // ADR-0668, ADR-0837
    smf::SessionSubscriptions& subscriptions;       // ADR-0876
    smf::UpfPool& upf_pool;                         // ADR-0883
    smf::SlicePlaces& slice_places;                 // ADR-0959
    smf::handover::Later* path_changes = nullptr;   // ADR-0883, set after this
    PeerSmfs* peers = nullptr;                      // ADR-0922, set after this
    smf::edge::EdgeDns* edge = nullptr;             // ADR-0913, set after this
    smf::vn::Groups* vn_groups = nullptr;           // ADR-0929, set after this
    bool charging_enabled = true;                   // set after this
    std::string self_base_url;                      // ADR-0924, set after this
    smf::PolicyDuringSetup policy_during_setup;     // ADR-0953
    smf::Turns turns;                               // ADR-0962, by SM context or by session
    opentelemetry::metrics::Counter<std::uint64_t>* policy_updates = nullptr;  // set after this
    opentelemetry::metrics::Counter<std::uint64_t>* policy_enforced = nullptr; // set after this
};

// Set when a release starts: the gNB holds resources for the session (ADR-0872).
constexpr const char* kActiveAtGnbKey = "activeAtGnb";

sbi_core::multipart::Part ngap_part(const char* content_id,
                                    const std::vector<std::uint8_t>& bytes) {
    sbi_core::multipart::Part part;
    part.content_type = "application/vnd.3gpp.ngap";
    part.content_id = content_id;
    part.body.assign(bytes.begin(), bytes.end());
    return part;
}

// ADR-0919: the ChargingDataRef of a visitor's session at the CHF of this network, beside
// "chargingDataRef", the one at the CHF of the home network.
constexpr const char* kVisitedChargingKey = "visitedChargingDataRef";

// TS 32.255 5.2.2.18.4 steps 2ch-a1 to 2ch-c1.
void release_visited_charging(ReleaseDeps& d,
                              const json& stored,
                              const std::vector<FinalUsage>& usages) {
    const auto ref = stored.value(kVisitedChargingKey, std::string{});
    if (ref.empty()) {
        return;
    }
    std::map<std::uint32_t, std::uint8_t> qfi_of_urr;
    try {
        qfi_of_urr[kUrrId] =
            default_qos_flow_from(stored.at("policy").get<sbi_gen::SmPolicyDecision>()).qfi;
        for (const auto& flow :
             smf::pcc::flows_from_json(stored.value("sdfFlows", json::array()))) {
            qfi_of_urr[flow.urr_id] = flow.qos.qfi;
        }
    } catch (const json::exception& e) {
        spdlog::warn("smf: the QoS flows of ChargingDataRef={} are not known: {}", ref, e.what());
    }
    constexpr std::int64_t kSecondInvocation = 2; // Create was the first, and there are no Updates
    if (perform_n40_charging_data_release(
            d.chf_client,
            d.chf_oauth,
            d.chf_base_url,
            d.smf_instance_id,
            stored.at("supi").get<std::string>(),
            ref,
            kSecondInvocation,
            {},
            {},
            smf::pdu_session_charging_information_from(stored),
            smf::roaming::qos_flow_usage(
                usages, qfi_of_urr, sbi_core::format_rfc3339(std::chrono::system_clock::now())))) {
        d.chf_charging_data_release_counter.Add(1);
    }
}

// Step 2 (2a-2b): N4 Session Release; then 2ch-a (TS 32.255 5.2.2.2.4): Charging Data Request
// [Termination] with the UPF's final usage. Both best-effort: a failure is logged and the release
// goes on (no step of 4.3.4.2 waits on them succeeding).
// The released N4 and charging identifiers are erased from `stored`, so a later trigger for the
// same context (e.g. the AMF's ReleaseSMContext while a network-requested release waits for the UE)
// does not release them twice.
void release_user_plane_and_charging(ReleaseDeps& d, const std::string& ref, json& stored) {
    if (stored.contains("upfIp")) {
        stored[kActiveAtGnbKey] = stored.value(smf::dl_paging::kUpCnxStateKey, std::string{}) !=
                                  sbi_gen::UpCnxState::DEACTIVATED;
    }
    std::vector<FinalUsage> final_usages;
    bool every_upf_answered = stored.contains("upSeid");
    // ADR-0878: at an uplink classifier first, then at the anchor UPF.
    const json anchor = stored.value(kAnchorKey, json::object());
    for (const json* n4 : {&std::as_const(stored), &anchor}) {
        if (!n4->contains("upSeid") || !n4->contains("upfIp")) {
            every_upf_answered = every_upf_answered && (n4 == &anchor && anchor.empty());
            continue;
        }
        const auto deleted = perform_n4_session_deletion(
            d.pfcp_peer, n4->at("upfIp").get<std::string>(), n4->at("upSeid").get<std::uint64_t>());
        if (deleted.accepted) {
            d.n4_session_deletion_counter.Add(1);
            final_usages.insert(
                final_usages.end(), deleted.final_usages.begin(), deleted.final_usages.end());
        } else {
            every_upf_answered = false;
            spdlog::warn("smf: N4 Session Release for smContextRef {} failed -- the UPF at {} may "
                         "still hold the session",
                         ref,
                         n4->at("upfIp").get<std::string>());
        }
    }
    for (const auto cp_seid : cp_seids_of(stored)) {
        d.cp_seid_sessions.remove(cp_seid);
        d.blocked_flows.forget_session(cp_seid); // ADR-0830
        d.dl_refs.remove(cp_seid);               // ADR-0660
        if (d.li_poi) {
            d.li_poi->cc_end(cp_seid); // ADR-0464: withdraw the PFCP session from the CC tasks
        }
    }
    if (stored.contains("chargingDataRef") && stored.contains("supi")) {
        const auto charging_data_ref = stored.at("chargingDataRef").get<std::string>();
        // ADR-0668: the Release goes after this session's queued Updates, so it carries the last
        // invocationSequenceNumber and the CHF closes the session after its final usage.
        if (!charging_data_ref.empty() &&
            !d.charging_update_queue.wait_idle(charging_data_ref, std::chrono::seconds(5))) {
            spdlog::warn("smf: Updates for ChargingDataRef={} still queued after 5 s, releasing "
                         "anyway",
                         charging_data_ref);
        }
        if (!every_upf_answered && !charging_data_ref.empty() &&
            d.usage_reporting_mode == smf::usage::ReportingMode::Cumulative) {
            std::size_t taken = 0;
            for (const auto& last : d.charging_sessions.last_usage(charging_data_ref)) {
                const bool has_final =
                    std::any_of(final_usages.begin(), final_usages.end(), [&](const auto& f) {
                        return f.urr_id == last.urr_id;
                    });
                if (!has_final) {
                    final_usages.push_back(last);
                    ++taken;
                }
            }
            spdlog::warn("smf: no final usage from a UPF for ChargingDataRef={}, releasing with "
                         "the last {} figure(s) it reported",
                         charging_data_ref,
                         taken);
        }
        // ADR-0837: cumulative figures of flows that ended earlier. The CHF settles a session on
        // its Release (ADR-0804, release_figure), so a figure only an Update carried is not paid.
        if (const auto it = stored.find("endedFlowUsage"); it != stored.end()) {
            for (const auto& u : *it) {
                FinalUsage ended{u.value("urSeqn", 0U),
                                 u.value("octets", std::uint64_t{0}),
                                 0,
                                 u.at("ratingGroup").get<std::int64_t>()};
                if (u.contains("seconds")) {
                    ended.duration_s = u.at("seconds").get<std::uint32_t>(); // ADR-0806
                }
                final_usages.push_back(ended);
            }
        }
        // ADR-0919: what the QoS flows of a visitor carried in all.
        auto of_qos_flows = final_usages;
        if (d.usage_reporting_mode == smf::usage::ReportingMode::SinceLastReport) {
            const auto before = d.charging_sessions.counted(charging_data_ref);
            of_qos_flows.insert(of_qos_flows.end(), before.begin(), before.end());
        }
        // ADR-0803: since-last-report intervals no CHF request carried yet go in the Release,
        // on the session URR's final usage.
        if (!charging_data_ref.empty() &&
            d.usage_reporting_mode == smf::usage::ReportingMode::SinceLastReport) {
            // ADR-0891: and the reports that waited for a CHF. An SDF flow's goes with its own URR.
            for (const auto& waiting : d.charging_sessions.unfinished(charging_data_ref)) {
                const auto& report = waiting.report;
                const bool of_session = report.urr_id == kUrrId;
                d.charging_sessions.not_charged(charging_data_ref, report, of_session);
                if (of_session) {
                    continue;
                }
                const auto same =
                    std::ranges::find(final_usages, report.urr_id, &FinalUsage::urr_id);
                if (same == final_usages.end()) {
                    final_usages.push_back(report);
                    continue;
                }
                same->total_volume_octets += report.total_volume_octets;
                if (report.duration_s.has_value()) {
                    same->duration_s = same->duration_s.value_or(0) + *report.duration_s;
                }
            }
            // ADR-0806: and the seconds, for a session URR that measures duration.
            const auto [carried, carried_seconds] =
                d.charging_sessions.take_carried(charging_data_ref);
            if (carried > 0 || carried_seconds > 0) {
                auto session_urr =
                    std::find_if(final_usages.begin(), final_usages.end(), [](const FinalUsage& f) {
                        return f.urr_id == kUrrId;
                    });
                if (session_urr == final_usages.end()) {
                    final_usages.push_back(FinalUsage{0, 0, kUrrId});
                    session_urr = std::prev(final_usages.end());
                }
                session_urr->total_volume_octets += carried;
                if (carried_seconds > 0) {
                    session_urr->duration_s = static_cast<std::uint32_t>(std::min<std::uint64_t>(
                        session_urr->duration_s.value_or(0) + carried_seconds, 0xFFFFFFFFULL));
                }
                spdlog::info("smf: {} octets and {} s not yet charged for ChargingDataRef={} added "
                             "to its Release",
                             carried,
                             carried_seconds,
                             charging_data_ref);
            }
        }
        if (!charging_data_ref.empty() &&
            perform_n40_charging_data_release(
                d.chf_client,
                d.chf_oauth,
                d.chf_base_url,
                d.smf_instance_id,
                stored.at("supi").get<std::string>(),
                charging_data_ref,
                d.charging_sessions.next_invocation(charging_data_ref),
                final_usages,
                urr_rating_groups_from(stored),
                smf::pdu_session_charging_information_from(stored))) {
            d.chf_charging_data_release_counter.Add(1);
        }
        release_visited_charging(d, stored, of_qos_flows);
    }
    if (const auto charged = stored.value("chargingDataRef", std::string{}); !charged.empty()) {
        d.charging_sessions.remove(charged);
    }
    for (const char* key : {"upSeid",
                            "upfIp",
                            "cpSeid",
                            kAnchorKey,
                            "chargingDataRef",
                            kVisitedChargingKey,
                            "endedFlowUsage"}) {
        stored.erase(key);
    }
}

// Step 12 (and TS 29.512 4.2.3.3 / 4.2.5): Npcf_SMPolicyControl_Delete. Best-effort.
void delete_sm_policy(ReleaseDeps& d, const json& stored) {
    const auto sm_policy_id = stored.value("smPolicyId", std::string{});
    if (sm_policy_id.empty()) {
        return;
    }
    auto token = d.pcf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("smf: no PCF token for DeleteSMPolicy (smPolicyId={}): {}",
                     sm_policy_id,
                     token.error());
        return;
    }
    sbi_core::http2::ClientRequest r;
    r.method = "POST";
    r.url = d.pcf_base_url + "/npcf-smpolicycontrol/v1/sm-policies/" + sm_policy_id + "/delete";
    r.headers.emplace("content-type", "application/json");
    r.headers.emplace("authorization", "Bearer " + *token);
    r.body = json::object().dump();
    const auto resp = d.pcf_client.send(r);
    if (resp.has_value() && resp->status == 204) {
        d.pcf_sm_policy_delete_counter.Add(1);
    } else {
        spdlog::warn("smf: DeleteSMPolicy failed for smPolicyId={}", sm_policy_id);
    }
}

// The SMF's own context goes, with the LI release record (ADR-0463) and the CC withdrawal
// (ADR-0464).
void remove_sm_context(ReleaseDeps& d, const std::string& ref, const json& stored) {
    const bool first = d.sm_contexts.remove(ref);
    if (d.vn_groups != nullptr) {
        d.vn_groups->remove(ref);
    }
    if (d.edge != nullptr && stored.contains(kDnsContextKey)) { // ADR-0913
        d.edge->remove(stored.at(kDnsContextKey).get<std::string>());
    }
    if (is_passed_on(stored)) { // ADR-0922: everything else is the anchor's
        return;
    }
    if (first && stored.contains("supi")) {
        d.slice_places.give_back(smf::SlicePlaces::place_of(stored)); // ADR-0959
    }
    if (is_anchored(stored)) {
        d.peers->sessions.remove(
            stored.value("supi", std::string{}), stored.value("pduSessionId", 0), ref);
    }
    d.subscriptions.forget(ref);
    // ADR-0662: PDU_SES_REL, and the session's UPF_EVENT subscriptions withdrawn.
    on_session_released(d.ee, smf::ee::session_info(ref, stored));
    // ADR-0525, TS 23.502 4.3.4.2 step 2: the UE's IP address goes back to the DNN's pool.
    if (const auto ip = smf::UeIpPool::parse(stored.value("ueIpv4", std::string{}));
        ip.has_value()) {
        d.ue_ip_pool.release(stored.value("dnn", std::string{}), *ip);
    }
    // ADR-0655: and its IPv6 prefix.
    if (const auto prefix =
            smf::UeIpPool::parse_ipv6_prefix(stored.value("ueIpv6Prefix", std::string{}));
        prefix.has_value()) {
        d.ue_ip_pool.release_ipv6(stored.value("dnn", std::string{}), *prefix);
    }
    if (g_n4u != nullptr && stored.contains(kSmfN4uTeidKey)) {
        g_n4u->stop(stored.at(kSmfN4uTeidKey).get<std::uint32_t>());
    }
    if (d.li_poi && stored.contains("li")) {
        d.li_poi->report_release(smf::li_session_from_context(stored));
    }
}

// Step 11: Nsmf_PDUSession_SMContextStatusNotify (TS 29.502 smContextStatusNotification callback,
// '{smContextStatusUri}', SmContextStatusNotification with statusInfo.resourceStatus RELEASED).
// Notifications carry no OAuth2 token (TS 33.501 13.4.1.0).
// ADR-0922: the anchor tells the serving SMF instead (StatusNotify, 5.2.2.10).
void notify_serving_released(ReleaseDeps& d,
                             const std::string& ref,
                             const json& stored,
                             const std::string& cause = {}) {
    sbi_gen::StatusNotification n{};
    n.statusInfo.resourceStatus.value = sbi_gen::ResourceStatus::RELEASED;
    json body = n;
    if (!cause.empty()) {
        body["statusInfo"]["cause"] = cause;
    }
    const auto resp =
        d.peers->send(stored.at(kPeerSmfKey), "", body, "", {}, "Nsmf_PDUSession_StatusNotify");
    if (!resp.has_value() || resp->status != 204) {
        spdlog::warn("smf: StatusNotify for smContextRef {} to the other SMF failed ({})",
                     ref,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
}

void notify_sm_context_released(ReleaseDeps& d, const std::string& ref, const json& stored) {
    if (is_anchored(stored)) {
        notify_serving_released(d, ref, stored);
        return;
    }
    const auto uri = stored.value("smContextStatusUri", std::string{});
    if (uri.empty()) {
        spdlog::warn("smf: no smContextStatusUri for smContextRef {}; AMF not told of the release",
                     ref);
        return;
    }
    sbi_gen::SmContextStatusNotification_Nsmf_PDUSession n{};
    n.statusInfo.resourceStatus.value = sbi_gen::ResourceStatus::RELEASED;
    sbi_core::http2::ClientRequest r;
    r.method = "POST";
    r.url = uri;
    r.headers.emplace(sbi_core::headers::kCallback, "Nsmf_PDUSession_smContextStatusNotification");
    r.headers.emplace("content-type", "application/json");
    r.body = json(n).dump();
    const auto resp = d.notify_client.send(r);
    if (!resp.has_value() || resp->status != 204) {
        spdlog::warn("smf: SMContextStatusNotify for smContextRef {} to {} failed ({})",
                     ref,
                     uri,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
}

// Steps 11, 12 and the local removal: once the UE's reply is in (or none can come).
void complete_release(ReleaseDeps& d, const std::string& ref, const json& stored) {
    notify_sm_context_released(d, ref, stored);
    delete_sm_policy(d, stored);
    remove_sm_context(d, ref, stored);
    d.release_completed_counter.Add(1);
    spdlog::info(
        "smf: PDU session {} (smContextRef {}) released", stored.value("pduSessionId", 0), ref);
}

// The PDU Session Resource Release Command Transfer (TS 38.413 9.3.4.12), cause "normal release".
std::vector<std::uint8_t> release_command_transfer() {
    PDUSessionResourceReleaseCommandTransfer_t transfer{};
    Cause_t cause{};
    cause.present = Cause_PR_nas;
    cause.choice.nas = CauseNas_normal_release;
    transfer.cause = &cause;
    return ngap_per_encode(&asn_DEF_PDUSessionResourceReleaseCommandTransfer, &transfer);
}

// TS 23.502 4.3.2.2.1 step 11: Namf_Communication_N1N2MessageTransfer with the PDU SESSION
// ESTABLISHMENT ACCEPT and (ADR-0642) the PDU Session Resource Setup Request Transfer, which needs
// the UPF's F-TEID: without one the Accept goes alone. True when the AMF took it.
bool send_accept_via_amf(ReleaseDeps& d,
                         const json& stored,
                         const std::vector<std::uint8_t>& accept) {
    const auto supi = stored.value("supi", std::string{});
    const auto pdu_session_id = stored.value("pduSessionId", 0);
    auto token = d.amf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("smf: could not obtain AMF token, PDU Session Establishment Accept not "
                     "delivered for SUPI {}: {}",
                     supi,
                     token.error());
        return false;
    }
    sbi_gen::N1N2MessageTransferReqData req{};
    sbi_gen::N1MessageContainer n1{};
    n1.n1MessageClass.value = sbi_gen::N1MessageClass::SM;
    sbi_gen::RefToBinaryData n1_ref{};
    n1_ref.contentId = "n1Message";
    n1.n1MessageContent = n1_ref;
    req.n1MessageContainer = n1;
    req.pduSessionId = pdu_session_id;
    const auto n2_bytes = setup_request_transfer_from(stored);
    if (!n2_bytes.empty()) {
        sbi_gen::N2InfoContainer n2{};
        n2.n2InformationClass.value = sbi_gen::N2InformationClass::SM;
        sbi_gen::N2SmInformation sm_info{};
        sm_info.pduSessionId = pdu_session_id;
        sm_info.sNssai = stored.at("sNssai").get<sbi_gen::Snssai>();
        sbi_gen::N2InfoContent content{};
        content.ngapIeType = sbi_gen::NgapIeType_Namf_Communication{};
        content.ngapIeType->value = sbi_gen::NgapIeType_Namf_Communication::PDU_RES_SETUP_REQ;
        content.ngapData.contentId = "n2SmInfo";
        sm_info.n2InfoContent = content;
        n2.smInfo = sm_info;
        req.n2InfoContainer = n2;
    } else {
        spdlog::warn("smf: SUPI {} pduSessionId {} -- no UPF N3 F-TEID on record, "
                     "N1N2MessageTransfer carries the N1 SM container only (no N2 SM information)",
                     supi,
                     pdu_session_id);
    }

    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json(req).dump();
    sbi_core::multipart::Part n1_part;
    n1_part.content_type = "application/vnd.3gpp.5gnas";
    n1_part.content_id = "n1Message";
    n1_part.body.assign(accept.begin(), accept.end());
    std::vector<sbi_core::multipart::Part> parts{json_part, n1_part};
    if (!n2_bytes.empty()) {
        parts.push_back(ngap_part("n2SmInfo", n2_bytes));
    }
    const auto encoded = sbi_core::multipart::encode(parts);

    sbi_core::http2::ClientRequest r;
    r.method = "POST";
    // ADR-0604: the body's SUPI is one path segment, encoded, as in send_release_command_via_amf.
    r.url = amf_of(stored, d.amf_base_url) + "/namf-comm/v1/ue-contexts/" +
            sbi_core::uri::encode_path_segment(supi) + "/n1-n2-messages";
    r.headers.emplace("content-type", encoded.content_type_header);
    r.headers.emplace("authorization", "Bearer " + *token);
    r.body = encoded.body;
    const auto resp = d.amf_client.send(r);
    if (!resp.has_value() || (resp->status != 200 && resp->status != 202)) {
        spdlog::warn("smf: AMF N1N2MessageTransfer call failed for SUPI {} -- PDU Session "
                     "Establishment Accept not delivered to the UE: {}",
                     supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return false;
    }
    spdlog::info("smf: PDU Session Establishment Accept delivered to AMF for SUPI {}, "
                 "pduSessionId {}",
                 supi,
                 pdu_session_id);
    return true;
}

// Step 3b: Namf_Communication_N1N2MessageTransfer with the PDU SESSION RELEASE COMMAND, the N2 SM
// Resource Release request when the user plane was active at the gNB (ADR-0872), and the skip
// indicator unless `page_idle_ue` (TS 24.501 6.3.3.2: not with 5GSM cause #39). True when the AMF
// sent it or pages the UE for it.
bool send_release_command_via_amf(ReleaseDeps& d,
                                  const json& stored,
                                  const std::vector<std::uint8_t>& command,
                                  bool page_idle_ue = false) {
    auto token = d.amf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("smf: no AMF token for N1N2MessageTransfer: {}", token.error());
        return false;
    }
    sbi_gen::N1N2MessageTransferReqData req{};
    sbi_gen::N1MessageContainer n1{};
    n1.n1MessageClass.value = sbi_gen::N1MessageClass::SM;
    sbi_gen::RefToBinaryData ref_part{};
    ref_part.contentId = "n1Message";
    n1.n1MessageContent = ref_part;
    req.n1MessageContainer = n1;
    req.pduSessionId = stored.value("pduSessionId", 0);
    if (!page_idle_ue) {
        req.skipInd = true;
    }
    std::vector<std::uint8_t> transfer;
    if (stored.value(kActiveAtGnbKey, false)) {
        transfer = release_command_transfer();
        sbi_gen::N2SmInformation sm_info{};
        sm_info.pduSessionId = stored.value("pduSessionId", 0);
        sbi_gen::N2InfoContent content{};
        content.ngapIeType = sbi_gen::NgapIeType_Namf_Communication{};
        content.ngapIeType->value = sbi_gen::NgapIeType_Namf_Communication::PDU_RES_REL_CMD;
        content.ngapData.contentId = "n2SmInfo";
        sm_info.n2InfoContent = content;
        sbi_gen::N2InfoContainer n2{};
        n2.n2InformationClass.value = sbi_gen::N2InformationClass::SM;
        n2.smInfo = sm_info;
        req.n2InfoContainer = n2;
    }

    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json(req).dump();
    sbi_core::multipart::Part bin_part;
    bin_part.content_type = "application/vnd.3gpp.5gnas";
    bin_part.content_id = "n1Message";
    bin_part.body.assign(command.begin(), command.end());
    std::vector<sbi_core::multipart::Part> parts{json_part, bin_part};
    if (!transfer.empty()) {
        parts.push_back(ngap_part("n2SmInfo", transfer));
    }
    const auto encoded = sbi_core::multipart::encode(parts);

    sbi_core::http2::ClientRequest r;
    r.method = "POST";
    // ADR-0604 (ADR-0570 class): the stored SUPI came from the CreateSMContext body and the TS29571
    // Supi pattern ends in `|.+`, so it may hold '/', '?', '#' or '%'. One path segment, encoded.
    r.url = amf_of(stored, d.amf_base_url) + "/namf-comm/v1/ue-contexts/" +
            sbi_core::uri::encode_path_segment(stored.value("supi", std::string{})) +
            "/n1-n2-messages";
    r.headers.emplace("content-type", encoded.content_type_header);
    r.headers.emplace("authorization", "Bearer " + *token);
    r.body = encoded.body;
    const auto resp = d.amf_client.send(r);
    if (!resp.has_value() || (resp->status != 200 && resp->status != 202)) {
        return false;
    }
    try {
        const auto rsp = json::parse(resp->body).get<sbi_gen::N1N2MessageTransferRspData>();
        return rsp.cause.value == sbi_gen::N1N2MessageTransferCause::N1_N2_TRANSFER_INITIATED ||
               rsp.cause.value == sbi_gen::N1N2MessageTransferCause::ATTEMPTING_TO_REACH_UE;
    } catch (const json::exception&) {
        return false;
    }
}

// ADR-0924: the end of local offloading at this I-SMF. The PFCP message for the anchor with what
// left here since the last report; none without a rule or an answer of the UPF.
std::vector<smf::offload::N4Message> end_offloading(ReleaseDeps& d, const std::string& ref);

// ADR-0922, TS 29.502 5.2.2.9: the serving SMF ends the session at the anchor, which charges it.
void release_at_anchor(ReleaseDeps& d, const std::string& ref, const json& stored) {
    const auto last =
        stored.contains("upSeid") ? end_offloading(d, ref) : std::vector<smf::offload::N4Message>{};
    const auto resp = d.peers->send(
        stored.at(kPeerSmfKey), "/release", json(sbi_gen::ReleaseData{}), "", {}, nullptr, last);
    if (!resp.has_value() || (resp->status != 204 && resp->status != 200)) {
        spdlog::warn("smf: the anchor SMF did not release the session of smContextRef {} ({})",
                     ref,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
}

// ADR-0962, TS 29.502 5.2.2.2.1 (and TS 24.501 6.4.1.7 c): a new PDU session with the SUPI and the
// PDU session ID of one that is still here takes its place. The old one is released first, with its
// charging, so that it does not hold credit that nobody gives back.
void release_colliding_sessions(ReleaseDeps& d,
                                const sbi_gen::SmContextCreateData_Nsmf_PDUSession& asked) {
    if (asked.requestType.has_value() &&
        asked.requestType->value != sbi_gen::RequestType::INITIAL_REQUEST &&
        asked.requestType->value != sbi_gen::RequestType::INITIAL_EMERGENCY_REQUEST) {
        return;
    }
    for (const auto& ref :
         d.sm_contexts.of_session(*asked.supi, static_cast<int>(*asked.pduSessionId))) {
        const smf::Turns::Turn turn(d.turns, ref);
        auto stored = d.sm_contexts.get(ref);
        if (!stored.has_value() || is_anchored(*stored) ||
            (asked.maRequestInd.has_value() &&
             stored->value("anType", std::string{}) != asked.anType.value)) {
            continue;
        }
        spdlog::warn("smf: SUPI {} sets up PDU session {} anew, releasing the old one ({})",
                     *asked.supi,
                     *asked.pduSessionId,
                     ref);
        if (is_passed_on(*stored)) {
            release_at_anchor(d, ref, *stored);
        }
        release_user_plane_and_charging(d, ref, *stored);
        if (stored->value("smContextStatusUri", std::string{}) != asked.smContextStatusUri) {
            notify_sm_context_released(d, ref, *stored);
        }
        delete_sm_policy(d, *stored);
        remove_sm_context(d, ref, *stored);
    }
}

// 5.2.2.8.3 the other way: the serving SMF is to release the session at the UE and the AN.
void release_at_serving(ReleaseDeps& d,
                        const std::string& ref,
                        const json& stored,
                        std::uint8_t sm_cause,
                        std::optional<std::uint8_t> asked_by_ue) {
    sbi_gen::VsmfUpdateData update{};
    update.requestIndication.value = asked_by_ue.has_value()
                                         ? sbi_gen::RequestIndication::UE_REQ_PDU_SES_REL
                                         : sbi_gen::RequestIndication::NW_REQ_PDU_SES_REL;
    if (asked_by_ue.has_value()) {
        update.pti = *asked_by_ue;
    }
    update.n1smCause = smf::n16::sm_cause_text(sm_cause);
    const auto resp = d.peers->send(
        stored.at(kPeerSmfKey), "/modify", json(update), "", {}, "Nsmf_PDUSession_Update");
    if (!resp.has_value() || (resp->status != 204 && resp->status != 200)) {
        spdlog::warn("smf: the serving SMF did not release smContextRef {} at the UE ({})",
                     ref,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
}

smf::SubscribedSession subscribed_session_from(const json& stored) {
    return {.supi = stored.value("supi", std::string{}),
            .serving_plmn = stored.value("servingNetwork", json()),
            .snssai = stored.value("sNssai", json()),
            .dnn = stored.value("dnn", std::string{})};
}

// The releases that the network starts by itself, TS 23.502 4.3.4.2. A phone that does not answer
// is given up after `kAnswerWithin`. ADR-0872, step 1e: the sessions of a UPF that is gone. Each is
// released with 5GSM cause #39, so the phone sets it up again, on a UPF that is there. What the UPF
// counted since its last report is gone with it. ADR-0876, step 1a: a session whose subscription
// changed.
constexpr std::uint8_t kUserAuthenticationFailed = 29; // 5GSM, "... or authorization failed"

class NetworkReleases {
public:
    explicit NetworkReleases(ReleaseDeps& deps)
        : deps_(deps), worker_([this](const std::stop_token& stop) { run(stop); }) {}

    void add(const std::string& upf_ip) {
        const std::lock_guard lock(mutex_);
        lost_.push_back(upf_ip);
    }

    // `asked_by_ue`: the PTI of the UE's request that a serving SMF passed on (ADR-0922).
    void end(std::string ref,
             std::uint8_t sm_cause,
             std::optional<std::uint8_t> asked_by_ue = std::nullopt,
             smf::Bytes service_level_aa = {}) {
        const std::lock_guard lock(mutex_);
        ending_.push_back({std::move(ref), sm_cause, asked_by_ue, std::move(service_level_aa)});
    }

    // ADR-0873: a session that a restart found half set up or half released.
    void finish(std::string ref) {
        const std::lock_guard lock(mutex_);
        half_done_.push_back(std::move(ref));
    }

private:
    static constexpr std::chrono::seconds kAnswerWithin{40};
    static constexpr std::size_t kThreads = 8;
    struct Ending {
        std::string ref;
        std::uint8_t sm_cause = 0; // 5GSM
        std::optional<std::uint8_t> asked_by_ue;
        smf::Bytes service_level_aa; // for the UE, empty: none
    };

    void run(const std::stop_token& stop) {
        std::deque<std::pair<std::string, std::chrono::steady_clock::time_point>> waiting;
        while (!stop.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            std::vector<std::string> lost;
            std::vector<std::string> half_done;
            std::vector<Ending> ending;
            {
                const std::lock_guard lock(mutex_);
                lost.swap(lost_);
                half_done.swap(half_done_);
                ending.swap(ending_);
            }
            for (auto& ref : release_each(ending, /*lost_upf=*/"", stop)) {
                waiting.emplace_back(std::move(ref),
                                     std::chrono::steady_clock::now() + kAnswerWithin);
            }
            for (auto& ref : half_done) {
                auto stored = deps_.sm_contexts.get(ref);
                if (!stored.has_value()) {
                    continue;
                }
                if (stored->value("releasePending", false)) {
                    waiting.emplace_back(std::move(ref),
                                         std::chrono::steady_clock::now() + kAnswerWithin);
                    continue;
                }
                spdlog::warn("smf: smContextRef {} was not set up completely, it is removed", ref);
                release_user_plane_and_charging(deps_, ref, *stored);
                complete_release(deps_, ref, *stored);
            }
            for (const auto& upf_ip : lost) {
                for (auto& ref : release_all(upf_ip, stop)) {
                    waiting.emplace_back(std::move(ref),
                                         std::chrono::steady_clock::now() + kAnswerWithin);
                }
            }
            while (!waiting.empty() && waiting.front().second <= std::chrono::steady_clock::now()) {
                const auto stored = deps_.sm_contexts.get(waiting.front().first);
                if (stored.has_value() && stored->value("releasePending", false)) {
                    complete_release(deps_, waiting.front().first, *stored);
                }
                waiting.pop_front();
            }
        }
    }

    std::vector<std::string> release_all(const std::string& upf_ip, const std::stop_token& stop) {
        constexpr std::uint8_t kSmCauseReactivationRequested = 39;
        std::vector<Ending> refs;
        for (const auto& [ref, stored] : deps_.sm_contexts.snapshot_with_refs()) {
            const json anchor = stored.value(kAnchorKey, json::object());
            if ((stored.value("upfIp", std::string{}) == upf_ip ||
                 anchor.value("upfIp", std::string{}) == upf_ip) &&
                !stored.value("releasePending", false)) {
                refs.push_back({ref, kSmCauseReactivationRequested, std::nullopt, {}});
            }
        }
        spdlog::warn("smf: releasing {} PDU session(s) of the lost UPF at {}", refs.size(), upf_ip);
        return release_each(refs, upf_ip, stop);
    }

    // The sessions whose phone was sent the command.
    std::vector<std::string> release_each(const std::vector<Ending>& refs,
                                          const std::string& lost_upf, // empty: none
                                          const std::stop_token& stop) {
        std::atomic<std::size_t> next{0};
        std::mutex told_mutex;
        std::vector<std::string> told;
        {
            std::vector<std::jthread> threads;
            for (std::size_t t = 0; t < std::min(kThreads, refs.size()); ++t) {
                threads.emplace_back([&] {
                    for (auto i = next++; i < refs.size() && !stop.stop_requested(); i = next++) {
                        try {
                            if (release_one(refs[i], lost_upf)) {
                                const std::lock_guard lock(told_mutex);
                                told.push_back(refs[i].ref);
                            }
                        } catch (const std::exception& e) {
                            spdlog::error("smf: release of smContextRef {} failed: {}",
                                          refs[i].ref,
                                          e.what());
                        }
                    }
                });
            }
        }
        return told;
    }

    bool release_one(const Ending& ending, const std::string& lost_upf) {
        const auto& ref = ending.ref;
        auto stored = deps_.sm_contexts.get(ref);
        if (!stored.has_value() || stored->value("releasePending", false)) {
            return false;
        }
        // Nobody to delete the N4 session at.
        if (!lost_upf.empty() && stored->value("upfIp", std::string{}) == lost_upf) {
            stored->erase("upSeid");
        }
        if (const auto anchor = stored->find(kAnchorKey);
            anchor != stored->end() && anchor->value("upfIp", std::string{}) == lost_upf) {
            anchor->erase("upSeid");
        }
        if (is_passed_on(*stored)) {
            release_at_anchor(deps_, ref, *stored);
        }
        release_user_plane_and_charging(deps_, ref, *stored);
        auto command = smf::nas5gsm::encode_release_command(
            static_cast<std::uint8_t>(stored->value("pduSessionId", 0)), 0, ending.sm_cause);
        if (!ending.service_level_aa.empty()) { // TS 24.501 6.3.3.2
            smf::append_service_level_aa(command, ending.service_level_aa);
        }
        // Before the command goes out: the phone's answer may come at once.
        (*stored)["releasePending"] = true;
        deps_.sm_contexts.update(ref, *stored);
        if (is_anchored(*stored)) { // its answer: the UE has replied, or will not in time
            release_at_serving(deps_, ref, *stored, ending.sm_cause, ending.asked_by_ue);
            if (deps_.sm_contexts.get(ref).has_value()) { // not released from there meanwhile
                complete_release(deps_, ref, *stored);
            }
            return false;
        }
        if (send_release_command_via_amf(deps_, *stored, command, /*page_idle_ue=*/true)) {
            deps_.release_command_counter.Add(1);
            return true;
        }
        complete_release(deps_, ref, *stored);
        return false;
    }

    ReleaseDeps& deps_;
    std::mutex mutex_;
    std::vector<std::string> lost_;
    std::vector<std::string> half_done_;
    std::vector<Ending> ending_;
    std::jthread worker_; // last: ends before what it uses
};

// ADR-0745 phase 2: the network-requested PDU session modification that adds a PCC rule's SDF
// flow (TS 23.502 4.3.3.2, trigger 1b). The procedure's state lives in the SM context:
// "pendingSdfFlows" from step 3b until step 7, then the flows the AN accepted join "sdfFlows".
// ADR-0837: a flow whose PCC rule is removed leaves both at once. It is in "unsyncedReleases" while
// the AMF has not taken the command that tells the UE and the AN (TS 23.502 4.3.3.2 step 1d:
// "deleted in the 5GC but not synchronized with the UE yet"); the next modification carries it. The
// message encoders and the planner are in pdu_session_modification.{hpp,cpp}.

// Step 3b: Namf_Communication_N1N2MessageTransfer with the PDU SESSION MODIFICATION COMMAND (N1)
// and the PDU Session Resource Modify Request Transfer (N2, ngapIeType PDU_RES_MOD_REQ). True when
// the AMF answered N1_N2_TRANSFER_INITIATED.
bool send_modification_via_amf(ReleaseDeps& d,
                               const json& stored,
                               const smf::modification::Plan& plan) {
    auto token = d.amf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("smf: no AMF token for the modification N1N2MessageTransfer: {}",
                     token.error());
        return false;
    }
    const auto pdu_session_id = stored.value("pduSessionId", 0);
    sbi_gen::N1N2MessageTransferReqData req{};
    sbi_gen::N1MessageContainer n1{};
    n1.n1MessageClass.value = sbi_gen::N1MessageClass::SM;
    sbi_gen::RefToBinaryData n1_ref{};
    n1_ref.contentId = "n1Message";
    n1.n1MessageContent = n1_ref;
    req.n1MessageContainer = n1;
    req.pduSessionId = pdu_session_id;
    sbi_gen::N2InfoContainer n2_container{};
    n2_container.n2InformationClass.value = sbi_gen::N2InformationClass::SM;
    sbi_gen::N2SmInformation sm_info{};
    sm_info.pduSessionId = pdu_session_id;
    if (const auto it = stored.find("sNssai"); it != stored.end() && it->is_object()) {
        sm_info.sNssai = it->get<sbi_gen::Snssai>();
    }
    sbi_gen::N2InfoContent n2_content{};
    n2_content.ngapIeType = sbi_gen::NgapIeType_Namf_Communication{};
    n2_content.ngapIeType->value = sbi_gen::NgapIeType_Namf_Communication::PDU_RES_MOD_REQ;
    n2_content.ngapData.contentId = "n2SmInfo";
    sm_info.n2InfoContent = n2_content;
    n2_container.smInfo = sm_info;
    if (!plan.n2_transfer.empty()) { // ADR-0922: another anchor SMF may change the UE's rules only
        req.n2InfoContainer = n2_container;
    }

    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json(req).dump();
    sbi_core::multipart::Part n1_part;
    n1_part.content_type = "application/vnd.3gpp.5gnas";
    n1_part.content_id = "n1Message";
    n1_part.body.assign(plan.n1_command.begin(), plan.n1_command.end());
    std::vector<sbi_core::multipart::Part> parts{json_part, n1_part};
    if (!plan.n2_transfer.empty()) {
        parts.push_back(ngap_part("n2SmInfo", plan.n2_transfer));
    }
    const auto encoded = sbi_core::multipart::encode(parts);

    sbi_core::http2::ClientRequest r;
    r.method = "POST";
    r.url = amf_of(stored, d.amf_base_url) + "/namf-comm/v1/ue-contexts/" +
            sbi_core::uri::encode_path_segment(stored.value("supi", std::string{})) +
            "/n1-n2-messages";
    r.headers.emplace("content-type", encoded.content_type_header);
    r.headers.emplace("authorization", "Bearer " + *token);
    r.body = encoded.body;
    const auto resp = d.amf_client.send(r);
    if (!resp.has_value() || resp->status != 200) {
        return false;
    }
    try {
        const auto rsp = json::parse(resp->body).get<sbi_gen::N1N2MessageTransferRspData>();
        return rsp.cause.value == sbi_gen::N1N2MessageTransferCause::N1_N2_TRANSFER_INITIATED;
    } catch (const json::exception&) {
        return false;
    }
}

// A 5GSM message with nothing for the AN. False when the UE is not connected.
bool send_to_ue(ReleaseDeps& d, const json& stored, const std::vector<std::uint8_t>& message) {
    smf::modification::Plan plan;
    plan.n1_command = message;
    return send_modification_via_amf(d, stored, plan);
}

std::vector<smf::pcc::SdfFlow> stored_flows(const json& ctx, const char* key) {
    const auto it = ctx.find(key);
    return it == ctx.end() ? std::vector<smf::pcc::SdfFlow>{} : smf::pcc::flows_from_json(*it);
}

// ADR-0837, TS 32.255 V19.7.0 5.2.2.2.3 ("termination of service data flow"): what the UPF counted
// for flows that ended goes to the CHF in an Update on the session's charging queue, each flow's
// usage on its own rating group. Cumulative mode also keeps the figure in `stored` for the Release.
void charge_ended_flows(ReleaseDeps& d,
                        const std::string& ref,
                        json& stored,
                        const std::vector<smf::pcc::SdfFlow>& ended,
                        const std::vector<smf::pcc::SdfFlow>& remaining,
                        const std::vector<FinalUsage>& usages) {
    const auto charging_data_ref = stored.value("chargingDataRef", std::string{});
    const auto supi = stored.value("supi", std::string{});
    if (charging_data_ref.empty() || supi.empty()) {
        return;
    }
    const bool cumulative = d.usage_reporting_mode == smf::usage::ReportingMode::Cumulative;
    for (const auto& usage : usages) {
        const auto flow = std::find_if(ended.begin(), ended.end(), [&usage](const auto& f) {
            return f.urr_id == usage.urr_id && f.rating_group.has_value();
        });
        if (flow == ended.end()) {
            continue;
        }
        const std::int64_t rating_group = *flow->rating_group;
        const bool last_flow =
            std::none_of(remaining.begin(), remaining.end(), [rating_group](const auto& f) {
                return f.rating_group == rating_group;
            });
        if (cumulative) {
            json figure{{"ratingGroup", rating_group},
                        {"urSeqn", usage.ur_seqn},
                        {"octets", usage.total_volume_octets}};
            if (usage.duration_s.has_value()) {
                figure["seconds"] = *usage.duration_s; // ADR-0806
            }
            stored["endedFlowUsage"].push_back(figure);
            d.charging_sessions.urr_ended(charging_data_ref, usage.urr_id);
        } else {
            d.charging_sessions.flow_ended(charging_data_ref, usage); // ADR-0919
        }
        spdlog::info("smf: the flow of PCC rule {} on smContextRef {} ended with {} octets on "
                     "rating group {}",
                     flow->pcc_rule_id,
                     ref,
                     usage.total_volume_octets,
                     rating_group);
        const bool queued = d.charging_update_queue.enqueue(
            charging_data_ref,
            [&d,
             charging_data_ref,
             supi,
             usage,
             rating_group,
             last_flow,
             cumulative,
             pdu_charging = smf::pdu_session_charging_information_from(stored)]() {
                const auto invocation_seq = d.charging_sessions.next_invocation(charging_data_ref);
                for (int attempt = 0; attempt <= d.charging_update_retries; ++attempt) {
                    if (attempt > 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(500) *
                                                    (1 << (attempt - 1)));
                    }
                    if (perform_n40_charging_data_update(d.chf_client,
                                                         d.chf_oauth,
                                                         d.chf_base_url,
                                                         d.smf_instance_id,
                                                         supi,
                                                         charging_data_ref,
                                                         invocation_seq,
                                                         rating_group,
                                                         usage.ur_seqn,
                                                         usage.total_volume_octets,
                                                         pdu_charging,
                                                         /*retransmission=*/attempt > 0,
                                                         last_flow,
                                                         usage.duration_s)
                            .has_value()) {
                        return;
                    }
                }
                spdlog::error("smf: the CHF did not take the last usage of rating group {} for "
                              "ChargingDataRef={}; the session's Release carries it",
                              rating_group,
                              charging_data_ref);
                if (!cumulative) {
                    d.charging_sessions.carry(charging_data_ref, usage.total_volume_octets);
                }
            });
        if (!queued) {
            spdlog::error("smf: charging update queue full, the last usage of rating group {} for "
                          "ChargingDataRef={} goes with the session's Release",
                          rating_group,
                          charging_data_ref);
            if (!cumulative) {
                d.charging_sessions.carry(charging_data_ref, usage.total_volume_octets);
            }
        }
    }
}

struct RemovedFlows {
    std::vector<smf::pcc::SdfFlow> to_tell; // the UE and the AN; with what an earlier attempt left
    std::vector<smf::pcc::SdfFlow> at_upf;
    std::map<std::int64_t, std::uint64_t> granted;
};

// ADR-0837: takes the flows of `removed` PCC rules out of `stored`. end_sdf_flows() has to follow.
RemovedFlows take_sdf_flows(json& stored, const std::set<std::string>& removed) {
    auto unsynced = stored_flows(stored, "unsyncedReleases");
    const auto take = [&](const char* key) {
        std::vector<smf::pcc::SdfFlow> gone;
        std::vector<smf::pcc::SdfFlow> kept;
        for (auto& flow : stored_flows(stored, key)) {
            (removed.contains(flow.pcc_rule_id) ? gone : kept).push_back(std::move(flow));
        }
        if (!gone.empty()) {
            stored[key] = smf::pcc::to_json(kept);
            unsynced.insert(unsynced.end(), gone.begin(), gone.end());
        }
        return gone;
    };
    // Taken back before the AN answered: nothing is on the UPF yet, and finish_pcc_modification no
    // longer finds it when the AN does answer.
    take("pendingSdfFlows");
    auto granted = granted_by_rg_from(stored);
    auto ended = take("sdfFlows");
    return {
        .to_tell = std::move(unsynced), .at_upf = std::move(ended), .granted = std::move(granted)};
}

// Their rules off the UPF, and their last usage to the CHF. `added` take their place: their rating
// groups go on.
void end_sdf_flows(ReleaseDeps& d,
                   const std::string& ref,
                   json& stored,
                   const RemovedFlows& gone,
                   const std::vector<smf::pcc::SdfFlow>& added) {
    const auto& ended = gone.at_upf;
    if (ended.empty()) {
        return;
    }
    std::vector<FinalUsage> usages;
    bool removed_all = true;
    const auto remove_at =
        [&](const json& n4, const std::vector<smf::pcc::SdfFlow>& flows, bool downlink_installed) {
            std::vector<FinalUsage> last;
            if (!flows.empty()) {
                removed_all = send_n4_modification(d.pfcp_peer,
                                                   n4,
                                                   smf::modification::n4_removal_ies(
                                                       flows, downlink_installed, gone.granted),
                                                   "Session Modification (ended SDF QoS flows)",
                                                   &last) &&
                              removed_all;
            }
            usages.insert(usages.end(), last.begin(), last.end());
        };
    const bool downlink_installed = stored.value("sdfDownlinkInstalled", false);
    if (const auto anchor = stored.find(kAnchorKey); anchor != stored.end()) { // ADR-0878
        remove_at(*anchor, smf::pcc::flows_at(ended, /*local=*/false), true);
        remove_at(stored, smf::pcc::flows_at(ended, /*local=*/true), downlink_installed);
    } else {
        remove_at(stored, ended, downlink_installed);
    }
    if (!removed_all) {
        spdlog::warn("smf: the UPF did not accept the removal of {} ended flow(s) of smContextRef "
                     "{} -- it may still hold their rules",
                     ended.size(),
                     ref);
    }
    for (const auto cp_seid : cp_seids_of(stored)) {
        for (const auto& flow : ended) {
            d.cp_seid_sessions.remove_flow_urr(cp_seid, flow.urr_id);
            d.blocked_flows.unblock(cp_seid, flow.urr_id);
        }
    }
    auto remaining = stored_flows(stored, "sdfFlows");
    remaining.insert(remaining.end(), added.begin(), added.end());
    charge_ended_flows(d, ref, stored, ended, remaining, usages);
}

// ADR-0879: the flows of the session for which `candidates` has other bit rates and nothing else
// new. Those at a UPF get an Update QER there; `stored` and the SM context get the new rates.
// Returns them; a flow whose UPF refuses keeps its old rates and is not among them.
std::vector<smf::pcc::SdfFlow> apply_new_rates(ReleaseDeps& d,
                                               const std::string& ref,
                                               json& stored,
                                               const std::vector<smf::pcc::SdfFlow>& candidates) {
    std::vector<smf::pcc::SdfFlow> done;
    for (const char* key : {"sdfFlows", "pendingSdfFlows"}) {
        const bool at_upf = std::string_view(key) == "sdfFlows";
        auto flows = stored_flows(stored, key);
        bool any = false;
        for (auto& flow : flows) {
            const auto candidate =
                std::find_if(candidates.begin(), candidates.end(), [&](const auto& c) {
                    return c.pcc_rule_id == flow.pcc_rule_id &&
                           smf::pcc::only_rates_differ(flow, c);
                });
            if (candidate == candidates.end()) {
                continue;
            }
            const auto changed = smf::pcc::with_rates_of(flow, *candidate);
            // ADR-0878: a flow is at the uplink classifier or at the anchor UPF.
            const json& n4 =
                stored.contains(kAnchorKey) && !flow.local ? stored.at(kAnchorKey) : stored;
            if (at_upf && !send_n4_modification(d.pfcp_peer,
                                                n4,
                                                smf::pcc::rate_update_ies({changed}),
                                                "Session Modification (a flow's bit rates)")) {
                spdlog::warn("smf: the UPF did not take the new bit rates of PCC rule {} of "
                             "smContextRef {} -- it keeps the old ones",
                             flow.pcc_rule_id,
                             ref);
                continue;
            }
            spdlog::info("smf: new bit rates for PCC rule {} (QFI {}) of smContextRef {}: maximum "
                         "ul={} dl={} bit/s",
                         flow.pcc_rule_id,
                         flow.qos.qfi,
                         ref,
                         changed.mbr_ul_bps.value_or(0),
                         changed.mbr_dl_bps.value_or(0));
            flow = changed;
            done.push_back(changed);
            any = true;
        }
        if (any) {
            stored[key] = smf::pcc::to_json(flows);
        }
    }
    if (!done.empty()) {
        d.sm_contexts.update(ref, stored);
    }
    return done;
}

// ADR-0883: the user plane path of a running session (TS 23.502 4.3.5.4 and 4.3.5.5, started by an
// AF's traffic influence, 4.3.6.2). In the SM context: "pathChange" while the gNB's answer to the
// new uplink tunnel is awaited, "waitingDecision" for PCC rules that have to wait until the UE is
// connected or the change before them is done, "trafficEndpoint" when a flow can join the
// classifier later.
constexpr const char* kPathChangeKey = "pathChange";
constexpr const char* kWaitingDecisionKey = "waitingDecision";
constexpr const char* kTrafficEndpointKey = "trafficEndpoint";
constexpr const char* kTaiKey = "tai";
constexpr std::chrono::seconds kPathChangeTimeout{10};
constexpr std::array kN4Keys{"upSeid",
                             "cpSeid",
                             "upfIp",
                             "upfId",
                             "ulTeid",
                             "ulIpv4",
                             kUpfN4uTeidKey,
                             kUpfN4uIpv4Key,
                             kTrafficEndpointKey};

std::optional<smf::ulcl::Tunnel> uplink_tunnel_from(const json& n4) {
    const auto ipv4 = n4.value("ulIpv4", std::vector<std::uint8_t>{});
    if (!n4.contains("ulTeid") || ipv4.size() != 4) {
        return std::nullopt;
    }
    smf::ulcl::Tunnel out{n4.at("ulTeid").get<std::uint32_t>(), {}};
    std::copy(ipv4.begin(), ipv4.end(), out.ipv4.begin());
    return out;
}

// The gNB has the session, the UE is connected, and no handover or other change is going on.
bool path_can_change(const json& stored) {
    const auto handover = stored.value(smf::handover::kStateKey, std::string{});
    // ADR-0922: with an I-SMF the UPFs of the anchor stay as they were at the start.
    return !is_anchored(stored) && !stored.contains(kPathChangeKey) &&
           stored.contains(kGnbTunnelKey) &&
           stored.value(smf::handover::kDownlinkInstalledKey, false) &&
           stored.value(smf::dl_paging::kUpCnxStateKey,
                        std::string(sbi_gen::UpCnxState::ACTIVATED)) ==
               sbi_gen::UpCnxState::ACTIVATED &&
           handover != sbi_gen::HoState::PREPARING && handover != sbi_gen::HoState::PREPARED &&
           uplink_tunnel_from(stored).has_value();
}

// `newer` over `older`, rule by rule: what an update does not name is unchanged (TS 29.512
// 4.2.6.1).
json merged_rules(json older, const json& newer) {
    for (const char* key : {"pccRules", "qosDecs", "chgDecs", "traffContDecs"}) {
        const auto it = newer.find(key);
        if (it == newer.end() || !it->is_object()) {
            continue;
        }
        for (const auto& [id, value] : it->items()) {
            older[key][id] = value;
        }
    }
    return older;
}

void li_begin(ReleaseDeps& d, const json& stored, std::uint64_t cp_seid) {
    if (d.li_poi && d.li_poi->cc_enabled() && stored.contains("li")) {
        auto li = smf::li_session_from_context(stored);
        li.cp_seid = cp_seid;
        li.cp_address = smf_node_address();
        d.li_poi->cc_begin(li);
    }
}

// TS 32.255 5.2.1.2: units for the rating groups of these new flows. ADR-0891: also when there is a
// grant already, which is for the URRs that count against it now; the flows of one rating group
// share the new one. In the session's charging queue, so that the CHF gets the requests in order.
void request_units(ReleaseDeps& d,
                   const std::string& ref,
                   json& stored,
                   const std::vector<smf::pcc::SdfFlow>& flows) {
    const auto charging_data_ref = stored.value("chargingDataRef", std::string{});
    const auto supi = stored.value("supi", std::string{});
    std::map<std::int64_t, std::uint32_t> urrs;
    for (const auto& flow : flows) {
        if (!charging_data_ref.empty() && flow.online && flow.rating_group.has_value()) {
            ++urrs[*flow.rating_group];
        }
    }
    const auto not_installed_yet = stored_flows(stored, "pendingSdfFlows");
    for (const auto& [rating_group, count] : urrs) {
        const auto answer =
            std::make_shared<std::promise<std::optional<ChargingDataUpdateResult>>>();
        auto result = answer->get_future();
        const bool queued = d.charging_update_queue.enqueue(
            charging_data_ref,
            [&d,
             answer,
             supi,
             charging_data_ref,
             rating_group,
             charging = smf::pdu_session_charging_information_from(stored)] {
                answer->set_value(perform_n40_charging_data_update(
                    d.chf_client,
                    d.chf_oauth,
                    d.chf_base_url,
                    d.smf_instance_id,
                    supi,
                    charging_data_ref,
                    d.charging_sessions.next_invocation(charging_data_ref),
                    rating_group,
                    /*local_sequence_number=*/0,
                    /*used_total_volume_octets=*/std::nullopt,
                    charging));
            });
        const bool answered =
            queued && result.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        const auto units = answered ? result.get() : std::nullopt;
        const auto key = std::to_string(rating_group);
        const bool shares = std::ranges::any_of(not_installed_yet, [&](const auto& flow) {
            return flow.online && flow.rating_group == rating_group;
        });
        const auto store = [&](const char* grants, const auto& granted) {
            using Octets = std::decay_t<decltype(*granted)>;
            const auto held = stored.find(grants);
            const bool had = held != stored.end() && held->contains(key);
            if (!granted.has_value()) {
                if (had) {
                    held->erase(key);
                }
                return had;
            }
            auto share = static_cast<Octets>(*granted / count);
            if (had && shares) { // for flows that wait for the gNB, too
                share = std::min(share, held->at(key).template get<Octets>());
            }
            stored[grants][key] = share;
            return had;
        };
        const auto octets = units.has_value() ? units->granted_total_volume_octets : std::nullopt;
        const auto seconds = units.has_value() ? units->granted_time_s : std::nullopt;
        const bool had_volume = store("grantedByRg", octets);
        const bool had_time = store("grantedTimeByRg", seconds);
        if (!octets.has_value() && !seconds.has_value()) {
            if (had_volume || had_time) {
                // The other flows of the rating group have their URRs. The new ones get one
                // without quota: its first packet makes the UPF report, and the SMF ask again.
                stored["grantedByRg"][key] = 0;
            }
            spdlog::warn("smf: no units from the CHF for rating group {} of smContextRef {}: the "
                         "packets of its {} new flow(s) are dropped",
                         rating_group,
                         ref,
                         count);
        }
    }
}

// The N4 session with the gNB's tunnel is another one now: its reports of downlink data and the
// Router Advertisements to the UE.
void n3_moved(ReleaseDeps& d, const std::string& ref, const json& stored) {
    d.dl_refs.put(stored.at("cpSeid").get<std::uint64_t>(), ref);
    if (g_n4u != nullptr) {
        if (const auto session = n4u_session_from(stored); session.has_value()) {
            g_n4u->start(stored.at(kSmfN4uTeidKey).get<std::uint32_t>(), *session);
        }
    }
}

// 4.3.5.4 steps 2 to 5: an uplink classifier at `upf` for `flows`, with the way to the gNB, and
// the anchor's downlink through it. The gNB's uplink still goes to the anchor, so nothing is lost
// before it knows the new tunnel. False: everything is as it was.
bool insert_classifier(ReleaseDeps& d,
                       const std::string& ref,
                       json& stored,
                       const smf::UpfPool::Upf& upf,
                       const std::vector<smf::pcc::SdfFlow>& flows) {
    const auto anchor = uplink_tunnel_from(stored);
    const auto gnb = smf::handover::tunnel_from(stored, kGnbTunnelKey);
    if (!anchor.has_value() || !gnb.has_value()) {
        return false;
    }
    smf::ulcl::Session session{.anchor = *anchor, .ue = ue_addresses_from(stored)};
    if (g_n4u != nullptr && stored.contains(kSmfN4uTeidKey)) {
        session.smf = g_n4u->tunnel(stored.at(kSmfN4uTeidKey).get<std::uint32_t>());
    }
    const json qos = stored.value("qosFlow", json::object());
    session.qfi = qos.value("qfi", std::uint8_t{1});
    if (const auto it = stored.find("enforcedAmbrKbps"); it != stored.end()) {
        session.ambr =
            pfcp_core::Mbr{it->value("ul", std::uint64_t{0}), it->value("dl", std::uint64_t{0})};
    } else if (qos.contains("ambrUlBps") && qos.contains("ambrDlBps")) {
        session.ambr = pfcp_core::Mbr{qos.at("ambrUlBps").get<std::uint64_t>() / 1000,
                                      qos.at("ambrDlBps").get<std::uint64_t>() / 1000};
    }
    session.flows = flows;
    session.granted_octets = granted_by_rg_from(stored);
    session.time_grants = time_grants_from(stored);
    session.traffic_endpoint = upf.traffic_endpoints;

    std::optional<std::uint64_t> intercepted;
    const auto made =
        send_n4_session_establishment(d.pfcp_peer,
                                      upf.ipv4,
                                      static_cast<std::uint8_t>(stored.value("pduSessionId", 0)),
                                      smf::ulcl::establishment_rules(session),
                                      session.ue,
                                      [&](std::uint64_t cp_seid) {
                                          intercepted = cp_seid;
                                          li_begin(d, stored, cp_seid);
                                      });
    std::optional<std::string> error;
    std::optional<smf::ulcl::Tunnel> n4u;
    if (!made.has_value()) {
        error = "the UPF did not take the session";
    } else if (const auto n9 = made->tunnels.find(smf::ulcl::kFromAnchorPdrId);
               n9 == made->tunnels.end() || !made->ul_teid.has_value() ||
               !made->ul_ipv4.has_value()) {
        error = "the UPF gave no F-TEID for N3 or N9";
    } else {
        std::vector<std::uint8_t> flow_ies;
        smf::pcc::append_downlink_ies(
            flow_ies, flows, session.ue, session.granted_octets, session.time_grants);
        error = install_downlink_far(d.pfcp_peer,
                                     made->up_seid,
                                     upf.ipv4,
                                     gnb->teid,
                                     gnb->ipv4,
                                     "uplink classifier",
                                     session.ue,
                                     session.qfi,
                                     /*session_qer_installed=*/true,
                                     /*urr_id=*/std::nullopt, // the anchor UPF has it
                                     flow_ies,
                                     session.smf.has_value() ? &n4u : nullptr);
        if (!error.has_value() &&
            !send_n4_modification(d.pfcp_peer,
                                  stored,
                                  smf::handover::build_switch_ies(n9->second, false),
                                  "Session Modification (downlink through the classifier)")) {
            error = "the anchor UPF did not take the way through it";
        }
    }
    if (error.has_value()) {
        spdlog::warn(
            "smf: smContextRef {} gets no uplink classifier at {}: {}", ref, upf.ipv4, *error);
        if (made.has_value()) {
            perform_n4_session_deletion(d.pfcp_peer, upf.ipv4, made->up_seid);
        }
        if (intercepted.has_value() && d.li_poi) {
            d.li_poi->cc_end(*intercepted);
        }
        return false;
    }

    json before = json::object();
    for (const char* key : kN4Keys) {
        if (const auto it = stored.find(key); it != stored.end()) {
            before[key] = *it;
            stored.erase(it);
        }
    }
    stored["upSeid"] = made->up_seid;
    stored["cpSeid"] = made->cp_seid;
    stored["upfIp"] = upf.ipv4;
    stored["upfId"] = upf.id;
    stored["ulTeid"] = *made->ul_teid;
    stored["ulIpv4"] = std::vector<std::uint8_t>(made->ul_ipv4->begin(), made->ul_ipv4->end());
    if (n4u.has_value()) {
        stored[kUpfN4uTeidKey] = n4u->teid;
        stored[kUpfN4uIpv4Key] = smf::UeIpPool::to_string(n4u->ipv4);
    }
    stored[kTrafficEndpointKey] = upf.traffic_endpoints;
    stored["sdfDownlinkInstalled"] = true;
    const auto anchor_cp_seid = before.at("cpSeid").get<std::uint64_t>();
    stored[kAnchorKey] = std::move(before);

    // The usage reports of the flows that leave there (ADR-0878).
    const auto charging_data_ref = stored.value("chargingDataRef", std::string{});
    if (!charging_data_ref.empty()) {
        CpSeidSessionInfo info;
        info.supi = stored.value("supi", std::string{});
        info.charging_data_ref = charging_data_ref;
        info.up_seid = made->up_seid;
        info.upf_ip = upf.ipv4;
        info.pdu_charging = smf::pdu_session_charging_information_from(stored);
        std::vector<std::int64_t> rating_groups;
        for (const auto& flow : flows) {
            if (!smf::pcc::granted(flow, session.granted_octets, session.time_grants)) {
                continue;
            }
            rating_groups.push_back(*flow.rating_group);
            info.urr_rating_groups[flow.urr_id] = *flow.rating_group;
            info.urr_qers[flow.urr_id] = flow.qer_id;
            if (!session.granted_octets.contains(*flow.rating_group)) {
                info.time_only_urrs.insert(flow.urr_id);
            }
        }
        d.cp_seid_sessions.put(made->cp_seid, info);
        d.charging_sessions.set_local_upf(charging_data_ref, upf.id, rating_groups);
    }
    if (intercepted.has_value() && d.li_poi) {
        d.li_poi->cc_end(anchor_cp_seid); // the classifier sees every packet
    }
    n3_moved(d, ref, stored);
    spdlog::info("smf: smContextRef {}: uplink classifier at UPF {}, {} flow(s) leave there",
                 ref,
                 upf.ipv4,
                 flows.size());
    return true;
}

// 4.3.5.5: the anchor's downlink goes to the gNB again and the classifier ends. `flows` are those
// it still counts. False: the anchor did not take it, and the classifier stays.
bool remove_classifier(ReleaseDeps& d,
                       const std::string& ref,
                       json& stored,
                       const std::vector<smf::pcc::SdfFlow>& flows) {
    const auto gnb = smf::handover::tunnel_from(stored, kGnbTunnelKey);
    const json anchor = stored.at(kAnchorKey);
    if (!gnb.has_value() ||
        !send_n4_modification(d.pfcp_peer,
                              anchor,
                              smf::handover::build_switch_ies(*gnb, false),
                              "Session Modification (downlink to the gNB again)")) {
        spdlog::warn("smf: smContextRef {} keeps its uplink classifier: the anchor UPF did not "
                     "take the way to the gNB",
                     ref);
        return false;
    }
    const auto cp_seid = stored.at("cpSeid").get<std::uint64_t>();
    const auto upf_ip = stored.at("upfIp").get<std::string>();
    li_begin(d, stored, anchor.at("cpSeid").get<std::uint64_t>());
    const auto deleted =
        perform_n4_session_deletion(d.pfcp_peer, upf_ip, stored.at("upSeid").get<std::uint64_t>());
    if (deleted.accepted) {
        d.n4_session_deletion_counter.Add(1);
    } else {
        spdlog::warn("smf: the UPF at {} may still have the uplink classifier of smContextRef {}",
                     upf_ip,
                     ref);
    }
    charge_ended_flows(
        d, ref, stored, flows, stored_flows(stored, "sdfFlows"), deleted.final_usages);
    d.cp_seid_sessions.remove(cp_seid);
    d.blocked_flows.forget_session(cp_seid);
    d.dl_refs.remove(cp_seid);
    if (d.li_poi) {
        d.li_poi->cc_end(cp_seid);
    }
    for (const char* key : kN4Keys) {
        stored.erase(key);
    }
    stored.update(anchor);
    stored.erase(kAnchorKey);
    if (const auto charged = stored.value("chargingDataRef", std::string{}); !charged.empty()) {
        d.charging_sessions.set_local_upf(charged, "", {});
    }
    n3_moved(d, ref, stored);
    spdlog::info("smf: smContextRef {}: no uplink classifier any more, all traffic leaves at {}",
                 ref,
                 stored.value("upfIp", std::string{}));
    return true;
}

// The AN's answer to a PDU Session Resource Modify Request; None: there was none in time.
enum class AnAnswer { Modified, Refused, None };

std::optional<std::string> finish_pcc_modification(ReleaseDeps& d,
                                                   const std::string& ref,
                                                   const std::vector<long>& accepted_qfis,
                                                   const std::vector<long>& failed_qfis,
                                                   const std::optional<smf::ulcl::Tunnel>& uplink,
                                                   AnAnswer answer);
void start_pcc_modification(ReleaseDeps& d, const std::string& ref, const json& update);

// ADR-0913, TS 23.548 6.2.3.2.2: the way to a site is ready, or there will be none: the phone gets
// the DNS answers with servers there.
void settle_edge_sites(ReleaseDeps& d, const std::string& ref) {
    auto ctx = d.sm_contexts.get(ref);
    if (d.edge == nullptr || !ctx.has_value() || !ctx->contains(kSitesInWorkKey)) {
        return;
    }
    const json waiting = ctx->value(kWaitingDecisionKey, json::object());
    const json waiting_rules = waiting.value("pccRules", json::object());
    json still = json::array();
    const auto edge = d.edge->settings();
    std::vector<const smf::edge::Site*> done;
    for (const auto& dnai : ctx->at(kSitesInWorkKey)) {
        const auto* site = edge->site(dnai.get<std::string>());
        if (site == nullptr) {
            continue; // the settings changed
        }
        const auto rule = smf::edge::rule_id(*site);
        const auto pending = stored_flows(*ctx, "pendingSdfFlows");
        if (waiting_rules.contains(rule) ||
            std::ranges::any_of(pending, [&](const auto& f) { return f.pcc_rule_id == rule; })) {
            still.push_back(dnai);
        } else {
            done.push_back(site);
        }
    }
    if (still.empty()) {
        ctx->erase(kSitesInWorkKey);
    } else {
        (*ctx)[kSitesInWorkKey] = still;
    }
    d.sm_contexts.update(ref, *ctx);
    for (const auto* site : done) {
        if (ctx->contains(kDnsContextKey)) { // ADR-0924: or it is the I-SMF's
            d.edge->let_through(ctx->at(kDnsContextKey).get<std::string>(), *site);
        }
    }
}

// PCC rules that waited go on now. Not in the caller's thread: it may still owe the AMF an answer.
void run_waiting(ReleaseDeps& d, const std::string& ref) {
    const auto ctx = d.sm_contexts.get(ref);
    if (ctx.has_value() && ctx->contains(kWaitingDecisionKey) &&
        (is_anchored(*ctx) || path_can_change(*ctx))) {
        d.path_changes->run_after(std::chrono::milliseconds(20),
                                  [&d, ref] { start_pcc_modification(d, ref, json::object()); });
    }
}

// ADR-0922: the serving SMF did not bring the modification to the UE and the AN. As without one:
// the new rules wait, and what ended is told with them. The anchor does not hear when the UE is
// connected again, so it asks again after a while.
void modification_not_taken(ReleaseDeps& d,
                            const std::string& ref,
                            const smf::modification::Plan& plan,
                            const json& rules) {
    auto ctx = d.sm_contexts.get(ref);
    if (!ctx.has_value() || ctx->value("releasePending", false)) {
        return;
    }
    auto pending = stored_flows(*ctx, "pendingSdfFlows");
    std::erase_if(pending, [&](const auto& flow) {
        return std::ranges::any_of(
            plan.added, [&](const auto& added) { return added.qos.qfi == flow.qos.qfi; });
    });
    (*ctx)["pendingSdfFlows"] = smf::pcc::to_json(pending);
    auto unsynced = stored_flows(*ctx, "unsyncedReleases");
    unsynced.insert(unsynced.end(), plan.released.begin(), plan.released.end());
    (*ctx)["unsyncedReleases"] = smf::pcc::to_json(unsynced);
    if (pending.empty()) {
        ctx->erase("pendingSdfFlows");
    }
    if (unsynced.empty()) {
        ctx->erase("unsyncedReleases");
    }
    if (!plan.added.empty()) {
        (*ctx)[kWaitingDecisionKey] =
            merged_rules(rules, ctx->value(kWaitingDecisionKey, json::object()));
        d.path_changes->run_after(PeerSmfs::kAskAgain, [&d, ref] { run_waiting(d, ref); });
    }
    d.sm_contexts.update(ref, *ctx);
}

// TS 29.502 5.2.2.8.3 with NW_REQ_PDU_SES_MOD: steps 3b to 8 through the serving SMF.
void modify_at_serving(ReleaseDeps& d,
                       const std::string& ref,
                       const smf::modification::Plan& plan,
                       const std::vector<smf::pcc::SdfFlow>& new_rates,
                       const json& rules) {
    const auto ctx = d.sm_contexts.get(ref);
    if (!ctx.has_value() || ctx->value("releasePending", false)) {
        return;
    }
    const auto resp = d.peers->send(ctx->at(kPeerSmfKey),
                                    "/modify",
                                    smf::n16::modification(plan.added, new_rates, plan.released),
                                    "",
                                    {},
                                    "Nsmf_PDUSession_Update");
    if (!resp.has_value() || (resp->status != 200 && resp->status != 204)) {
        spdlog::warn("smf: the serving SMF did not take the modification of smContextRef {} ({}); "
                     "{} PCC rule(s) wait",
                     ref,
                     resp.has_value() ? std::to_string(resp->status) + " " + resp->body
                                      : resp.error(),
                     plan.added.size());
        modification_not_taken(d, ref, plan, rules);
        return;
    }
    std::vector<long> accepted;
    std::vector<long> failed;
    const auto body = json::parse(resp->body, nullptr, false);
    const auto qfis = [&](const char* key, std::vector<long>& out) {
        if (!body.is_object() || !body.contains(key)) {
            return;
        }
        for (const auto& item : body.at(key)) {
            out.push_back(item.is_object() ? item.value("qfi", -1L) : item.get<long>());
        }
    };
    try {
        qfis("qosFlowsAddModList", accepted);
        qfis("qosFlowsFailedtoAddModList", failed);
        qfis("qosFlowsVsmfRejectedAddModList", failed);
    } catch (const json::exception& e) {
        spdlog::warn("smf: VsmfUpdatedData for smContextRef {}: {}", ref, e.what());
    }
    if (const auto error =
            finish_pcc_modification(d, ref, accepted, failed, std::nullopt, AnAnswer::Modified)) {
        spdlog::warn("smf: new QoS flows of smContextRef {} not installed: {}", ref, *error);
    }
}

// Steps 1b-3b: the PCC rules of the PCF's updated decision that the session does not carry yet, and
// (ADR-0837) the ones the decision removes.
void start_pcc_modification(ReleaseDeps& d, const std::string& ref, const json& update) {
    auto stored = d.sm_contexts.get(ref);
    if (!stored.has_value() || stored->value("releasePending", false)) {
        return;
    }
    // ADR-0883: with what waited, and together with it when it has to wait on.
    const json rules = merged_rules(stored->value(kWaitingDecisionKey, json::object()), update);
    const auto wait = [&](const char* reason) {
        (*stored)[kWaitingDecisionKey] = rules;
        d.sm_contexts.update(ref, *stored);
        spdlog::info("smf: PCC rules for smContextRef {} wait: {}", ref, reason);
    };
    if (stored->contains(kPathChangeKey)) {
        wait("the gNB has not answered the last change of the path yet");
        return;
    }
    stored->erase(kWaitingDecisionKey);
    sbi_gen::SmPolicyDecision decision;
    try {
        decision = rules.get<sbi_gen::SmPolicyDecision>();
    } catch (const json::exception& e) {
        spdlog::warn("smf: PCF's PCC rules for smContextRef {} not readable: {}", ref, e.what());
        return;
    }
    std::uint8_t default_qfi = 1;
    if (const auto it = stored->find("qosFlow"); it != stored->end() && it->is_object()) {
        default_qfi = it->value("qfi", std::uint8_t{1});
    }
    std::vector<smf::pcc::SdfFlow> candidates;
    if (auto flows = smf::pcc::sdf_flows_from(decision, default_qfi); flows.has_value()) {
        candidates = std::move(*flows);
    } else {
        spdlog::warn(
            "smf: PCF's updated PCC rules for smContextRef {} not applied: {}", ref, flows.error());
    }
    for (const char* key : {"sdfFlows", "pendingSdfFlows"}) { // ADR-0879
        auto changed = smf::pcc::flows_with_new_qos(stored_flows(*stored, key), decision);
        std::move(changed.begin(), changed.end(), std::back_inserter(candidates));
    }
    // A rule the PCF changed (a call's new port) is replaced: its flow ends, and the same command
    // brings the new one. With other bit rates only, the flow stays (ADR-0879).
    auto removed = smf::pcc::removed_rule_ids(decision);
    for (const char* key : {"sdfFlows", "pendingSdfFlows"}) {
        for (const auto& flow : stored_flows(*stored, key)) {
            for (const auto& candidate : candidates) {
                if (candidate.pcc_rule_id == flow.pcc_rule_id &&
                    !smf::pcc::same_authorization(candidate, flow) &&
                    !smf::pcc::only_rates_differ(flow, candidate)) {
                    removed.insert(flow.pcc_rule_id);
                }
            }
        }
    }
    // ADR-0883: which of the new flows leave at a UPF of their own, and which one that is.
    // ADR-0924: the uplink classifier of an I-SMF is there from the start.
    const bool at_i_smf = is_anchored(*stored) && stored->contains(kAnchorKey);
    const bool can_change = at_i_smf || path_can_change(*stored);
    const auto known_already = [&](const std::string& rule_id) {
        for (const char* key : {"sdfFlows", "pendingSdfFlows"}) {
            for (const auto& flow : stored_flows(*stored, key)) {
                if (flow.pcc_rule_id == rule_id && !removed.contains(rule_id)) {
                    return true;
                }
            }
        }
        return false;
    };
    const auto some_stay_local = [&] {
        for (const char* key : {"sdfFlows", "pendingSdfFlows"}) {
            for (const auto& flow : stored_flows(*stored, key)) {
                if (flow.local && !removed.contains(flow.pcc_rule_id)) {
                    return true;
                }
            }
        }
        return false;
    }();
    const json snssai = stored->value("sNssai", json());
    const json tai = stored->value(kTaiKey, json());
    const auto dnn = stored->value("dnn", std::string{});
    const auto here = stored->value("upfIp", std::string{});
    const bool has_classifier = stored->contains(kAnchorKey);
    std::optional<smf::UpfPool::Upf> new_upf;
    bool move_again = false;
    for (auto flow = candidates.begin(); flow != candidates.end();) {
        bool held = false;
        if (!known_already(flow->pcc_rule_id)) {
            for (const auto& dnai : flow->dnais) {
                const bool leaves_here =
                    at_i_smf ? std::ranges::find(stored->at(kISmfSitesKey), json(dnai)) !=
                                   stored->at(kISmfSitesKey).end()
                             : has_classifier && d.upf_pool.reaches(here, snssai, dnn, tai, dnai);
                if (leaves_here) {
                    flow->local = stored->value(kTrafficEndpointKey, false);
                    break;
                }
                if (is_anchored(*stored) || stored->contains(kVnGroupKey)) {
                    continue;
                }
                const auto at = d.upf_pool.select(snssai, dnn, tai, {}, dnai);
                if (!at.has_value()) {
                    continue; // no UPF there: it leaves at the anchor
                }
                if (has_classifier) {
                    // Another site. First the way back, then the new one.
                    held = !some_stay_local;
                    break;
                }
                if (at->ipv4 == here) {
                    break; // the session's UPF is the one
                }
                if (!new_upf.has_value() || new_upf->ipv4 == at->ipv4) {
                    new_upf = at;
                    flow->local = true;
                    break;
                }
            }
        }
        if ((flow->local || held) && !can_change) {
            wait("the UE is idle or in a handover");
            return;
        }
        move_again = move_again || held;
        flow = held ? candidates.erase(flow) : flow + 1;
    }
    if (move_again) {
        (*stored)[kWaitingDecisionKey] = rules;
    }
    const auto new_rates = apply_new_rates(d, ref, *stored, candidates);
    const auto gone = take_sdf_flows(*stored, removed);
    const auto& released = gone.to_tell;
    // In-flight flows count as installed: a repeated notification must not send them twice.
    auto known = stored_flows(*stored, "sdfFlows");
    const auto pending = stored_flows(*stored, "pendingSdfFlows");
    known.insert(known.end(), pending.begin(), pending.end());
    const auto pdu_session_id = static_cast<std::uint8_t>(stored->value("pduSessionId", 0));
    const bool anchor_endpoint =
        (has_classifier ? stored->at(kAnchorKey) : *stored).value(kTrafficEndpointKey, false);
    auto plan = smf::modification::plan_modification(known,
                                                     released,
                                                     std::move(candidates),
                                                     default_qfi,
                                                     pdu_session_id,
                                                     new_rates,
                                                     anchor_endpoint);
    if (!plan.has_value()) {
        spdlog::warn("smf: new PCC rules for smContextRef {} not installed: {}", ref, plan.error());
        // What ended still has to reach the UE and the AN.
        plan =
            smf::modification::plan_modification(known, released, {}, default_qfi, pdu_session_id);
    }
    if (!plan.has_value() || plan->n1_command.empty()) {
        end_sdf_flows(d, ref, *stored, gone, {});
        d.sm_contexts.update(ref, *stored);
        return;
    }
    // Before the flows that they replace end: the CHF's answer takes time, and no packet may wait.
    request_units(d, ref, *stored, plan->added);
    end_sdf_flows(d, ref, *stored, gone, plan->added);
    // ADR-0883: the new path, before the gNB hears of it.
    bool inserted = false;
    std::optional<smf::ulcl::Tunnel> new_uplink;
    if (const auto leave = smf::pcc::flows_at(plan->added, /*local=*/true);
        !has_classifier && !leave.empty() && new_upf.has_value()) {
        inserted = insert_classifier(d, ref, *stored, *new_upf, leave);
        if (inserted) {
            new_uplink = uplink_tunnel_from(*stored);
        } else {
            for (auto& flow : plan->added) { // they leave at the anchor
                flow.local = false;
                if (!anchor_endpoint) {
                    flow.uplink_pdr_id = 0;
                }
            }
        }
    } else if (has_classifier && !at_i_smf && !some_stay_local && leave.empty() && can_change) {
        const json& anchor = stored->at(kAnchorKey);
        // Without the anchor's way to the SMF the UE would get no Router Advertisement any more.
        if (!stored->contains(kSmfN4uTeidKey) || anchor.contains(kUpfN4uTeidKey)) {
            new_uplink = uplink_tunnel_from(anchor);
        }
    }
    const auto gnb = smf::handover::tunnel_from(*stored, kGnbTunnelKey);
    if (new_uplink.has_value() && gnb.has_value()) {
        plan->n2_transfer = smf::modification::encode_modify_request_transfer(
            plan->n2_flows, plan->n2_released, smf::modification::TunnelChange{*new_uplink, *gnb});
        const auto number = stored->value("pathChanges", std::uint64_t{0}) + 1;
        (*stored)["pathChanges"] = number;
        (*stored)[kPathChangeKey] = {{"insert", inserted},
                                     {"uplink", smf::handover::to_json(*new_uplink)},
                                     {"gnb", smf::handover::to_json(*gnb)}};
        d.path_changes->run_after(kPathChangeTimeout, [&d, ref, number] {
            const auto now = d.sm_contexts.get(ref);
            if (now.has_value() && now->contains(kPathChangeKey) &&
                now->value("pathChanges", std::uint64_t{0}) == number) {
                spdlog::warn("smf: smContextRef {}: no answer from the gNB to the new uplink "
                             "tunnel",
                             ref);
                finish_pcc_modification(d, ref, {}, {}, std::nullopt, AnAnswer::None);
            }
        });
    }
    // Stored before the command goes out: the AN's answer can come in before the AMF's.
    const auto set_flows = [](json& ctx, const char* key, const auto& flows) {
        if (flows.empty()) {
            ctx.erase(key);
        } else {
            ctx[key] = smf::pcc::to_json(flows);
        }
    };
    auto all_pending = pending;
    all_pending.insert(all_pending.end(), plan->added.begin(), plan->added.end());
    set_flows(*stored, "pendingSdfFlows", all_pending);
    stored->erase("unsyncedReleases");
    d.sm_contexts.update(ref, *stored);
    if (is_anchored(*stored)) {
        const bool queued = d.peers->post(ref, [&d, ref, plan = *plan, new_rates, rules] {
            modify_at_serving(d, ref, plan, new_rates, rules);
        });
        if (!queued) {
            modification_not_taken(d, ref, *plan, rules);
        }
        return;
    }
    if (!send_modification_via_amf(d, *stored, *plan)) {
        spdlog::warn("smf: the AMF did not take the PDU SESSION MODIFICATION COMMAND for "
                     "smContextRef {} -- {} PCC rule(s) wait until the UE is connected again, {} "
                     "ended flow(s) left for the next modification",
                     ref,
                     plan->added.size(),
                     plan->released.size());
        set_flows(*stored, "pendingSdfFlows", pending);
        set_flows(*stored, "unsyncedReleases", plan->released);
        // ADR-0883: the gNB does not know the new path; the rules come again when the UE is back.
        stored->erase(kPathChangeKey);
        if (inserted) {
            remove_classifier(d, ref, *stored, smf::pcc::flows_at(plan->added, /*local=*/true));
        }
        if (!plan->added.empty()) {
            (*stored)[kWaitingDecisionKey] = rules;
        }
        d.sm_contexts.update(ref, *stored);
        return;
    }
    spdlog::info("smf: PDU SESSION MODIFICATION COMMAND for smContextRef {} sent via the AMF -- "
                 "{} new QoS flow(s), {} released, {} with new bit rates",
                 ref,
                 plan->added.size(),
                 plan->released.size(),
                 new_rates.size());
}

// Steps 7-8: the AN accepted (or not) the new QoS flows. The accepted flows' SDF PDRs, QERs and
// URRs go to the UPF; the ones it failed are dropped from the session. A flow in neither list
// belongs to another command, still unanswered (ADR-0837). Returns an error text when the UPF
// refused the N4 Session Modification.
std::optional<std::string> finish_pcc_modification(ReleaseDeps& d,
                                                   const std::string& ref,
                                                   const std::vector<long>& accepted_qfis,
                                                   const std::vector<long>& failed_qfis,
                                                   const std::optional<smf::ulcl::Tunnel>& uplink,
                                                   AnAnswer answer) {
    auto ctx = d.sm_contexts.get(ref);
    if (!ctx.has_value() || (!ctx->contains("pendingSdfFlows") && !ctx->contains(kPathChangeKey))) {
        run_waiting(d, ref);
        return std::nullopt;
    }
    const json change = ctx->value(kPathChangeKey, json());
    const bool inserting = change.is_object() && change.at("insert").get<bool>();
    const auto in = [](const std::vector<long>& qfis, const smf::pcc::SdfFlow& flow) {
        return std::find(qfis.begin(), qfis.end(), flow.qos.qfi) != qfis.end();
    };
    std::vector<smf::pcc::SdfFlow> accepted;
    std::vector<smf::pcc::SdfFlow> refused;
    std::vector<smf::pcc::SdfFlow> waiting;
    for (auto& flow : stored_flows(*ctx, "pendingSdfFlows")) {
        if (in(accepted_qfis, flow)) {
            accepted.push_back(std::move(flow));
        } else if (in(failed_qfis, flow) || answer == AnAnswer::Refused ||
                   (answer == AnAnswer::None && flow.local)) {
            spdlog::warn("smf: the AN did not accept QFI {} (PCC rule {}) of smContextRef {} -- "
                         "the flow is dropped",
                         flow.qos.qfi,
                         flow.pcc_rule_id,
                         ref);
            refused.push_back(std::move(flow));
        } else {
            waiting.push_back(std::move(flow));
        }
    }
    if (waiting.empty()) {
        ctx->erase("pendingSdfFlows");
    } else {
        (*ctx)["pendingSdfFlows"] = smf::pcc::to_json(waiting);
    }
    // ADR-0883: whether this answers the change of the path. The gNB may name its new uplink
    // tunnel (TS 38.413 9.3.4.4).
    const auto at_classifier = smf::pcc::flows_at(accepted, /*local=*/true);
    const auto refused_local = smf::pcc::flows_at(refused, /*local=*/true);
    if (change.is_object()) {
        const auto expected = smf::handover::tunnel_from(change, "uplink");
        const bool named = uplink.has_value() && expected.has_value() &&
                           uplink->teid == expected->teid && uplink->ipv4 == expected->ipv4;
        const bool this_one = answer != AnAnswer::Modified || named ||
                              (inserting ? !at_classifier.empty() || !refused_local.empty()
                                         : !uplink.has_value() && waiting.empty());
        if (this_one) {
            ctx->erase(kPathChangeKey);
            if (inserting && answer == AnAnswer::Refused) {
                remove_classifier(d, ref, *ctx, refused_local);
            } else if (inserting && !refused_local.empty()) {
                // The gNB uses, or may use, the new tunnel: the classifier stays, without them.
                std::vector<FinalUsage> usages;
                send_n4_modification(d.pfcp_peer,
                                     *ctx,
                                     smf::modification::n4_removal_ies(
                                         refused_local, true, granted_by_rg_from(*ctx)),
                                     "Session Modification (flows the gNB did not take)",
                                     &usages);
                charge_ended_flows(
                    d, ref, *ctx, refused_local, stored_flows(*ctx, "sdfFlows"), usages);
            } else if (!inserting && answer == AnAnswer::Modified) {
                const auto then = smf::handover::tunnel_from(change, "gnb");
                const auto now = smf::handover::tunnel_from(*ctx, kGnbTunnelKey);
                if (then.has_value() && now.has_value() && then->teid == now->teid &&
                    then->ipv4 == now->ipv4) {
                    remove_classifier(d, ref, *ctx, {});
                } // else a handover came first, and the new gNB has the classifier's tunnel
            }
        }
    }
    std::vector<smf::pcc::SdfFlow> installed;
    const auto granted = granted_by_rg_from(*ctx);
    std::optional<std::string> error;
    const auto install = [&](const json& n4, const std::vector<smf::pcc::SdfFlow>& flows) {
        if (flows.empty()) {
            return;
        }
        if (!send_n4_modification(
                d.pfcp_peer,
                n4,
                smf::modification::n4_modification_ies(flows,
                                                       ue_addresses_from(*ctx),
                                                       granted,
                                                       time_grants_from(*ctx)), // ADR-0806
                "Session Modification (new SDF QoS flows)")) {
            error = "the UPF did not accept the new SDF flows' PDRs/QERs";
            return;
        }
        installed.insert(installed.end(), flows.begin(), flows.end());
        // ADR-0837: their usage reports are charged to their own rating groups from now on.
        for (const auto& flow : flows) {
            if (n4.contains("cpSeid") && flow.online && flow.rating_group.has_value() &&
                granted.contains(*flow.rating_group)) {
                d.cp_seid_sessions.put_flow_urr(n4.at("cpSeid").get<std::uint64_t>(),
                                                flow.urr_id,
                                                *flow.rating_group,
                                                flow.qer_id);
            }
        }
    };
    const json main_n4 = ctx->contains(kAnchorKey) ? ctx->at(kAnchorKey) : *ctx;
    install(main_n4, smf::pcc::flows_at(accepted, /*local=*/false));
    if (inserting) { // they came with the classifier
        installed.insert(installed.end(), at_classifier.begin(), at_classifier.end());
    } else {
        install(*ctx, at_classifier);
    }
    if (!installed.empty()) {
        auto flows = stored_flows(*ctx, "sdfFlows");
        flows.insert(flows.end(), installed.begin(), installed.end());
        if (is_anchored(*ctx) && ctx->contains(kAnchorKey)) { // ADR-0924: which UPF counts what
            std::vector<std::int64_t> rating_groups;
            for (const auto& flow : smf::pcc::flows_at(flows, /*local=*/true)) {
                if (flow.rating_group.has_value()) {
                    rating_groups.push_back(*flow.rating_group);
                }
            }
            d.charging_sessions.set_local_upf(ctx->value("chargingDataRef", std::string{}),
                                              ctx->value("upfId", std::string{}),
                                              rating_groups);
        }
        (*ctx)["sdfFlows"] = smf::pcc::to_json(flows);
        // Their downlink PDRs went with this message: a later downlink FAR install (Service
        // Request, handover) must not create them again (downlink_match_from).
        (*ctx)["sdfDownlinkInstalled"] = true;
        spdlog::info("smf: {} new SDF QoS flow(s) installed on the UPF for smContextRef {}",
                     installed.size(),
                     ref);
    }
    d.sm_contexts.update(ref, *ctx);
    settle_edge_sites(d, ref); // ADR-0913
    run_waiting(d, ref);
    return error;
}

// ADR-0913, TS 23.548 6.2.3.2.2: the phone is about to use a server at this site. Its traffic gets
// a flow of its own that leaves there, with an uplink classifier (TS 23.502 4.3.5.4) if need be.
void use_edge_site(ReleaseDeps& d, const std::string& ref, const smf::edge::Site& site) {
    auto ctx = d.sm_contexts.get(ref);
    if (!ctx.has_value()) {
        return;
    }
    auto in_work = ctx->value(kSitesInWorkKey, json::array());
    if (std::ranges::find(in_work, json(site.dnai)) == in_work.end()) {
        in_work.push_back(site.dnai);
    }
    (*ctx)[kSitesInWorkKey] = in_work;
    d.sm_contexts.update(ref, *ctx);
    bool there = false;
    for (const char* key : {"sdfFlows", "pendingSdfFlows"}) {
        for (const auto& flow : stored_flows(*ctx, key)) {
            there = there || flow.pcc_rule_id == smf::edge::rule_id(site);
        }
    }
    if (!there) {
        spdlog::info("smf: smContextRef {} looks for a server at site {}", ref, site.dnai);
        start_pcc_modification(d, ref, smf::edge::policy_for(site, d.charging_enabled));
    }
    settle_edge_sites(d, ref);
}

// ---- ADR-0924: local offloading by an I-SMF (TS 23.548 6.10, N88a) ----

// At the I-SMF: whether the session gets it, and its DNS context, which has no UE address yet.
struct Offloading {
    std::shared_ptr<const smf::edge::Settings> edge; // has the sites
    smf::edge::EdgeDns::Context dns;
    std::vector<const smf::edge::Site*> sites;
};
std::optional<Offloading>
offloading_wanted(ReleaseDeps& d,
                  const std::string& ref,
                  json& context,
                  const sbi_gen::SmContextCreateData_Nsmf_PDUSession& asked) {
    const auto edge = d.edge->settings();
    if (!asked.localOffloadingMgtAllowedInd.value_or(false) || asked.hSmfUri.has_value() ||
        !edge->used_for(*asked.dnn)) {
        return std::nullopt;
    }
    Offloading out;
    out.edge = edge;
    for (const auto& site : edge->sites) {
        if (d.upf_pool.reaches(context.at("upfIp").get<std::string>(),
                               context.at("sNssai"),
                               *asked.dnn,
                               context.value(kTaiKey, json()),
                               site.dnai)) {
            out.sites.push_back(&site);
        }
    }
    if (out.sites.empty()) {
        return std::nullopt;
    }
    auto made = d.edge->create(
        smf::edge::dns_context("0.0.0.0",
                               *asked.dnn,
                               context.at("sNssai"),
                               d.self_base_url + kApiRoot + "/sm-contexts/" + ref + "/easdf-notify",
                               out.sites));
    if (!made.has_value()) {
        return std::nullopt; // the session goes on without
    }
    context[kDnsContextKey] = made->uri;
    out.dns = std::move(*made);
    return out;
}

// The anchor has answered. The UPF that only passed the packets on becomes an uplink classifier,
// with a session of its own: only now the UE's address is known. An error ends the session: the UE
// would have a DNS server that does not know it.
std::optional<std::string> start_offloading(ReleaseDeps& d,
                                            const std::string& ref,
                                            json& context,
                                            Offloading& offloading,
                                            const json& from_anchor,
                                            const smf::n16::Created& created) {
    const auto allowed = from_anchor.value("localOffloadMgtInfo", json::object());
    const auto ue_ipv4 = smf::UeIpPool::parse(from_anchor.value("ueIpv4Address", std::string{}));
    if (!allowed.value("localOffloadingMgtAllowedInd", false)) {
        d.edge->remove(offloading.dns.uri);
        context.erase(kDnsContextKey);
        return std::nullopt; // the UE has the anchor's DNS server
    }
    std::erase_if(offloading.sites,
                  [&](const auto* site) { return !smf::edge::allows(allowed, *site); });
    if (!ue_ipv4.has_value() || offloading.sites.empty()) {
        return "local offloading without an IPv4 address or without a site that both SMFs know";
    }
    if (!d.edge->patch(offloading.dns.uri,
                       smf::edge::complete(smf::edge::dns_context(
                           smf::UeIpPool::to_string(*ue_ipv4),
                           context.at("dnn").get<std::string>(),
                           context.at("sNssai"),
                           d.self_base_url + kApiRoot + "/sm-contexts/" + ref + "/easdf-notify",
                           offloading.sites)))) {
        return "the EASDF did not take the UE's address";
    }
    context["ueIpv4"] = smf::UeIpPool::to_string(*ue_ipv4);
    if (from_anchor.contains("ueIpv6Prefix")) {
        context["ueIpv6Prefix"] = from_anchor.at("ueIpv6Prefix");
    }
    const auto upf_ip = context.at("upfIp").get<std::string>();
    smf::ulcl::Session session{.anchor = created.anchor, .ue = ue_addresses_from(context)};
    session.qfi = created.flows.front().qos.qfi;
    session.ambr = mbr_from(created.ambr_uplink, created.ambr_downlink);
    session.traffic_endpoint = true;
    const auto made = send_n4_session_establishment(
        d.pfcp_peer,
        upf_ip,
        static_cast<std::uint8_t>(context.at("pduSessionId").get<int>()),
        smf::ulcl::establishment_rules(session),
        session.ue,
        {});
    const auto n9 = made.has_value() ? made->tunnels.find(smf::ulcl::kFromAnchorPdrId)
                                     : decltype(made->tunnels.find(0)){};
    std::optional<std::string> error;
    if (!made.has_value() || n9 == made->tunnels.end() || !made->ul_teid.has_value() ||
        !made->ul_ipv4.has_value()) {
        error = "the UPF did not become an uplink classifier";
    } else {
        json update = sbi_gen::HsmfUpdateData{};
        update["requestIndication"] = sbi_gen::RequestIndication::NW_REQ_PDU_SES_MOD;
        update["icnTunnelInfo"] = smf::n16::tunnel_info(n9->second);
        const auto told = d.peers->send(context.at(kPeerSmfKey), "/modify", update);
        if (!told.has_value() || (told->status != 200 && told->status != 204)) {
            error = "the anchor SMF did not take the tunnel of the uplink classifier";
        }
    }
    if (error.has_value()) {
        if (made.has_value()) {
            perform_n4_session_deletion(d.pfcp_peer, upf_ip, made->up_seid);
        }
        return error;
    }
    perform_n4_session_deletion(
        d.pfcp_peer, upf_ip, context.at("upSeid").get<std::uint64_t>()); // the one before
    d.dl_refs.remove(context.at("cpSeid").get<std::uint64_t>());
    d.dl_refs.put(made->cp_seid, ref);
    context["upSeid"] = made->up_seid;
    context["cpSeid"] = made->cp_seid;
    context["ulTeid"] = *made->ul_teid;
    context["ulIpv4"] = std::vector<std::uint8_t>(made->ul_ipv4->begin(), made->ul_ipv4->end());
    context[smf::handover::kDownlinkInstalledKey] = false; // it goes with the gNB's tunnel
    context[kTrafficEndpointKey] = true;
    context[kOffloadedRulesKey] = smf::offload::to_json({});
    for (const char* key : {"localOffloadingMgtAllowedInd", "dnsAddr", "localOffloadingInfoList"}) {
        if (allowed.contains(key)) {
            context[kPassedContextKey][key] = allowed.at(key);
        }
    }
    spdlog::info("smf: smContextRef {}: traffic to {} site(s) can leave at UPF {}",
                 ref,
                 offloading.sites.size(),
                 upf_ip);
    return std::nullopt;
}

// 200 with PFCP messages.
sbi_core::http2::Response n4_response(const std::vector<smf::offload::N4Message>& messages) {
    std::vector<sbi_core::multipart::Part> parts(1);
    json body = json::object();
    smf::offload::add_to(body, parts, messages);
    parts.front().content_type = "application/json";
    parts.front().body = body.dump();
    const auto encoded = sbi_core::multipart::encode(parts);
    sbi_core::http2::Response resp;
    resp.status = 200;
    resp.headers.emplace("content-type", encoded.content_type_header);
    resp.body = encoded.body;
    return resp;
}

std::vector<smf::offload::N4Message> end_offloading(ReleaseDeps& d, const std::string& ref) {
    // The reports on their way to the anchor come before the last one.
    const auto sent = std::make_shared<std::promise<void>>();
    if (d.peers->post(ref, [sent] { sent->set_value(); })) {
        sent->get_future().wait_for(PeerSmfs::kAnswerWithin);
    }
    const auto ctx = d.sm_contexts.get(ref);
    if (!ctx.has_value() || !ctx->contains(kOffloadedForSeidKey)) {
        return {};
    }
    auto installed = smf::offload::installed_from(ctx->at(kOffloadedRulesKey));
    const auto rules = smf::offload::rules_for_upf(
        smf::offload::deletion_for_i_smf("-"), ue_addresses_from(*ctx), installed);
    smf::offload::Bytes answer;
    if (!rules.has_value() || rules->empty() ||
        !send_n4_modification(d.pfcp_peer,
                              *ctx,
                              *rules,
                              "Session Modification (end of local offloading)",
                              nullptr,
                              nullptr,
                              &answer)) {
        return {};
    }
    auto ended = *ctx;
    ended[kOffloadedRulesKey] = smf::offload::to_json(installed);
    d.sm_contexts.update(ref, ended);
    return {{.type = pfcp_core::MessageType::SessionReportRequest,
             .dnai = {},
             .seid = ctx->at(kOffloadedForSeidKey).get<std::uint64_t>(),
             .sequence_number = d.pfcp_peer.allocate_sequence_number(),
             .ies = smf::offload::last_report(answer)}};
}

// The DNS answers of sites that wait at the EASDF: with `only_ready`, those whose rules are there.
void let_sites_through(ReleaseDeps& d, const std::string& ref, bool only_ready) {
    auto ctx = d.sm_contexts.get(ref);
    if (!ctx.has_value() || !ctx->contains(kSitesInWorkKey)) {
        return;
    }
    const auto installed =
        smf::offload::installed_from(ctx->value(kOffloadedRulesKey, json::object()));
    const auto edge = d.edge->settings();
    json still = json::array();
    for (const auto& dnai : ctx->at(kSitesInWorkKey)) {
        const auto* site = edge->site(dnai.get<std::string>());
        if (site == nullptr) {
            continue;
        }
        const auto flows =
            smf::edge::policy_for(*site, false).at("pccRules").front().at("flowInfos");
        const bool ready = std::ranges::all_of(flows, [&](const json& flow) {
            return std::ranges::find(installed.flows,
                                     flow.at("flowDescription").get<std::string>()) !=
                   installed.flows.end();
        });
        if (only_ready && !ready) {
            still.push_back(dnai);
        } else {
            d.edge->let_through(ctx->at(kDnsContextKey).get<std::string>(), *site);
        }
    }
    if (still.empty()) {
        ctx->erase(kSitesInWorkKey);
    } else {
        (*ctx)[kSitesInWorkKey] = still;
    }
    d.sm_contexts.update(ref, *ctx);
}

// TS 29.502 5.2.2.8.2.7: the anchor is told of the way out, and answers with rules for it.
void ask_anchor_for_site(ReleaseDeps& d, const std::string& ref, const smf::edge::Site& site) {
    auto ctx = d.sm_contexts.get(ref);
    if (!ctx.has_value() || !ctx->contains(kOffloadedRulesKey)) {
        return;
    }
    auto in_work = ctx->value(kSitesInWorkKey, json::array());
    if (std::ranges::find(in_work, json(site.dnai)) == in_work.end()) {
        in_work.push_back(site.dnai);
    }
    (*ctx)[kSitesInWorkKey] = in_work;
    d.sm_contexts.update(ref, *ctx);
    spdlog::info(
        "smf: smContextRef {} looks for a server at site {}, asking its anchor", ref, site.dnai);
    json psa{{"psaInd", sbi_gen::PsaIndication::PSA_INSERTED},
             {"dnaiList", json::array({site.dnai})}};
    if (const auto id = ctx->value("upfId", std::string{}); !id.empty()) {
        psa["psaUpfId"] = id;
    }
    json update = sbi_gen::HsmfUpdateData{};
    update["requestIndication"] = sbi_gen::RequestIndication::NW_REQ_PDU_SES_MOD;
    update["psaInfo"] = json::array({psa});
    const auto told = d.peers->send(ctx->at(kPeerSmfKey), "/modify", update);
    if (!told.has_value() || (told->status != 200 && told->status != 204)) {
        spdlog::warn("smf: smContextRef {}: the anchor SMF does not let traffic leave at {} ({})",
                     ref,
                     site.dnai,
                     told.has_value() ? std::to_string(told->status) : told.error());
        let_sites_through(d, ref, /*only_ready=*/false);
        return;
    }
    let_sites_through(d, ref, /*only_ready=*/true);
    // The phone gets its answer in any case: without rules the traffic leaves at the anchor.
    d.path_changes->run_after(kPathChangeTimeout,
                              [&d, ref] { let_sites_through(d, ref, /*only_ready=*/false); });
}

// 5.2.2.8.3.6, TS 29.244 D.2: rules of the anchor for the uplink classifier.
sbi_core::http2::Response
rules_from_anchor(ReleaseDeps& d, const std::string& ref, const sbi_core::http2::Request& req) {
    const auto type = req.headers.find("content-type");
    const auto messages =
        smf::offload::read_from(type == req.headers.end() ? std::string{} : type->second, req.body);
    const auto ctx = d.sm_contexts.get(ref);
    if (!messages.has_value() || messages->empty() || !ctx.has_value()) {
        return sbi_core::http2::Response::json(
            400,
            json{{"error",
                  {{"status", 400},
                   {"title", "N4 information that cannot be read"},
                   {"detail", messages.has_value() ? std::string{} : messages.error()},
                   {"cause", "MANDATORY_IE_INCORRECT"}}}}
                .dump());
    }
    auto installed = smf::offload::installed_from(ctx->at(kOffloadedRulesKey));
    const auto rules = smf::offload::rules_for_upf(*messages, ue_addresses_from(*ctx), installed);
    smf::offload::Bytes answer;
    const bool accepted =
        rules.has_value() &&
        (rules->empty() || send_n4_modification(d.pfcp_peer,
                                                *ctx,
                                                *rules,
                                                "Session Modification (rules of the anchor SMF)",
                                                nullptr,
                                                nullptr,
                                                &answer));
    if (!accepted) {
        spdlog::warn("smf: smContextRef {}: rules of the anchor SMF not installed: {}",
                     ref,
                     rules.has_value() ? "the UPF did not take them" : rules.error());
    }
    auto anchor_seid = ctx->value(kOffloadedForSeidKey, std::uint64_t{0});
    for (const auto& message : *messages) {
        const auto ies = pfcp_core::decode_ies(message.ies);
        const auto* f_seid =
            ies.has_value()
                ? pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::FSeid))
                : nullptr;
        if (const auto cp =
                f_seid != nullptr ? pfcp_core::decode_f_seid_ipv4(f_seid->value) : std::nullopt;
            cp.has_value()) {
            anchor_seid = cp->seid;
        }
    }
    if (auto now = d.sm_contexts.get(ref); accepted && now.has_value()) {
        (*now)[kOffloadedRulesKey] = smf::offload::to_json(installed);
        (*now)[kOffloadedForSeidKey] = anchor_seid;
        d.sm_contexts.update(ref, *now);
        let_sites_through(d, ref, /*only_ready=*/true);
    }
    return n4_response(smf::offload::answers_to(*messages,
                                                anchor_seid,
                                                ctx->at("upSeid").get<std::uint64_t>(),
                                                g_pfcp_node_ipv4,
                                                accepted,
                                                answer));
}

// The Session-AMBR of the anchor at the uplink classifier (TS 23.501 5.7.1.8).
bool ambr_at_classifier(ReleaseDeps& d, const json& stored, const sbi_gen::Ambr& ambr) {
    const auto mbr = mbr_from(ambr.uplink, ambr.downlink);
    return mbr.has_value() &&
           perform_n4_session_modification_update_qer(d.pfcp_peer,
                                                      stored.at("upfIp").get<std::string>(),
                                                      stored.at("upSeid").get<std::uint64_t>(),
                                                      kQerId,
                                                      *mbr,
                                                      /*create_instead=*/false,
                                                      /*gate_closed=*/false);
}

// The same at the anchor: to the I-SMF.
bool ambr_to_i_smf(ReleaseDeps& d, const json& stored, const pfcp_core::Mbr& mbr) {
    json update = sbi_gen::VsmfUpdateData{};
    update["requestIndication"] = sbi_gen::RequestIndication::NW_REQ_PDU_SES_MOD;
    update["sessionAmbr"] = {{"uplink", std::to_string(mbr.ul_kbps) + " Kbps"},
                             {"downlink", std::to_string(mbr.dl_kbps) + " Kbps"}};
    const auto told =
        d.peers->send(stored.at(kPeerSmfKey), "/modify", update, "", {}, "Nsmf_PDUSession_Update");
    return told.has_value() && (told->status == 200 || told->status == 204);
}

// The PCF's updated decision of a session that is set up (TS 29.512 4.2.3.2): its rate at the UPF,
// and its PCC rules.
void apply_policy_update(ReleaseDeps& d, const std::string& ref, const json& update) {
    const auto stored = d.sm_contexts.get(ref);
    if (!stored.has_value()) {
        return; // the session ended, or did not come about
    }
    sbi_gen::SmPolicyDecision decision;
    try {
        decision = update.get<sbi_gen::SmPolicyDecision>();
    } catch (const json::exception& e) {
        spdlog::warn("smf: PCF's decision for smContextRef {} not readable: {}", ref, e.what());
        return;
    }
    // Kept under its own key rather than overwriting the decision captured at
    // establishment: an operator debugging a live session needs to see both what was
    // decided originally and what changed it.
    json changes{{"pcfPolicyUpdate", update}};
    d.policy_updates->Add(1);

    // ADR-0328: enforce the new rate on the user plane.
    const auto ambr = auth_sess_ambr_from(decision);
    const auto ul_kbps = ambr.uplink.has_value() ? smf::ambr_to_kbps(*ambr.uplink) : std::nullopt;
    const auto dl_kbps =
        ambr.downlink.has_value() ? smf::ambr_to_kbps(*ambr.downlink) : std::nullopt;

    if (!ul_kbps.has_value() && !dl_kbps.has_value()) {
        // Either no AMBR at all, or one this build cannot parse. Both mean the same
        // thing here: nothing is sent to UPF, and the session keeps the rate it had.
        // Enforcing a guessed rate would be worse than enforcing none.
        spdlog::info("smf: PCF's updated decision for smContextRef {} carries no "
                     "usable authSessAmbr (ul='{}' dl='{}') -- recorded, session rate "
                     "UNCHANGED",
                     ref,
                     ambr.uplink.value_or("<none>"),
                     ambr.downlink.value_or("<none>"));
    } else if (!stored->contains("upSeid") || !stored->contains("upfIp")) {
        spdlog::warn("smf: PCF's updated decision for smContextRef {} cannot be "
                     "enforced -- no N4 session recorded for it, so the rate change is "
                     "stored but NOT applied",
                     ref);
    } else {
        pfcp_core::Mbr mbr{};
        mbr.ul_kbps = ul_kbps.value_or(0);
        mbr.dl_kbps = dl_kbps.value_or(0);
        const bool create_instead = !stored->value("qerInstalled", false);
        const auto set_rate = [&](const json& at) { // one N4 session
            return perform_n4_session_modification_update_qer(
                d.pfcp_peer,
                at.at("upfIp").get<std::string>(),
                at.at("upSeid").get<std::uint64_t>(),
                kQerId,
                mbr,
                create_instead,
                at.contains("cpSeid") &&
                    d.blocked_flows.contains(at.at("cpSeid").get<std::uint64_t>(), kUrrId));
        };
        bool applied = set_rate(*stored);
        // TS 23.501 5.7.1.8: the anchor behind an uplink classifier has it too.
        if (applied && stored->contains(kAnchorKey)) {
            applied = set_rate(stored->at(kAnchorKey));
        }
        if (applied && stored->contains(kISmfDnsKey)) { // ADR-0924: at its classifier
            applied = ambr_to_i_smf(d, *stored, mbr);
        }
        if (applied) {
            changes["qerInstalled"] = true;
            // What was actually pushed to the user plane, which is not always what
            // PCF asked for -- an operator reading the context needs the enforced
            // value, not just the requested one.
            changes["enforcedAmbrKbps"] = json{{"ul", mbr.ul_kbps}, {"dl", mbr.dl_kbps}};
            d.policy_enforced->Add(1);
            // Deliberately "UPF accepted", not "traffic is now limited". SMF cannot
            // know whether UPF has a datapath to apply the QER to -- on a host with no
            // eBPF/XDP privileges UPF accepts the re-authorisation and says plainly in
            // its own log that nothing is rate-limited. Claiming enforcement here
            // would put that gap behind a reassuring SMF log line.
            spdlog::info("smf: UPF accepted the re-authorised rate for smContextRef "
                         "{} -- ul={} kbps dl={} kbps",
                         ref,
                         mbr.ul_kbps,
                         mbr.dl_kbps);
        } else {
            spdlog::warn("smf: UPF did not accept the rate change for smContextRef {} "
                         "-- decision recorded, user plane still at its previous rate",
                         ref);
        }
    }

    // Not the whole context: the gNB's answer may have changed it since (ADR-0953).
    d.sm_contexts.merge(ref, changes);

    // ADR-0745 phase 2: new PCC rules (e.g. a call's, from an N5 AF session) start a
    // network-requested PDU session modification (TS 23.502 4.3.3.2 step 1b on).
    if (decision.pccRules.has_value() || decision.qosDecs.has_value()) {
        start_pcc_modification(d, ref, update);
    }
}

// The anchor: the I-SMF has a way out at these sites. The rules for them follow, later: this is
// the I-SMF's request, which must not wait for one to itself.
sbi_core::http2::Response sites_at_i_smf(ReleaseDeps& d,
                                         const std::string& ref,
                                         const std::vector<sbi_gen::PsaInformation>& psas) {
    const auto refuse = [&](const char* why) {
        spdlog::info("smf: smContextRef {}: no traffic leaves at the I-SMF: {}", ref, why);
        return sbi_core::http2::Response::json(
            403,
            json{
                {"error", {{"status", 403}, {"title", why}, {"cause", "MODIFICATION_NOT_ALLOWED"}}}}
                .dump());
    };
    auto stored = d.sm_contexts.get(ref);
    if (!stored.has_value() || !stored->contains(kISmfDnsKey) ||
        stored->value("releasePending", false)) {
        return refuse("Local offloading is not allowed for this session");
    }
    if (d.li_poi && d.li_poi->cc_enabled() && stored->contains("li")) {
        return refuse("The packets of this session stay at the anchor UPF");
    }
    const auto edge = d.edge->settings();
    std::vector<const smf::edge::Site*> sites;
    std::string upf_id;
    for (const auto& psa : psas) {
        const json one = psa;
        if (one.value("psaInd", std::string{}) != sbi_gen::PsaIndication::PSA_INSERTED) {
            return refuse("Only the insertion of a PSA is supported");
        }
        upf_id = one.value("psaUpfId", std::string{});
        for (const auto& dnai : one.value("dnaiList", std::vector<std::string>{})) {
            const auto* site = edge->site(dnai);
            if (site == nullptr) {
                return refuse("Not a site of this SMF");
            }
            sites.push_back(site);
        }
    }
    if (!stored->contains(kAnchorKey)) {
        const std::uint64_t cp_seid = g_next_cp_seid++;
        json own = json::object();
        for (const char* key : kN4Keys) {
            if (const auto it = stored->find(key); it != stored->end()) {
                own[key] = *it;
                stored->erase(it);
            }
        }
        (*stored)[kAnchorKey] = std::move(own);
        (*stored)["cpSeid"] = cp_seid;
        (*stored)["upSeid"] = cp_seid;
        (*stored)["upfIp"] = address_at_i_smf(cp_seid);
        (*stored)["upfId"] = upf_id;
        (*stored)[kTrafficEndpointKey] = true;
        (*stored)["sdfDownlinkInstalled"] = true;
        (*stored)[kISmfSitesKey] = json::array();
        d.dl_refs.put(cp_seid, ref);
        d.peers->expect_first_rules(cp_seid, true);
        if (const auto charged = stored->value("chargingDataRef", std::string{});
            !charged.empty()) {
            CpSeidSessionInfo info;
            info.supi = stored->value("supi", std::string{});
            info.charging_data_ref = charged;
            info.up_seid = cp_seid;
            info.upf_ip = address_at_i_smf(cp_seid);
            info.pdu_charging = smf::pdu_session_charging_information_from(*stored);
            d.cp_seid_sessions.put(cp_seid, info);
        }
    }
    auto& known = (*stored)[kISmfSitesKey];
    for (const auto* site : sites) {
        if (std::ranges::find(known, json(site->dnai)) == known.end()) {
            known.push_back(site->dnai);
        }
    }
    d.sm_contexts.update(ref, *stored);
    for (const auto* site : sites) {
        d.path_changes->run_after(std::chrono::milliseconds(0),
                                  [&d, ref, site] { use_edge_site(d, ref, *site); });
    }
    sbi_core::http2::Response resp;
    resp.status = 204;
    return resp;
}

// What this SMF as the anchor sends the UPF at address_at_i_smf(): over N16a. The IEs of the
// answer, or none.
std::optional<std::vector<std::uint8_t>> ask_i_smf(ReleaseDeps& d,
                                                   const boost::asio::ip::address& address,
                                                   const std::vector<std::uint8_t>& pdu) {
    const auto cp_seid = seid_of_address(address);
    const auto ref = cp_seid.has_value() ? d.dl_refs.get(*cp_seid) : std::nullopt;
    const auto ctx = ref.has_value() ? d.sm_contexts.get(*ref) : std::nullopt;
    std::size_t offset = 0;
    std::uint16_t length = 0;
    const auto header = pfcp_core::decode_header(pdu, offset, length);
    if (!ctx.has_value() || !is_anchored(*ctx) || !ctx->contains(kISmfSitesKey) ||
        !header.has_value()) {
        return std::nullopt;
    }
    const auto dnai = ctx->at(kISmfSitesKey).front().get<std::string>();
    std::vector<std::uint8_t> nothing_to_do;
    pfcp_core::encode_ie(nothing_to_do,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    const bool first = d.peers->first_rules(*cp_seid);
    std::vector<smf::offload::N4Message> messages;
    if (header->message_type == pfcp_core::MessageType::SessionDeletionRequest) {
        if (first) {
            return nothing_to_do; // the I-SMF never got any
        }
        if (const auto last = d.peers->last_report(*cp_seid); last.has_value()) {
            return smf::offload::deletion_answer(*last); // it has ended there
        }
        messages = smf::offload::deletion_for_i_smf(dnai);
    } else {
        const auto from = pdu.begin() + static_cast<std::ptrdiff_t>(offset);
        auto rules = smf::offload::rules_for_i_smf({.node = g_pfcp_node_ipv4,
                                                    .cp_seid = *cp_seid,
                                                    .ue = ue_addresses_from(*ctx),
                                                    .dnai = dnai,
                                                    .first = first},
                                                   {from, from + length});
        if (!rules.has_value()) {
            spdlog::error("smf: rules for the I-SMF of smContextRef {}: {}", *ref, rules.error());
            return std::nullopt;
        }
        if (rules->empty()) {
            return nothing_to_do;
        }
        messages = std::move(*rules);
    }
    for (auto& message : messages) {
        message.sequence_number = d.pfcp_peer.allocate_sequence_number();
    }
    json update = sbi_gen::VsmfUpdateData{};
    update["requestIndication"] = sbi_gen::RequestIndication::NW_REQ_PDU_SES_MOD;
    const auto resp = d.peers->send(
        ctx->at(kPeerSmfKey), "/modify", update, "", {}, "Nsmf_PDUSession_Update", messages);
    if (!resp.has_value() || resp->status != 200) {
        spdlog::warn("smf: the I-SMF of smContextRef {} did not take the N4 information ({})",
                     *ref,
                     resp.has_value() ? std::to_string(resp->status) + " " + resp->body
                                      : resp.error());
        return std::nullopt;
    }
    const auto type = resp->headers.find("content-type");
    const auto answers = smf::offload::read_from(
        type == resp->headers.end() ? std::string{} : type->second, resp->body);
    auto out = answers.has_value() ? smf::offload::answer_of_i_smf(*answers) : std::nullopt;
    if (out.has_value()) {
        d.peers->expect_first_rules(*cp_seid, false);
    }
    return out;
}

// 5.2.2.8.2.11. The I-SMF: a usage report of its UPF to the anchor. True when the anchor has it.
bool usage_report_to_anchor(PeerSmfs& peers,
                            const json& peer,
                            const pfcp_core::Header& header,
                            const std::vector<std::uint8_t>& ies,
                            std::uint64_t anchor_seid) {
    json update = sbi_gen::HsmfUpdateData{};
    update["requestIndication"] = sbi_gen::RequestIndication::NW_REQ_PDU_SES_MOD;
    const auto told = peers.send(peer,
                                 "/modify",
                                 update,
                                 "",
                                 {},
                                 nullptr,
                                 {{.type = pfcp_core::MessageType::SessionReportRequest,
                                   .dnai = {},
                                   .seid = anchor_seid,
                                   .sequence_number = header.sequence_number,
                                   .ies = ies}});
    if (!told.has_value() || told->status != 200) {
        spdlog::warn("smf: the anchor SMF did not take a usage report ({}); the UPF repeats it",
                     told.has_value() ? std::to_string(told->status) : told.error());
        return false;
    }
    return true;
}

void answer_report(smf::PfcpPeer& pfcp_peer,
                   const pfcp_core::Header& request,
                   std::uint64_t up_seid,
                   const boost::asio::ip::udp::endpoint& to) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    pfcp_core::Header header;
    header.has_seid = true;
    header.seid = up_seid;
    header.message_type = pfcp_core::MessageType::SessionReportResponse;
    header.sequence_number = request.sequence_number;
    auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
    pdu.insert(pdu.end(), ies.begin(), ies.end());
    pfcp_peer.send_fire_and_forget(to, pdu);
}

// The anchor: that report, taken as one of its own UPFs. Its SEID is the session's, whatever the
// message says.
template <typename OnReport>
sbi_core::http2::Response usage_from_i_smf(const sbi_core::http2::Request& req,
                                           const json& stored,
                                           const OnReport& on_report) {
    const auto type = req.headers.find("content-type");
    const auto messages =
        smf::offload::read_from(type == req.headers.end() ? std::string{} : type->second, req.body);
    const auto fail = [](int status, const char* title, const char* cause) {
        return sbi_core::http2::Response::json(
            status,
            json{{"error", {{"status", status}, {"title", title}, {"cause", cause}}}}.dump());
    };
    if (!messages.has_value() || messages->size() != 1 ||
        messages->front().type != pfcp_core::MessageType::SessionReportRequest) {
        return fail(400, "Not one PFCP Session Report Request", "MANDATORY_IE_INCORRECT");
    }
    if (!stored.contains(kISmfSitesKey)) {
        return fail(403, "No local offloading in this session", "MODIFICATION_NOT_ALLOWED");
    }
    const auto& message = messages->front();
    const auto ies = smf::offload::report_of_i_smf(message.ies);
    if (!ies.has_value()) {
        return fail(400, "A usage report that cannot be read", "MANDATORY_IE_INCORRECT");
    }
    pfcp_core::Header header;
    header.has_seid = true;
    header.seid = stored.at("cpSeid").get<std::uint64_t>();
    header.message_type = message.type;
    header.sequence_number = message.sequence_number;
    bool taken = false;
    on_report(header, *ies, boost::asio::ip::udp::endpoint{}, [&taken] { taken = true; });
    if (!taken) {
        return fail(500, "The usage report was not taken", "SYSTEM_FAILURE");
    }
    return n4_response(smf::offload::answers_to(
        *messages, message.seid, 0, g_pfcp_node_ipv4, /*accepted=*/true, {}));
}

// TS 24.501 6.3.3.2 5GSM cause for a PCF-requested release. TS 29.512's SmPolicyAssociationRelease
// Cause has no mapping to a 5GSM cause in any spec read (README "3GPP specification gaps"):
// INSUFFICIENT_RES -> #26 "insufficient resources", everything else -> #36 "regular deactivation".
std::uint8_t sm_cause_for_pcf_release(const std::string& pcf_cause) {
    constexpr std::uint8_t kInsufficientResources = 26;
    constexpr std::uint8_t kRegularDeactivation = 36;
    return pcf_cause == "INSUFFICIENT_RES" ? kInsufficientResources : kRegularDeactivation;
}

int main() {
    const auto config = nf_config::load("smf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    g_upf_pfcp_port =
        nf_config::require<std::uint16_t>(config, "upf_pfcp_port", "SMF_UPF_PFCP_PORT");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    // ADR-0851: the home networks subscribers are recognised by, own and roaming partners'.
    const auto home_plmns =
        nf_config::optional<json>(config, "home_plmns", "SMF_HOME_PLMNS").value_or(json::array());
    for (const auto& plmn : home_plmns) {
        if (!plmn.is_object() || !plmn.contains("mcc") || !plmn.at("mcc").is_string() ||
            !plmn.contains("mnc") || !plmn.at("mnc").is_string()) {
            nf_config::fatal("smf: home_plmns needs entries with mcc and mnc");
        }
    }
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base_url =
        nf_config::require<std::string>(config, "nrf_base_url", "SMF_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "smf",
        nf_config::require<std::string>(config, "advertised_ipv4", "SMF_ADVERTISED_IPV4"),
        nrf_base_url);
    // ADR-0859: the SMF's own N4 endpoint. Where it listens and what it tells the UPF are separate
    // settings: behind a published port or on a host with several networks they differ.
    const auto pfcp_bind_address =
        nf_config::require<std::string>(config, "pfcp_bind_address", "SMF_PFCP_BIND_ADDRESS");
    const auto pfcp_bind_port =
        nf_config::require<std::uint16_t>(config, "pfcp_bind_port", "SMF_PFCP_BIND_PORT");
    boost::system::error_code pfcp_bind_ec;
    const auto pfcp_bind_ip = boost::asio::ip::make_address_v4(pfcp_bind_address, pfcp_bind_ec);
    if (pfcp_bind_ec) {
        nf_config::fatal("smf: pfcp_bind_address '" + pfcp_bind_address +
                         "' is not an IPv4 address");
    }
    const auto pfcp_node = sbi_core::resolve_advertised_ipv4(
        nf_config::require<std::string>(config, "pfcp_advertised_ipv4", "SMF_PFCP_ADVERTISED_IPV4"),
        nrf_base_url);
    if (!pfcp_node.has_value()) {
        nf_config::fatal("smf: pfcp_advertised_ipv4: " + pfcp_node.error());
    }
    g_pfcp_node_ipv4 = *pfcp_node;
    const auto self_base_url =
        nf_config::require<std::string>(config, "self_base_url", "SMF_SELF_BASE_URL");
    const auto pcf_base_url =
        nf_config::require<std::string>(config, "pcf_base_url", "SMF_PCF_BASE_URL");
    // ADR-0277: NSACF, for Network Slice Admission Control on the number of PDU sessions
    // (TS 23.501 §5.15.11, TS 23.502 §4.3.2.2.1).
    const auto nsacf_base_url =
        nf_config::require<std::string>(config, "nsacf_base_url", "SMF_NSACF_BASE_URL");
    const auto amf_base_url =
        nf_config::require<std::string>(config, "amf_base_url", "SMF_AMF_BASE_URL");
    const auto chf_base_url =
        nf_config::require<std::string>(config, "chf_base_url", "SMF_CHF_BASE_URL");

    sbi_core::init_logging("smf");
    sbi_core::init_tracing("smf");
    sbi_core::init_metrics(metrics_bind_address);

    // ADR-0873: what the SMF needs after a restart. Declared first: the stores below use it.
    nf_config::NfState state(
        nf_config::state_valkey(config, "SMF", "smf"),
        nf_config::optional<std::string>(config, "state_name", "SMF_STATE_NAME").value_or("smf"));
    g_next_cp_seid = state.first_id();
    const std::string smf_instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    spdlog::info("smf: starting, nfInstanceId={}", smf_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // ADR-0049 (quota-consumption-tracking turn), Stage 0: SMF's one persistent, bidirectional
    // PFCP peer -- replaces the old per-call ephemeral sockets so UPF can reach SMF directly for
    // an unsolicited Sx Session Report Request. Handler installed further down (ADR-0050 Stage 3),
    // once its own dependencies (a dedicated CHF client, CpSeidSessionStore) exist -- pfcp_peer
    // itself must be constructed first regardless, since the handler needs to capture it by
    // reference (see PfcpPeer's own two-phase-construction comment for why this can't be a
    // constructor parameter).
    smf::ToldMessages told_messages; // ADR-1048
    smf::PfcpPeer pfcp_peer(boost::asio::ip::udp::endpoint(pfcp_bind_ip, pfcp_bind_port));
    pfcp_peer.set_recovery_time_stamp(g_started_at);
    spdlog::info("smf: PFCP Node ID and CP F-SEID address {}", smf_node_address());

    // SMF's own client identity + token source for calling PCF -- separate http2::Client/
    // OAuth2Client from run_nrf_lifecycle's (which runs on its own thread; this one is only ever
    // touched from route handlers, which all run on ioc's single thread -- see
    // docs/DECISIONS.md ADR-0027, which established this exact pattern for AUSF calling UDM).
    sbi_core::http2::TlsConfig pcf_client_tls{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client pcf_client(std::move(pcf_client_tls));
    sbi_core::OAuth2Client pcf_oauth(
        pcf_client, nrf_base_url + "/oauth2/token", smf_instance_id, "npcf-smpolicycontrol", "PCF");

    // ADR-0277: SMF's own client for Nnsacf_NSAC, same one-client-per-peer pattern as PCF's above.
    sbi_core::http2::TlsConfig nsacf_client_tls{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client nsacf_client(std::move(nsacf_client_tls));
    sbi_core::OAuth2Client nsacf_oauth(
        nsacf_client, nrf_base_url + "/oauth2/token", smf_instance_id, "nnsacf-nsac", "NSACF");

    // ADR-0876: what the subscriber may have, from the UDM (N10), and changes to it.
    // ADR-1019: for the DNNs whose subscription has no user plane security policy.
    const auto up_security = config.value("up_security", json::array());
    for (const auto& one : up_security) {
        for (const char* name : {"integrity", "confidentiality"}) {
            const auto need = one.value(name, std::string{});
            if (need != "REQUIRED" && need != "PREFERRED" && need != "NOT_NEEDED") {
                nf_config::fatal(std::string("smf: up_security: ") + name +
                                 " must be REQUIRED, PREFERRED or NOT_NEEDED");
            }
        }
    }
    const auto session_admission =
        nf_config::optional<std::string>(config, "session_admission", "SMF_SESSION_ADMISSION")
            .value_or("all");
    if (session_admission != "subscription" && session_admission != "all") {
        nf_config::fatal("smf: session_admission must be \"subscription\" or \"all\", got \"" +
                         session_admission + "\"");
    }
    smf::SessionSubscriptions subscriptions(
        session_admission == "subscription"
            ? nf_config::require<std::string>(config, "udm_base_url", "SMF_UDM_BASE_URL")
            : std::string{},
        self_base_url + kSubscriptionChangeCallback,
        nrf_base_url,
        smf_instance_id,
        sbi_core::http2::TlsConfig{
            .cert_path = CERTS_DIR "/smf/cert.pem",
            .key_path = CERTS_DIR "/smf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
        });

    // SMF's own client identity + token source for calling AMF's Namf_Communication
    // N1N2MessageTransfer (TS29518_Namf_Communication.yaml) -- the real mechanism for delivering
    // the PDU Session Establishment Accept back to the UE (ADR-0038), same one-client-per-NF
    // pattern as pcf_client above.
    sbi_core::http2::TlsConfig amf_client_tls{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client amf_client(std::move(amf_client_tls));
    sbi_core::OAuth2Client amf_oauth(
        amf_client, nrf_base_url + "/oauth2/token", smf_instance_id, "namf-comm", "AMF");

    // SMF's own client identity + token source for calling CHF's Nchf_ConvergedCharging (N40,
    // ADR-0044) -- same one-client-per-NF pattern as pcf_client/amf_client above.
    sbi_core::http2::TlsConfig chf_client_tls{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client chf_client(std::move(chf_client_tls));
    sbi_core::OAuth2Client chf_oauth(chf_client,
                                     nrf_base_url + "/oauth2/token",
                                     smf_instance_id,
                                     "nchf-convergedcharging",
                                     "CHF");

    // ADR-0050 Stage 3: a SEPARATE, dedicated CHF client for the Session Report handler below --
    // that handler runs on PfcpPeer's own receive thread, not the HTTP/2 server's ioc thread that
    // `chf_client` above is only safe to touch from (same one-client-per-thread discipline this
    // file's own comments already document for pcf_client/amf_client/chf_client, and the same
    // reasoning Stage 0's ADR text already used for AMF's own NGAP-thread AUSF client).
    sbi_core::http2::TlsConfig chf_report_client_tls{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client chf_report_client(std::move(chf_report_client_tls));
    sbi_core::OAuth2Client chf_report_oauth(chf_report_client,
                                            nrf_base_url + "/oauth2/token",
                                            smf_instance_id,
                                            "nchf-convergedcharging",
                                            "CHF");

    // ADR-0050 Stage 3: resolves a real Session Report Request's header SEID back to the session
    // it belongs to -- populated by CreateSMContext's handler, read here.
    CpSeidSessionStore cp_seid_sessions(state.map("n4"));
    // ADR-0660: cp_seid -> smContextRef for every N4 session (cp_seid_sessions above holds only
    // the charged ones), so a Downlink Data Report finds its SM context.
    smf::dl_paging::SessionRefBySeid dl_refs;
    // Declared here, ahead of the Session Report handler, because ADR-0660's Downlink Data Report
    // branch reads it.
    smf::SmContextStore sm_contexts(state.map("contexts"), state.first_id());
    // ADR-0873: the sessions of the run before.
    const auto restored_sessions = sm_contexts.snapshot_with_refs();
    dl_refs.on_put([&told_messages](std::uint64_t cp_seid) { told_messages.is(cp_seid); });
    pfcp_peer.set_observer([&told_messages](pfcp_core::MessageType type,
                                            const std::vector<std::uint8_t>& ies,
                                            std::optional<std::uint64_t> cp_seid) {
        told_messages.message(type, ies, cp_seid);
    });
    smf::SlicePlaces slice_places(
        [&](const json& request) {
            return give_places_back_to_nsacf(nsacf_client, nsacf_oauth, nsacf_base_url, request);
        },
        state.map("slice-places"));
    for (const auto& [ref, stored] : restored_sessions) {
        if (stored.contains("supi") && !is_passed_on(stored)) {
            slice_places.take(smf::SlicePlaces::place_of(stored));
        }
        if (stored.contains("cpSeid")) {
            dl_refs.put(stored.at("cpSeid").get<std::uint64_t>(), ref);
        }
    }
    // ADR-0660: the Downlink Data Report's N1N2MessageTransfer runs on its own thread off
    // PfcpPeer's receive thread, so it gets its own AMF client (the same one-client-per-thread rule
    // as chf_report_client above).
    sbi_core::http2::TlsConfig amf_report_client_tls{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client amf_report_client(std::move(amf_report_client_tls));
    sbi_core::OAuth2Client amf_report_oauth(
        amf_report_client, nrf_base_url + "/oauth2/token", smf_instance_id, "namf-comm", "AMF");
    // Pending-items cleanup turn: the real, single per-ChargingDataRef invocation-sequence
    // counter, shared by Create/Update/Release -- see its own class comment.
    smf::ChargingSessions charging_sessions(state.map("charging"));
    g_charging_sessions = &charging_sessions;
    // N47 (ADR-0919): the CHFs of the partner networks.
    sbi_core::roaming::Settings partner_networks;
    try {
        partner_networks = smf::roaming::partner_settings(config);
    } catch (const std::exception& e) {
        nf_config::fatal("smf: " + std::string(e.what()));
    }
    sbi_core::http2::Client partner_http(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    smf::roaming::HomeChfs home_chfs{
        .networks = partner_networks,
        .client = sbi_core::roaming::PartnerClient(
            partner_networks,
            {.token_endpoint = nrf_base_url + "/oauth2/token",
             .nf_instance_id = smf_instance_id,
             .nf_type = "SMF",
             .target_nf_type = "CHF",
             .scope = "nchf-convergedcharging"},
            [&partner_http](const auto& request) { return partner_http.send(request); })};
    g_home_chfs = &home_chfs;
    // ADR-0963: a client of its own, for its own thread.
    sbi_core::http2::Client chf_again_client(
        sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/smf/cert.pem",
                                   .key_path = CERTS_DIR "/smf/key.pem",
                                   .ca_path = CERTS_DIR "/ca/ca.crt"});
    sbi_core::OAuth2Client chf_again_oauth(chf_again_client,
                                           nrf_base_url + "/oauth2/token",
                                           smf_instance_id,
                                           "nchf-convergedcharging",
                                           "CHF");
    smf::ChfRequests chf_requests(
        [&](const std::string& key,
            const smf::ChfRequests::Request& request) -> std::optional<smf::ChfRequests::Answer> {
            auto body = request.body;
            body["retransmissionIndicator"] = true;
            const auto response = send_to_chf(chf_again_client,
                                              chf_again_oauth,
                                              chf_base_url,
                                              request.network,
                                              request.path,
                                              body,
                                              key);
            if (!response.has_value()) {
                return std::nullopt;
            }
            smf::ChfRequests::Answer answer{.status = static_cast<int>(response->status),
                                            .ref = {}};
            if (const auto at = response->headers.find("location"); at != response->headers.end()) {
                answer.ref = at->second.substr(at->second.find_last_of('/') + 1);
            }
            return answer;
        },
        state.map("chf-requests"));
    g_chf_requests = &chf_requests;
    // N16 and N16a (ADR-0922): the other SMFs. Those of another network reach this one by a name
    // that their SEPP can send to this network's.
    const std::string inter_plmn_api_root = [&] {
        auto root = config.value("inter_plmn_api_root", std::string{});
        return root.empty() ? std::string(self_base_url) : root;
    }();
    PeerSmfs peer_smfs(partner_networks,
                       {.token_endpoint = nrf_base_url + "/oauth2/token",
                        .nf_instance_id = smf_instance_id,
                        .nf_type = "SMF",
                        .target_nf_type = "SMF",
                        .scope = "nsmf-pdusession"},
                       partner_http);
    // ADR-0668: N40 work for usage reports, in order per ChargingDataRef, parallel across them.
    // Each worker waits for the CHF's answer before its next Update, so throughput is at most
    // workers / CHF latency: the 10M-CDR run measured ~6 Updates/s with 8 workers. Configuration
    // (config/smf.json `charging_update_workers`, `charging_update_queue_bound`), resource limits
    // rather than 3GPP values.
    const auto charging_update_workers =
        std::clamp(config.value("charging_update_workers", 64), 1, 1024);
    const auto charging_update_queue_bound =
        std::max(config.value("charging_update_queue_bound", 65536), 1);
    // ADR-0668: an Update that gets no answer is retried with the same invocationSequenceNumber,
    // `charging_update_retries` times with doubling backoff from 500 ms (config/smf.json).
    const int charging_update_retries =
        std::clamp(config.value("charging_update_retries", 3), 0, 10);
    // ADR-0826: a session the CHF grants nothing to goes on and reports its usage, with a new
    // request for quota, every this many octets. Configuration, not a 3GPP value: smaller resumes
    // charging sooner, larger spares the CHF.
    const auto no_grant_report_octets =
        config.value("no_grant_report_octets", std::uint64_t{1'000'000});
    if (no_grant_report_octets == 0) {
        spdlog::critical("smf: FATAL: no_grant_report_octets must be above 0 -- exiting");
        return 1;
    }
    // ADR-0806 with ADR-0826: the same for a URR that measures duration, in seconds.
    const auto no_grant_report_seconds = config.value("no_grant_report_seconds", std::uint32_t{60});
    if (no_grant_report_seconds == 0) {
        spdlog::critical("smf: FATAL: no_grant_report_seconds must be above 0 -- exiting");
        return 1;
    }
    // ADR-0830: the Default Termination Action of TS 32.255 5.2.1.8, the operator's choice.
    // ADR-0891: no data beyond what the CHF granted. The packets of a service it refuses are
    // dropped, and there is no setting for anything else.
    if (nf_config::optional<std::string>(config, "no_quota_action", "SMF_NO_QUOTA_ACTION")
            .value_or("drop") != "drop") {
        spdlog::warn("smf: no_quota_action is not used any more: packets without quota are always "
                     "dropped");
    }
    const std::chrono::seconds no_quota_retry(
        nf_config::optional<int>(config, "no_quota_retry_seconds", "SMF_NO_QUOTA_RETRY_SECONDS")
            .value_or(60));
    const std::chrono::seconds charging_retry(
        nf_config::optional<int>(config, "charging_retry_seconds", "SMF_CHARGING_RETRY_SECONDS")
            .value_or(5));
    smf::usage::threshold_percent =
        nf_config::optional<std::uint32_t>(
            config, "quota_threshold_percent", "SMF_QUOTA_THRESHOLD_PERCENT")
            .value_or(80);
    if (smf::usage::threshold_percent < 1 || smf::usage::threshold_percent > 100) {
        spdlog::critical("smf: FATAL: quota_threshold_percent must be 1 to 100 -- exiting");
        return 1;
    }
    // ADR-1036: from the next grant on.
    const auto live_threshold =
        nf_config::on_change({"quota_threshold_percent"}, [](const nlohmann::json& settings) {
            const auto percent = settings.value("quota_threshold_percent", std::uint32_t{80});
            if (percent < 1 || percent > 100) {
                throw std::runtime_error("quota_threshold_percent must be 1 to 100");
            }
            smf::usage::threshold_percent = percent;
        });
    if (no_quota_retry.count() <= 0 || charging_retry.count() <= 0) {
        spdlog::critical("smf: FATAL: no_quota_retry_seconds and charging_retry_seconds must be "
                         "above 0 -- exiting");
        return 1;
    }
    // ADR-0891: false only for a network without a CHF: its sessions have no quota and are not
    // charged. With true a session that no CHF answers for is refused.
    const bool charging_enabled =
        nf_config::optional<bool>(config, "charging_enabled", "SMF_CHARGING_ENABLED")
            .value_or(true);
    if (!charging_enabled) {
        spdlog::warn("smf: charging_enabled is false: PDU sessions are not charged and have no "
                     "quota");
    }
    smf::no_quota::ReportRetries report_retries;
    smf::no_quota::BlockedFlows blocked_flows(state.map("blocked"));
    // ADR-0803 (ADR-0793 option B, stage 1): what the UPF's Usage Reports carry, and so what the
    // SMF forwards and how it re-arms the URR. Must match the UPF's usage_reporting_mode, and may
    // only be switched together with the CHF settlement change (ADR-0793 stage 2).
    const auto usage_reporting_mode_text =
        nf_config::optional<std::string>(config, "usage_reporting_mode", "SMF_USAGE_REPORTING_MODE")
            .value_or("cumulative");
    const auto parsed_usage_reporting_mode =
        smf::usage::parse_reporting_mode(usage_reporting_mode_text);
    if (!parsed_usage_reporting_mode.has_value()) {
        spdlog::critical("smf: FATAL: usage_reporting_mode \"{}\" is neither \"cumulative\" nor "
                         "\"since_last_report\" -- exiting",
                         usage_reporting_mode_text);
        return 1;
    }
    const smf::usage::ReportingMode usage_reporting_mode = *parsed_usage_reporting_mode;
    spdlog::info("smf: usage reporting mode {}", usage_reporting_mode_text);
    // ADR-0806: the Inactivity Detection Time (TS 29.244 8.2.18, seconds) of a URR that measures
    // duration. 0 sends none, and the UPF then measures the time continuously from the first
    // packet. Must be a whole number of seconds from 0 to 86400.
    {
        const auto idt = config.value("usage_inactivity_detection_time_s", 2LL);
        if (idt < 0 || idt > 86400) {
            spdlog::critical("smf: FATAL: usage_inactivity_detection_time_s {} is not from 0 to "
                             "86400",
                             idt);
            return 1;
        }
        g_usage_inactivity_detection_s = static_cast<std::uint32_t>(idt);
        spdlog::info("smf: Inactivity Detection Time for duration measurement {} s",
                     g_usage_inactivity_detection_s);
    }
    smf::ChargingUpdateQueue charging_update_queue(
        static_cast<std::size_t>(charging_update_workers),
        static_cast<std::size_t>(charging_update_queue_bound));
    spdlog::info("smf: charging update queue: {} workers, at most {} queued reports each",
                 charging_update_workers,
                 charging_update_queue_bound);

    // ADR-0789: Downlink Data Reports (ADR-0660) run on a second ChargingUpdateQueue, keyed by the
    // report's CP-SEID, instead of a detached thread each: in order per session, in parallel across
    // sessions, bounded, and joined when main() returns. Declared after everything the tasks use
    // (pfcp_peer, dl_refs, sm_contexts, the AMF client), so it is joined before those go. The class
    // drains its queue when destroyed; a DL report is not worth holding SIGTERM for, so each task
    // first checks dl_reports_stopping (set by the shutdown signal) and returns at once: on stop
    // the queued reports are dropped and only the one in flight finishes. A full queue drops the
    // report (error log and smf_dl_data_reports_dropped_total). Configuration (config/smf.json
    // `dl_report_workers`, `dl_report_queue_bound`), resource limits rather than 3GPP values.
    const auto dl_report_workers = std::clamp(config.value("dl_report_workers", 16), 1, 1024);
    const auto dl_report_queue_bound = std::max(config.value("dl_report_queue_bound", 1024), 1);
    smf::ChargingUpdateQueue dl_report_queue(static_cast<std::size_t>(dl_report_workers),
                                             static_cast<std::size_t>(dl_report_queue_bound));
    std::atomic<bool> dl_reports_stopping{false};
    sbi_core::on_shutdown_signal([&dl_reports_stopping] { dl_reports_stopping.store(true); });
    auto dl_reports_dropped_counter = sbi_core::get_meter("smf")->CreateUInt64Counter(
        "smf_dl_data_reports_dropped_total",
        "Downlink Data Reports not acted on because the DL report queue was full (ADR-0789)");
    spdlog::info("smf: downlink data report queue: {} workers, at most {} queued reports each",
                 dl_report_workers,
                 dl_report_queue_bound);

    // One Usage Report: the Update at the CHF, and the URR armed again. False: no answer. Runs on
    // charging_update_queue.
    const auto charge_report = [&pfcp_peer,
                                &chf_report_client,
                                &chf_report_oauth,
                                &chf_base_url,
                                &smf_instance_id,
                                &charging_sessions,
                                usage_reporting_mode,
                                no_grant_report_octets,
                                no_grant_report_seconds,
                                no_quota_retry,
                                &blocked_flows](std::uint64_t cp_seid,
                                                const CpSeidSessionInfo& info,
                                                std::int64_t report_rating_group,
                                                const smf::UsageFigure& report,
                                                int retries) {
        const std::uint32_t report_urr = report.urr_id;
        const std::uint32_t ur_seqn_value = report.ur_seqn;
        const std::uint64_t used_volume_value = report.total_volume_octets;
        const std::optional<std::uint32_t> used_time = report.duration_s;
        // ADR-0803: since-last-report, an earlier interval no CHF request carried rides on this
        // Update (the session URR only; an SDF URR's interval stays with its own rating group's
        // next report). ADR-0806: the same for the seconds.
        const bool carries = usage_reporting_mode == smf::usage::ReportingMode::SinceLastReport &&
                             report_urr == kUrrId;
        const auto update = charging_sessions.begin_update(info.charging_data_ref, report, carries);
        if (!update.has_value()) {
            spdlog::warn("smf: usage report UR-SEQN {} for ChargingDataRef={} came after its "
                         "Release",
                         ur_seqn_value,
                         info.charging_data_ref);
            return true;
        }
        const bool time_only = info.time_only_urrs.contains(report_urr);
        std::optional<ChargingDataUpdateResult> update_result;
        bool may_have_arrived = update->repeated;
        for (int attempt = 0; attempt <= retries; ++attempt) {
            if (attempt > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(500) * (1 << (attempt - 1)));
            }
            update_result =
                perform_n40_charging_data_update(chf_report_client,
                                                 chf_report_oauth,
                                                 chf_base_url,
                                                 smf_instance_id,
                                                 info.supi,
                                                 info.charging_data_ref,
                                                 update->invocation,
                                                 report_rating_group,
                                                 static_cast<std::int64_t>(ur_seqn_value),
                                                 update->octets,
                                                 info.pdu_charging,
                                                 /*retransmission=*/update->repeated || attempt > 0,
                                                 /*rating_group_ended=*/false,
                                                 update->seconds,
                                                 &may_have_arrived);
            if (update_result.has_value()) {
                break;
            }
        }
        if (!update_result.has_value()) {
            // ADR-0891: the UPF's quota stays as it is. What is left of the last grant can still be
            // used, then the UPF stops the packets. Until the CHF answers, no new one.
            spdlog::error("smf: Nchf_ConvergedCharging_Update for ChargingDataRef={} failed after "
                          "{} attempt(s); it is sent again later, and the session gets no new "
                          "quota until then",
                          info.charging_data_ref,
                          retries + 1);
            charging_sessions.try_again(info.charging_data_ref, report, may_have_arrived);
            return false;
        }
        if (usage_reporting_mode == smf::usage::ReportingMode::SinceLastReport &&
            charging_sessions.has_later(info.charging_data_ref, report)) {
            // The UPF counts from its later report on. That one's answer arms the URR again.
            charging_sessions.charged(info.charging_data_ref, report);
            return true;
        }
        if (!update_result->granted_total_volume_octets.has_value() &&
            !update_result->granted_time_s.has_value()) {
            if (smf::no_quota::is_refusal(update_result->result_code)) {
                spdlog::warn("smf: the CHF granted nothing for ChargingDataRef={} (resultCode {}); "
                             "the packets are dropped until it does",
                             info.charging_data_ref,
                             update_result->result_code.empty() ? "absent"
                                                                : update_result->result_code);
                set_flow_gate(pfcp_peer, info, report_urr, /*closed=*/true);
                blocked_flows.block({cp_seid, report_urr, used_volume_value},
                                    std::chrono::steady_clock::now() + no_quota_retry);
                charging_sessions.charged(info.charging_data_ref, report);
                return true;
            }
            // Authorized without units: the UPF has latched this crossing (ADR-0826), and reports
            // again after the step. A time-only URR gets no volume limits (ADR-0806).
            const auto rearm =
                smf::usage::rearm_after_grant(usage_reporting_mode,
                                              used_volume_value,
                                              smf::usage::without_limit(no_grant_report_octets));
            std::optional<smf::usage::TimeRearm> time_rearm;
            if (used_time.has_value()) {
                time_rearm = smf::usage::rearm_time_without_limit(
                    usage_reporting_mode, *used_time, no_grant_report_seconds);
            }
            perform_n4_session_modification_update_urr(pfcp_peer,
                                                       info.upf_ip,
                                                       info.up_seid,
                                                       report_urr,
                                                       rearm.volume_threshold,
                                                       rearm.volume_quota,
                                                       time_rearm,
                                                       /*include_volume=*/!time_only);
            charging_sessions.charged(info.charging_data_ref, report);
            return true;
        }
        // ADR-0050 Stage 5: the new Volume Threshold/Volume Quota are computed relative to
        // this report's own real cumulative Volume Measurement -- the same technique TS
        // 29.244 §5.2.2.2.1 NOTE 3 itself describes for online charging -- rather than
        // resetting to a fresh small window, and the same ratio Stage 1's Create
        // URR already uses. The next crossing is where the newly re-authorized budget
        // itself runs out, not an arbitrary new baseline.
        // ADR-0803: since-last-report, the values are relative to the UP function's reset
        // count (TS 29.244 5.2.2.3.1), not above a running total.
        // ADR-0806: the time grant re-arms the Time Threshold/Quota the same way, relative
        // to the report's Duration Measurement. A time grant for a URR that does not
        // measure duration (no Duration Measurement in its report) cannot be armed here
        // and is logged.
        const auto rearm =
            smf::usage::rearm_after_grant(usage_reporting_mode,
                                          used_volume_value,
                                          update_result->granted_total_volume_octets.value_or(0));
        std::optional<smf::usage::TimeRearm> time_rearm;
        if (update_result->granted_time_s.has_value()) {
            if (used_time.has_value()) {
                time_rearm = smf::usage::rearm_time_after_grant(
                    usage_reporting_mode, *used_time, *update_result->granted_time_s);
            } else {
                spdlog::warn("smf: CHF granted {} s for URR {} (ChargingDataRef={}), "
                             "which does not measure duration; the time grant is not "
                             "installed on the UPF",
                             *update_result->granted_time_s,
                             report_urr,
                             info.charging_data_ref);
            }
        }
        const bool volume_granted = update_result->granted_total_volume_octets.has_value();
        if (!volume_granted && !time_rearm.has_value()) {
            charging_sessions.charged(info.charging_data_ref, report);
            return true;
        }
        perform_n4_session_modification_update_urr(pfcp_peer,
                                                   info.upf_ip,
                                                   info.up_seid,
                                                   report_urr,
                                                   rearm.volume_threshold,
                                                   rearm.volume_quota,
                                                   time_rearm,
                                                   /*include_volume=*/volume_granted);
        // Not before the URR is armed again: without this a restart here would leave the session
        // unmeasured (ADR-0873).
        charging_sessions.charged(info.charging_data_ref, report);
        // A report that was under way when the gate closed.
        if (blocked_flows.contains(cp_seid, report_urr) &&
            set_flow_gate(pfcp_peer, info, report_urr, /*closed=*/false)) {
            blocked_flows.unblock(cp_seid, report_urr);
        }
        return true;
    };

    // ADR-0891: every usage report of one session that the CHF does not have yet, in their order;
    // also those that a restart interrupted (ADR-0873). When one gets no answer, it and the later
    // ones wait. Runs on charging_update_queue.
    const auto charge_reports = [charge_report,
                                 &cp_seid_sessions,
                                 &charging_sessions,
                                 &report_retries,
                                 charging_update_retries,
                                 charging_retry](const std::string& ref) {
        for (const auto& [_, cp_seid, report] : charging_sessions.unfinished(ref)) {
            const auto info = cp_seid_sessions.get(cp_seid);
            const auto rating_group = info.has_value() ? info->urr_rating_groups.find(report.urr_id)
                                                       : decltype(info->urr_rating_groups.end()){};
            if (!info.has_value() || rating_group == info->urr_rating_groups.end()) {
                charging_sessions.not_charged(ref, report, /*carry=*/true);
                continue;
            }
            const int retries = report_retries.contains(ref) ? 0 : charging_update_retries;
            if (!charge_report(cp_seid, *info, rating_group->second, report, retries)) {
                report_retries.at(ref, std::chrono::steady_clock::now() + charging_retry);
                return;
            }
        }
        report_retries.done(ref);
    };

    // ADR-0050 Stage 3/5: the real handler. Decodes the real Usage Report content, looks the
    // session up, calls a real Nchf_ConvergedCharging_Update, and (Stage 5) if CHF re-authorized a
    // fresh grant, pushes it to UPF via a real Session Modification Request. Acks the Sx Session
    // Report Request immediately, before any of that -- PFCP acknowledgment is a different
    // protocol layer from the SBI/N40 work below.
    //
    // ADR-0050 Stage 5's real, load-bearing constraint: the CHF call and the Session Modification
    // call are both real, blocking network round-trips, and this handler itself runs synchronously
    // on PfcpPeer's own receive thread (see pfcp_peer.cpp's receive_loop -- the handler is invoked
    // in-line, not on a separate dispatch thread). Session Modification's response can only ever be
    // delivered BY that same receive thread; calling send_request_and_await_response for it
    // directly from here would deadlock the thread against itself. Both calls are therefore handed
    // off to a worker: usage reports to charging_update_queue (ADR-0668), Downlink Data Reports to
    // dl_report_queue (ADR-0789). The references they capture are main()'s locals declared before
    // those queues, so they outlive the queues' joins when main() returns after SIGTERM (ADR-0353).
    using ReportHandler = std::function<void(const pfcp_core::Header&,
                                             const std::vector<std::uint8_t>&,
                                             const boost::asio::ip::udp::endpoint&,
                                             const std::function<void()>&)>;
    // The last argument answers a report that did not come from a UPF (ADR-0924).
    const ReportHandler on_session_report = [&pfcp_peer,
                                             &cp_seid_sessions,
                                             &dl_refs,
                                             &sm_contexts,
                                             &amf_report_client,
                                             &amf_report_oauth,
                                             &amf_base_url,
                                             &self_base_url,
                                             &charging_update_queue,
                                             &dl_report_queue,
                                             &dl_reports_stopping,
                                             &dl_reports_dropped_counter,
                                             &charging_sessions,
                                             &report_retries,
                                             &peer_smfs,
                                             charge_reports,
                                             usage_reporting_mode](
                                                const pfcp_core::Header& header,
                                                const std::vector<std::uint8_t>& ie_bytes,
                                                const boost::asio::ip::udp::endpoint& sender,
                                                const std::function<void()>& answer) {
        spdlog::info("smf: received real Sx Session Report Request from {} (seq={})",
                     sender.address().to_string(),
                     header.sequence_number);

        // TS 29.244 7.2.2.4: an answer carries the SEID that its receiver chose, and 0 when the
        // SMF has no such session.
        const auto up_seid_of = [&](std::uint64_t cp_seid) -> std::uint64_t {
            if (const auto info = cp_seid_sessions.get(cp_seid); info.has_value()) {
                return info->up_seid;
            }
            const auto ref = dl_refs.get(cp_seid);
            const auto ctx = ref.has_value() ? sm_contexts.get(*ref) : std::nullopt;
            return ctx.has_value() ? ctx->value("upSeid", std::uint64_t{0}) : 0;
        };
        // The UPF repeats a report until it has this answer, so a usage report is kept first.
        const auto acknowledge = [&] {
            if (answer) {
                answer();
                return;
            }
            std::vector<std::uint8_t> ack_ies;
            pfcp_core::encode_ie(ack_ies,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                                 pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
            pfcp_core::Header ack_header;
            ack_header.has_seid = true;
            ack_header.seid = up_seid_of(header.seid);
            ack_header.message_type = pfcp_core::MessageType::SessionReportResponse;
            ack_header.sequence_number = header.sequence_number;
            auto ack_pdu =
                pfcp_core::encode_header(ack_header, static_cast<std::uint16_t>(ack_ies.size()));
            ack_pdu.insert(ack_pdu.end(), ack_ies.begin(), ack_ies.end());
            pfcp_peer.send_fire_and_forget(sender, ack_pdu);
        };

        // Decoding is fast/non-blocking -- safe to keep inline. Only the real network I/O
        // below is handed off.
        const auto ies = pfcp_core::decode_ies(ie_bytes);
        const auto* report_type_ie =
            ies.has_value() ? pfcp_core::find_ie(
                                  *ies, static_cast<std::uint16_t>(pfcp_core::IeType::ReportType))
                            : nullptr;
        const auto* usage_report_ie =
            ies.has_value() ? pfcp_core::find_ie(
                                  *ies, static_cast<std::uint16_t>(pfcp_core::IeType::UsageReport))
                            : nullptr;
        // ADR-0660, TS 23.502 4.2.3.3 steps 2a-3c: a Downlink Data Report. Step 2b, the ack, went
        // out above. The N1N2MessageTransfer and any N4 Session Modification are blocking round
        // trips, so they run on dl_report_queue (ADR-0789; the same deadlock rule as the usage
        // branch).
        const bool has_downlink_data_report =
            smf::dl_paging::downlink_data_report_pdr_ids(ie_bytes).has_value();
        if (has_downlink_data_report) {
            acknowledge();
            const bool dl_queued = dl_report_queue.enqueue(
                std::to_string(header.seid),
                [&pfcp_peer,
                 &dl_refs,
                 &sm_contexts,
                 &amf_report_client,
                 &amf_report_oauth,
                 &amf_base_url,
                 &self_base_url,
                 &dl_reports_stopping,
                 cp_seid = header.seid]() {
                    if (dl_reports_stopping.load()) {
                        return; // ADR-0789: shutting down -- a queued report is dropped
                    }
                    using smf::dl_paging::AmfAnswer;
                    using smf::dl_paging::Decision;
                    const auto ref = dl_refs.get(cp_seid);
                    auto ctx = ref.has_value() ? sm_contexts.get(*ref) : std::nullopt;
                    if (!ctx.has_value()) {
                        spdlog::warn("smf: Downlink Data Report for unknown SEID {:#x} -- ignored",
                                     cp_seid);
                        return;
                    }
                    const auto decision = smf::dl_paging::decide(*ctx);
                    if (decision != Decision::kNotifyAmf) {
                        spdlog::info("smf: Downlink Data Report for smContextRef {}: no "
                                     "N1N2MessageTransfer ({})",
                                     *ref,
                                     decision == Decision::kAlreadyPaging ? "AMF already paging"
                                     : decision == Decision::kUeUnreachable
                                         ? "UE unreachable"
                                         : "user plane not deactivated");
                        return;
                    }
                    const auto n2_bytes = setup_request_transfer_from(*ctx);
                    if (n2_bytes.empty()) {
                        spdlog::warn("smf: Downlink Data Report for smContextRef {}: no UPF N3 "
                                     "F-TEID on record, no N2 SM information to send",
                                     *ref);
                        return;
                    }
                    (*ctx)[smf::dl_paging::kPagingPendingKey] = true;
                    sm_contexts.update(*ref, *ctx);
                    const auto answer = request_paging_via_amf(amf_report_client,
                                                               amf_report_oauth,
                                                               amf_base_url,
                                                               self_base_url,
                                                               *ref,
                                                               *ctx,
                                                               n2_bytes);
                    auto now = sm_contexts.get(*ref);
                    if (!now.has_value()) {
                        return;
                    }
                    switch (answer) {
                        case AmfAnswer::kAccepted:
                            spdlog::info(
                                "smf: downlink data for smContextRef {}: the AMF is reaching "
                                "the UE",
                                *ref);
                            return;
                        case AmfAnswer::kUnreachable:
                            // Step 3c: stop buffering and discard the buffered data.
                            (*now)[smf::dl_paging::kPagingPendingKey] = false;
                            (*now)[smf::dl_paging::kUeUnreachableKey] = true;
                            sm_contexts.update(*ref, *now);
                            if (!send_n4_modification(
                                    pfcp_peer,
                                    *now,
                                    smf::dl_paging::build_discard_ies(),
                                    "Session Modification (UE unreachable, discard)")) {
                                spdlog::warn(
                                    "smf: UPF did not accept discarding the buffered data for "
                                    "smContextRef {}",
                                    *ref);
                            }
                            return;
                        case AmfAnswer::kTemporary:
                        case AmfAnswer::kFailed:
                            (*now)[smf::dl_paging::kPagingPendingKey] = false;
                            sm_contexts.update(*ref, *now);
                            spdlog::warn(
                                "smf: downlink-data N1N2MessageTransfer for smContextRef {} "
                                "not accepted; buffering stays on",
                                *ref);
                            return;
                    }
                });
            if (!dl_queued && dl_reports_stopping.load()) {
                spdlog::info("smf: stopping, Downlink Data Report for SEID {:#x} not acted on",
                             header.seid);
            } else if (!dl_queued) {
                dl_reports_dropped_counter->Add(1);
                spdlog::error("smf: downlink data report queue full, Downlink Data Report for "
                              "SEID {:#x} not acted on (no N1N2MessageTransfer)",
                              header.seid);
            }
        }
        if (report_type_ie == nullptr ||
            !pfcp_core::decode_report_type_has_usage_report(report_type_ie->value) ||
            usage_report_ie == nullptr) {
            if (has_downlink_data_report) {
                return;
            }
            acknowledge();
            spdlog::warn("smf: Sx Session Report Request from {} has no real Usage Report "
                         "content, no CHF Update call",
                         sender.address().to_string());
            return;
        }
        // ADR-0924: the usage of what leaves at this I-SMF's uplink classifier is the anchor's to
        // charge. The UPF has its answer when the anchor has the report, and repeats it until then.
        if (const auto ref = dl_refs.get(header.seid); ref.has_value() && !answer) {
            if (const auto ctx = sm_contexts.get(*ref);
                ctx.has_value() && ctx->contains(kOffloadedForSeidKey)) {
                peer_smfs.post(*ref,
                               [&,
                                peer = ctx->at(kPeerSmfKey),
                                header,
                                ie_bytes,
                                sender,
                                anchor_seid = ctx->at(kOffloadedForSeidKey).get<std::uint64_t>(),
                                up_seid = ctx->value("upSeid", std::uint64_t{0})] {
                                   if (usage_report_to_anchor(
                                           peer_smfs, peer, header, ie_bytes, anchor_seid)) {
                                       answer_report(pfcp_peer, header, up_seid, sender);
                                   }
                               });
                return;
            }
        }
        const auto usage_ies = pfcp_core::decode_ies(usage_report_ie->value);
        const auto* urr_id_ie =
            usage_ies.has_value()
                ? pfcp_core::find_ie(*usage_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::UrrId))
                : nullptr;
        const auto* ur_seqn_ie =
            usage_ies.has_value()
                ? pfcp_core::find_ie(*usage_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::UrSeqn))
                : nullptr;
        const auto* volume_ie =
            usage_ies.has_value()
                ? pfcp_core::find_ie(
                      *usage_ies, static_cast<std::uint16_t>(pfcp_core::IeType::VolumeMeasurement))
                : nullptr;
        const auto ur_seqn =
            ur_seqn_ie != nullptr ? pfcp_core::decode_ur_seqn(ur_seqn_ie->value) : std::nullopt;
        const auto used_volume =
            volume_ie != nullptr ? pfcp_core::decode_volume_total(volume_ie->value) : std::nullopt;
        // ADR-0806: Duration Measurement (Table 7.5.8.3-1), present when the URR measures
        // duration; sent to the CHF as UsedUnitContainer.time.
        const auto* duration_ie =
            usage_ies.has_value() ? pfcp_core::find_ie(*usage_ies,
                                                       static_cast<std::uint16_t>(
                                                           pfcp_core::IeType::DurationMeasurement))
                                  : nullptr;
        const std::optional<std::uint32_t> used_time =
            duration_ie != nullptr ? pfcp_core::decode_seconds(duration_ie->value) : std::nullopt;
        // URR ID itself is decoded (urr_id_ie) only to confirm the report is well-formed -- this
        // build's Update call reports usage against the session's one fixed rating group
        // (kDefaultRatingGroup, same simplification Create already carries), not a per-URR-ID
        // rating group lookup that doesn't exist in this codebase.
        if (urr_id_ie == nullptr || !ur_seqn.has_value() || !used_volume.has_value()) {
            acknowledge();
            spdlog::warn("smf: Sx Session Report Request from {} has a malformed Usage Report, "
                         "no CHF Update call",
                         sender.address().to_string());
            return;
        }
        const auto session = cp_seid_sessions.get(header.seid);
        if (!session.has_value()) {
            acknowledge();
            spdlog::warn("smf: Sx Session Report Request references unknown SEID {:#x}, no CHF "
                         "Update call",
                         header.seid);
            return;
        }
        const CpSeidSessionInfo info = *session;
        const std::uint32_t ur_seqn_value = *ur_seqn;
        const std::uint64_t used_volume_value = *used_volume;
        // ADR-0745: the report's URR names the rating group it is charged to.
        const auto report_urr_id = pfcp_core::decode_urr_id(urr_id_ie->value);
        if (!report_urr_id.has_value() || !info.urr_rating_groups.contains(*report_urr_id)) {
            acknowledge();
            spdlog::warn("smf: Usage Report for URR {} on SEID {:#x} matches no rating group of "
                         "the session, no CHF Update call",
                         report_urr_id.value_or(0),
                         header.seid);
            return;
        }
        const smf::UsageFigure report{.ur_seqn = ur_seqn_value,
                                      .total_volume_octets = used_volume_value,
                                      .urr_id = *report_urr_id,
                                      .rating_group = std::nullopt,
                                      .duration_s = used_time};
        const bool is_new =
            charging_sessions.accept(info.charging_data_ref,
                                     header.seid,
                                     report,
                                     usage_reporting_mode == smf::usage::ReportingMode::Cumulative);
        acknowledge();
        if (!is_new) {
            spdlog::info("smf: usage report UR-SEQN {} of SEID {:#x} is a repetition, or its "
                         "session has ended",
                         ur_seqn_value,
                         header.seid);
            return;
        }

        // ADR-0668: queued per ChargingDataRef instead of a detached thread per report, so this
        // session's Updates are sent, numbered and answered in order. The invocationSequenceNumber
        // is allocated when the Update is actually sent.
        const bool queued = charging_update_queue.enqueue(
            info.charging_data_ref,
            [charge_reports, ref = info.charging_data_ref] { charge_reports(ref); });
        if (!queued) {
            spdlog::error("smf: charging update queue full, usage report UR-SEQN {} for "
                          "ChargingDataRef={} is sent to the CHF later",
                          ur_seqn_value,
                          info.charging_data_ref);
            report_retries.at(info.charging_data_ref, std::chrono::steady_clock::now());
        }
    };
    pfcp_peer.set_session_report_handler(
        [&on_session_report](const auto& header, const auto& ie_bytes, const auto& sender) {
            on_session_report(header, ie_bytes, sender, nullptr);
        });

    // ADR-0830: a blocked flow sends no packets, so no usage report asks for quota again. This
    // does, every no_quota_retry_seconds, on the session's own charging queue.
    const auto request_quota = [&](const smf::no_quota::BlockedFlows::Flow& flow) {
        const auto info = cp_seid_sessions.get(flow.cp_seid);
        if (!info.has_value()) {
            blocked_flows.forget_session(flow.cp_seid);
            return;
        }
        if (!blocked_flows.contains(flow.cp_seid, flow.urr_id) ||
            report_retries.contains(info->charging_data_ref)) { // its reports go first
            return;
        }
        const auto invocation = charging_sessions.next_invocation(info->charging_data_ref);
        bool may_have_arrived = false;
        const auto answer =
            perform_n40_charging_data_update(chf_report_client,
                                             chf_report_oauth,
                                             chf_base_url,
                                             smf_instance_id,
                                             info->supi,
                                             info->charging_data_ref,
                                             invocation,
                                             info->urr_rating_groups.at(flow.urr_id),
                                             /*local_sequence_number=*/0,
                                             std::nullopt,
                                             info->pdu_charging,
                                             /*retransmission=*/false,
                                             /*rating_group_ended=*/false,
                                             /*used_time_s=*/std::nullopt,
                                             &may_have_arrived);
        if (!answer.has_value()) {
            if (!may_have_arrived) {
                charging_sessions.never_arrived(info->charging_data_ref, invocation);
            }
            return; // asked again at the next turn
        }
        const auto& granted = answer->granted_total_volume_octets;
        if (!granted.has_value() && smf::no_quota::is_refusal(answer->result_code)) {
            // Closed again: the first attempt may not have reached the UPF.
            set_flow_gate(pfcp_peer, *info, flow.urr_id, /*closed=*/true);
            return;
        }
        const auto limits = smf::usage::rearm_after_grant(
            usage_reporting_mode,
            flow.reported_octets,
            granted.value_or(smf::usage::without_limit(no_grant_report_octets)));
        perform_n4_session_modification_update_urr(pfcp_peer,
                                                   info->upf_ip,
                                                   info->up_seid,
                                                   flow.urr_id,
                                                   limits.volume_threshold,
                                                   limits.volume_quota);
        if (set_flow_gate(pfcp_peer, *info, flow.urr_id, /*closed=*/false)) {
            blocked_flows.unblock(flow.cp_seid, flow.urr_id);
        }
    };
    // And, ADR-0891, the usage reports that wait for a CHF.
    std::jthread charging_retries([&](const std::stop_token& stop) {
        while (!stop.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const auto now = std::chrono::steady_clock::now();
            for (const auto& ref : report_retries.take_due(now, charging_retry)) {
                charging_update_queue.enqueue(ref, [&charge_reports, ref] { charge_reports(ref); });
            }
            for (const auto& flow : blocked_flows.take_due(now, no_quota_retry)) {
                if (const auto info = cp_seid_sessions.get(flow.cp_seid); info.has_value()) {
                    charging_update_queue.enqueue(info->charging_data_ref,
                                                  [&request_quota, flow] { request_quota(flow); });
                } else {
                    blocked_flows.forget_session(flow.cp_seid);
                }
            }
        }
    });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #107, ADR-0087): real Sx Node Report
    // Request handling (TS 29.244 §7.4.5.1/§7.4.5.2). Real, disclosed scope: this handler decodes
    // and acknowledges the report (real Cause=RequestAccepted, no Offending IE support -- same
    // precedent as UPF's own PFD Management/Association Update handling this session already
    // established) but does not yet act on it (e.g. triggering a real N4 re-association or marking
    // the reported remote GTP-U peer unreachable) -- this project has no other real consumer for a
    // User Plane Path Failure Report yet, and no live UPF-side trigger sends this message in this
    // lab either (see nfs/upf/src/main.cpp's own build_node_report_request_ies comment). Simple
    // enough to stay inline on PfcpPeer's own receive thread, unlike the Session Report handler
    // above -- no further network I/O follows.
    pfcp_peer.set_node_report_handler([&pfcp_peer](const pfcp_core::Header& header,
                                                   const std::vector<std::uint8_t>& ie_bytes,
                                                   const boost::asio::ip::udp::endpoint& sender) {
        spdlog::info("smf: received real Sx Node Report Request from {} (seq={})",
                     sender.address().to_string(),
                     header.sequence_number);

        const auto ies = pfcp_core::decode_ies(ie_bytes);
        const auto* node_id_ie =
            ies.has_value()
                ? pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::NodeId))
                : nullptr;
        const auto node_id = node_id_ie != nullptr
                                 ? pfcp_core::decode_node_id_ipv4(node_id_ie->value)
                                 : std::nullopt;
        const auto* failure_report_ie =
            ies.has_value() ? pfcp_core::find_ie(*ies,
                                                 static_cast<std::uint16_t>(
                                                     pfcp_core::IeType::UserPlanePathFailureReport))
                            : nullptr;
        if (failure_report_ie != nullptr) {
            const auto failure_ies = pfcp_core::decode_ies(failure_report_ie->value);
            const auto* peer_ie = failure_ies.has_value()
                                      ? pfcp_core::find_ie(*failure_ies,
                                                           static_cast<std::uint16_t>(
                                                               pfcp_core::IeType::RemoteGtpuPeer))
                                      : nullptr;
            const auto peer_ipv4 = peer_ie != nullptr
                                       ? pfcp_core::decode_remote_gtpu_peer_ipv4(peer_ie->value)
                                       : std::nullopt;
            if (peer_ipv4.has_value()) {
                spdlog::warn(
                    "smf: real User Plane Path Failure Report from Node ID {}.{}.{}.{} -- remote "
                    "GTP-U peer {}.{}.{}.{} unreachable (real, disclosed gap: not yet acted on)",
                    node_id.has_value() ? (*node_id)[0] : 0,
                    node_id.has_value() ? (*node_id)[1] : 0,
                    node_id.has_value() ? (*node_id)[2] : 0,
                    node_id.has_value() ? (*node_id)[3] : 0,
                    (*peer_ipv4)[0],
                    (*peer_ipv4)[1],
                    (*peer_ipv4)[2],
                    (*peer_ipv4)[3]);
            }
        }

        std::vector<std::uint8_t> resp_ies;
        pfcp_core::encode_ie(resp_ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                             pfcp_core::encode_node_id_ipv4(g_pfcp_node_ipv4));
        pfcp_core::encode_ie(resp_ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                             pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
        pfcp_core::Header resp_header;
        resp_header.has_seid = false;
        resp_header.message_type = pfcp_core::MessageType::NodeReportResponse;
        resp_header.sequence_number = header.sequence_number;
        auto resp_pdu =
            pfcp_core::encode_header(resp_header, static_cast<std::uint16_t>(resp_ies.size()));
        resp_pdu.insert(resp_pdu.end(), resp_ies.begin(), resp_ies.end());
        pfcp_peer.send_fire_and_forget(sender, resp_pdu);
    });

    // ADR-0525: UE IPv4 pools per DNN (TS 23.501 5.8.2.2.1), operator configuration.
    // ADR-0655: and the optional IPv6 prefix pools per DNN; absent, no DNN serves IPv6.
    smf::UeIpPool ue_ip_pool(
        config.value("ue_ipv4_pools", std::map<std::string, std::string>{}),
        config.value("ue_ipv6_prefix_pools", std::map<std::string, std::string>{}));
    for (const auto& [ref, stored] : restored_sessions) {
        if (is_passed_on(stored)) {
            continue; // its address is the anchor's
        }
        const auto dnn = stored.value("dnn", std::string{});
        if (const auto ip = smf::UeIpPool::parse(stored.value("ueIpv4", std::string{}))) {
            ue_ip_pool.reserve(dnn, *ip);
        }
        if (const auto prefix =
                smf::UeIpPool::parse_ipv6_prefix(stored.value("ueIpv6Prefix", std::string{}))) {
            ue_ip_pool.reserve_ipv6(dnn, *prefix);
        }
    }
    // ADR-0882: handovers.
    const auto parsed_handover = smf::handover::parse_settings(config);
    if (!parsed_handover.has_value()) {
        nf_config::fatal("smf: " + parsed_handover.error());
    }
    const auto handover_settings = *parsed_handover;
    smf::handover::Later later;
    // ADR-0881: the SMF is the IPv6 router of its sessions, over N4-u.
    std::unique_ptr<smf::n4u::Endpoint> n4u;
    if (!config.value("ue_ipv6_prefix_pools", std::map<std::string, std::string>{}).empty()) {
        const auto settings = smf::n4u::parse_settings(config);
        if (!settings.has_value()) {
            nf_config::fatal("smf: " + settings.error());
        }
        auto address = g_pfcp_node_ipv4;
        if (settings->advertised_ipv4 != "auto") {
            const auto own = smf::UeIpPool::parse(settings->advertised_ipv4);
            if (!own.has_value()) {
                nf_config::fatal(
                    "smf: n4u.advertised_ipv4 is neither \"auto\" nor an IPv4 address");
            }
            address = *own;
        }
        try {
            n4u = std::make_unique<smf::n4u::Endpoint>(*settings, address);
        } catch (const std::runtime_error& e) {
            nf_config::fatal(std::string("smf: ") + e.what());
        }
        g_n4u = n4u.get();
        for (const auto& [ref, stored] : restored_sessions) {
            if (const auto session = n4u_session_from(stored); session.has_value()) {
                n4u->restore(stored.at(kSmfN4uTeidKey).get<std::uint32_t>(), *session);
            }
        }
    }
    // ADR-0818: the P-CSCF addresses a UE gets on the IMS DNN (TS 23.501 5.16.3.4).
    std::atomic<std::shared_ptr<const smf::epco::PcscfConfig>> pcscf{
        std::make_shared<const smf::epco::PcscfConfig>(smf::epco::parse_config(config))};
    // ADR-1036: a session that starts gets the addresses there are now.
    const auto live_pcscf =
        nf_config::on_change({"pcscf"}, [&pcscf](const nlohmann::json& settings) {
            pcscf.store(
                std::make_shared<const smf::epco::PcscfConfig>(smf::epco::parse_config(settings)));
        });
    // ADR-0913: the DNS servers that phones get, and the sites at the edge.
    smf::edge::EdgeDns edge_dns(smf::edge::parse_settings(config),
                                nrf_base_url,
                                smf_instance_id,
                                sbi_core::http2::TlsConfig{
                                    .cert_path = CERTS_DIR "/smf/cert.pem",
                                    .key_path = CERTS_DIR "/smf/key.pem",
                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                    .verify = {},
                                });
    const auto live_edge = nf_config::on_change(
        {"dns", "edge_discovery"}, [&edge_dns](const nlohmann::json& settings) { // ADR-1037
            edge_dns.take(smf::edge::parse_settings(settings));
        });

    // LI IRI-POI (TS 33.127 6.2.3, ADR-0463), disabled unless config/smf.json's li_poi.enabled is
    // true. Process lifetime; nullptr keeps the SMF's behaviour unchanged.
    std::unique_ptr<smf::SmfLiPoi> li_poi;
    if (config.contains("li_poi") && config.at("li_poi").value("enabled", false)) {
        const auto& lp = config.at("li_poi");
        li_poi::Config poi_cfg;
        poi_cfg.x1_bind_address = lp.at("x1_bind_address").get<std::string>();
        poi_cfg.x1_port = lp.at("x1_port").get<std::uint16_t>();
        poi_cfg.ne_identifier = lp.value("ne_identifier", std::string{"smf-poi"});
        poi_cfg.network_function_id = lp.value("network_function_id", smf_instance_id);
        poi_cfg.interception_point_id =
            lp.value("interception_point_id", std::string{"SMF-IRI-POI-1"});
        poi_cfg.mdf2_host = lp.at("mdf2_host").get<std::string>();
        poi_cfg.mdf2_port = lp.at("mdf2_port").get<std::uint16_t>();
        poi_cfg.mdf2_sni = lp.value("mdf2_sni", std::string{});
        poi_cfg.cert_path = CERTS_DIR "/smf/cert.pem";
        poi_cfg.key_path = CERTS_DIR "/smf/key.pem";
        poi_cfg.ca_path = CERTS_DIR "/ca/ca.crt";
        poi_cfg.x1_keepalive_p1_seconds = lp.value("x1_keepalive_p1_seconds", 60);
        poi_cfg.x1_keepalive_p2_seconds = lp.value("x1_keepalive_p2_seconds", 180);
        poi_cfg.x1_keepalive_p3_seconds = lp.value("x1_keepalive_p3_seconds", 300);
        poi_cfg.x1_allow_deactivate_all = lp.value("x1_allow_deactivate_all", true);
        // CC-TF (ADR-0464): optional; without it the SMF intercepts IRI only.
        std::optional<smf::CcTfConfig> cc_tf;
        if (lp.contains("cc_tf") && lp.at("cc_tf").value("enabled", false)) {
            const auto& tf = lp.at("cc_tf");
            smf::CcTfConfig cc;
            cc.trigger.tf_identifier = tf.value("tf_identifier", std::string{"smf-cc-tf-01"});
            cc.trigger.ne_identifier = tf.at("upf_ne_identifier").get<std::string>();
            cc.trigger.x1_url = tf.at("upf_x1_url").get<std::string>();
            cc.tls = sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/smf/cert.pem",
                .key_path = CERTS_DIR "/smf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            };
            cc_tf = std::move(cc);
        }
        li_poi = std::make_unique<smf::SmfLiPoi>(std::move(poi_cfg), std::move(cc_tf));
        li_poi->start();
    }
    smf::UpfPool upf_pool;                         // ADR-0872
    ReleaseDeps* release_deps_of_create = nullptr; // set below, before the server starts
    // UUAA-SM, TS 23.256 5.2.3.2.
    const auto uuaa_settings = smf::parse_uuaa(config.value("uas", json::object()));
    if (!uuaa_settings.has_value()) {
        nf_config::fatal("smf: uas: " + uuaa_settings.error());
    }
    smf::SessionUuaa* session_uuaa = nullptr;           // set below too
    auto vn_settings = smf::vn::parse_settings(config); // ADR-0929
    if (!vn_settings.has_value()) {
        nf_config::fatal("smf: " + vn_settings.error());
    }
    auto congestion_limits = smf::congestion::parse_limits(config); // ADR-0939
    if (!congestion_limits.has_value()) {
        nf_config::fatal("smf: " + congestion_limits.error());
    }
    smf::congestion::Control congestion(std::move(*congestion_limits));
    const auto live_congestion = nf_config::on_change(
        {"congestion_control"}, [&congestion](const nlohmann::json& settings) { // ADR-1036
            auto limits = smf::congestion::parse_limits(settings);
            if (!limits.has_value()) {
                throw std::runtime_error(limits.error());
            }
            congestion.take(std::move(*limits));
        });
    const auto charging_facts = sbi_core::make_charging_facts( // ADR-1008
        config,
        "smf",
        smf_instance_id,
        nrf_base_url,
        sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/smf/cert.pem",
                                   .key_path = CERTS_DIR "/smf/key.pem",
                                   .ca_path = CERTS_DIR "/ca/ca.crt",
                                   .verify = {}});
    smf::vn::Groups vn_groups(std::move(*vn_settings), vn_n4(pfcp_peer), state.map("vn-groups"));
    const bool require_upf =
        nf_config::optional<bool>(config, "require_upf", "SMF_REQUIRE_UPF").value_or(true);
    const std::chrono::seconds upf_heartbeat{
        nf_config::optional<int>(config, "upf_heartbeat_seconds", "SMF_UPF_HEARTBEAT_SECONDS")
            .value_or(10)};
    if (upf_heartbeat < std::chrono::seconds(1)) {
        spdlog::critical("smf: upf_heartbeat_seconds must be at least 1");
        return 1;
    }
    // ADR-0201: Nsmf_EventExposure's subscription resource.
    smf::EventSubscriptionStore event_subs(state.map("subscriptions"), state.first_id());
    // ADR-0662: session events and the UPF_EVENT relay. The dispatcher is declared after
    // everything its tasks use, so it is stopped and joined first.
    sbi_core::http2::Client ee_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/smf/cert.pem",
        .key_path = CERTS_DIR "/smf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    sbi_core::OAuth2Client ee_disc_oauth(
        ee_client, nrf_base_url + "/oauth2/token", smf_instance_id, "nnrf-disc", "NRF");
    sbi_core::OAuth2Client ee_upf_oauth(
        ee_client, nrf_base_url + "/oauth2/token", smf_instance_id, "nupf-ee", "UPF");
    smf::ee::UpfLinks upf_links;
    smf::ee::Dispatcher ee_dispatcher(1024);
    EeDeps ee_deps{
        ee_client, ee_disc_oauth, ee_upf_oauth, nrf_base_url, event_subs, upf_links, ee_dispatcher};

    auto meter = sbi_core::get_meter("smf");
    auto create_counter =
        meter->CreateUInt64Counter("smf_create_sm_context_total", "Total CreateSMContext calls");
    auto retrieve_counter = meter->CreateUInt64Counter("smf_retrieve_sm_context_total",
                                                       "Total RetrieveSMContext calls");
    auto update_counter =
        meter->CreateUInt64Counter("smf_update_sm_context_total", "Total UpdateSMContext calls");
    auto release_counter =
        meter->CreateUInt64Counter("smf_release_sm_context_total", "Total ReleaseSMContext calls");
    auto pcf_sm_policy_create_counter = meter->CreateUInt64Counter(
        "smf_pcf_sm_policy_create_total", "Total successful CreateSMPolicy calls to PCF");
    auto pcf_sm_policy_delete_counter =
        meter->CreateUInt64Counter("smf_pcf_sm_policy_delete_total",
                                   "Total successful (best-effort) DeleteSMPolicy calls to PCF");
    auto n1n2_transfer_counter =
        meter->CreateUInt64Counter("smf_n1n2_message_transfer_total",
                                   "Total successful AMF N1N2MessageTransfer calls delivering a "
                                   "PDU Session Establishment Accept");
    auto chf_charging_data_create_counter = meter->CreateUInt64Counter(
        "smf_chf_charging_data_create_total",
        "Total successful (best-effort) Nchf_ConvergedCharging_Create calls to CHF");
    // ADR-0522: N4 Session Release (PFCP Session Deletion) accepted by the UPF.
    auto n4_session_deletion_counter =
        meter->CreateUInt64Counter("smf_n4_session_deletion_total",
                                   "N4 sessions released at the UPF (PFCP Session Deletion "
                                   "accepted), TS 23.502 4.3.4.2 step 2");
    auto chf_charging_data_release_counter = meter->CreateUInt64Counter(
        "smf_chf_charging_data_release_total",
        "Total successful (best-effort) Nchf_ConvergedCharging_Release calls to CHF");
    // ADR-0523: network-requested PDU session release.
    auto release_command_counter = meter->CreateUInt64Counter(
        "smf_pdu_session_release_command_total",
        "PDU SESSION RELEASE COMMANDs sent (TS 23.502 4.3.4.2 step 3a/3b)");
    auto release_completed_counter = meter->CreateUInt64Counter(
        "smf_pdu_session_release_completed_total",
        "UE- or network-requested PDU session releases completed (step 11 reached)");
    // ADR-0201: Nsmf_EventExposure + Nsmf_NIDD counters.
    auto event_sub_create_counter =
        meter->CreateUInt64Counter("smf_event_exposure_create_subscription_total",
                                   "Total Nsmf_EventExposure CreateIndividualSubcription calls");
    auto event_sub_get_counter =
        meter->CreateUInt64Counter("smf_event_exposure_get_subscription_total",
                                   "Total Nsmf_EventExposure GetIndividualSubcription calls");
    auto event_sub_replace_counter =
        meter->CreateUInt64Counter("smf_event_exposure_replace_subscription_total",
                                   "Total Nsmf_EventExposure ReplaceIndividualSubcription calls");
    auto event_sub_delete_counter =
        meter->CreateUInt64Counter("smf_event_exposure_delete_subscription_total",
                                   "Total Nsmf_EventExposure DeleteIndividualSubcription calls");
    auto nidd_deliver_counter =
        meter->CreateUInt64Counter("smf_nidd_deliver_total", "Total Nsmf_NIDD Deliver calls");
    // ADR-0257: the mobile-ORIGINATED half of small-data-over-NAS, mirroring Nsmf_NIDD's own
    // mobile-terminated Deliver above.
    auto send_mo_data_counter = meter->CreateUInt64Counter("smf_send_mo_data_total",
                                                           "Total Nsmf_PDUSession SendMoData "
                                                           "calls");
    auto transfer_mo_data_counter = meter->CreateUInt64Counter(
        "smf_transfer_mo_data_total", "Total Nsmf_PDUSession TransferMoData calls");

    // ADR-0262: the real TS 28.552 clause 5.3.1.3/5.3.1.4/5.3.1.5 measurements, which is what
    // makes the TS 28.554 PDU-session KPIs computable at all (they are ratios of exactly these
    // three). Spec measurement names are cited in the help text; the metric names keep this
    // project's own `smf_*_total` exporter namespace rather than inventing a second one.
    //
    // The label sets are ASYMMETRIC, and that is the spec's doing, not an oversight here:
    // Req/Succ are filtered per PLMN *and* S-NSSAI with a subcounter per request type
    // (§5.3.1.3(c), §5.3.1.4(c)); Fail is filtered per PLMN *only*, with a subcounter per
    // rejection cause (§5.3.1.5(c)).
    // ADR-0286: how often PCF actually pushed a policy change to this SMF -- the N28 chain's own
    // observable proof that it is live rather than merely wired.
    // ADR-0521: PCF-requested SM policy terminations received (recorded, not yet acted on).
    auto pcf_termination_request_counter =
        meter->CreateUInt64Counter("smf_pcf_termination_requests_total",
                                   "SM Policy Association termination requests received from PCF "
                                   "({notificationUri}/terminate)");
    auto pcf_policy_update_counter = meter->CreateUInt64Counter(
        "smf_pcf_policy_updates_total",
        "SM policy decisions pushed by PCF to SMF's notificationUri (N28/Sy chain)");
    // ADR-0328: deliberately separate from the counter above. "PCF pushed a decision" and "the
    // user plane was actually re-authorised" are different facts, and a decision that arrived but
    // could not be enforced is exactly the case an operator needs to see -- a single counter would
    // hide it.
    auto pcf_policy_enforced_counter = meter->CreateUInt64Counter(
        "smf_pcf_policy_enforced_total",
        "SM policy decisions from PCF for which UPF accepted an N4 QER re-authorisation. Counts "
        "accepted PFCP modifications, NOT confirmed packet-level rate limiting -- a UPF without an "
        "eBPF/XDP datapath accepts the request and enforces nothing.");
    auto pdu_session_creation_req_counter = meter->CreateUInt64Counter(
        "smf_sm_pdu_session_creation_req_total",
        "TS 28.552 5.3.1.3 SM.PduSessionCreationReq -- PDU sessions requested to be created");
    auto pdu_session_creation_succ_counter = meter->CreateUInt64Counter(
        "smf_sm_pdu_session_creation_succ_total",
        "TS 28.552 5.3.1.4 SM.PduSessionCreationSucc -- PDU sessions successfully created");
    auto pdu_session_creation_fail_counter = meter->CreateUInt64Counter(
        "smf_sm_pdu_session_creation_fail_total",
        "TS 28.552 5.3.1.5 SM.PduSessionCreationFail -- PDU sessions failed to be created");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    server.add_told_protocol({"PFCP", pfcp_core::unknown_parameter});
    told_messages.start(
        [&server] { return server.told_parameters(); },
        [&dl_refs, &sm_contexts](std::uint64_t cp_seid) {
            const auto ref = dl_refs.get(cp_seid);
            const auto context = ref.has_value() ? sm_contexts.get(*ref) : std::nullopt;
            return context.has_value() ? context->value("supi", std::string{}) : std::string{};
        });
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service (the
    // nsmf-* apiName of the route) unless `oauth2_required` is false; the PCF's SM policy
    // notification route is exempt (below).
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "SMF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = smf_instance_id,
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

    // ADR-0262: the real handler is a named lambda so the TS 28.552 §5.3.1.3-5
    // measurements can be taken around it by classifying its own response, rather than
    // by threading counters through every one of its exit paths.
    const auto create_sm_context_inner =

        [&sm_contexts,
         &home_plmns,
         &home_chfs,
         &ue_ip_pool,
         &pcscf,
         &edge_dns,
         &create_counter,
         &pcf_client,
         &pcf_oauth,
         &pcf_base_url,
         &self_base_url,
         &pcf_sm_policy_create_counter,
         &upf_pool,
         &vn_groups,
         &congestion,
         &charging_facts,
         &ee_deps,
         &release_deps_of_create,
         require_upf,
         &subscriptions,
         &up_security,
         &n1n2_transfer_counter,
         &chf_client,
         &chf_oauth,
         &chf_base_url,
         &chf_charging_data_create_counter,
         no_grant_report_octets,
         charging_enabled,
         no_quota_retry,
         &blocked_flows,
         &smf_instance_id,
         &pfcp_peer,
         &cp_seid_sessions,
         &dl_refs, // ADR-0660
         &nsacf_client,
         &nsacf_oauth,
         &nsacf_base_url,
         &slice_places,
         &charging_sessions,
         &uuaa_settings,
         &session_uuaa,
         &li_poi](const sbi_core::http2::Request& req,
                  AnchorCall* anchored,
                  const AuthorizedDrone* drone) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_multipart_json_body<
                sbi_gen::SmContextCreateData_Nsmf_PDUSession>(req, err);
            if (!body.has_value()) {
                return err;
            }
            // Disclosed simplification (see file header): this build's PCF wiring has nothing to
            // fall back to without these, even though SmContextCreateData's schema allows them to
            // be absent for edge cases (e.g. unauthenticated SUPI) this build doesn't model.
            if (!body->supi.has_value() || !body->pduSessionId.has_value() ||
                !body->dnn.has_value() || !body->sNssai.has_value()) {
                // NOTE 1 (ADR-0621): one entry per member that is absent, as a JSON Pointer into
                // the multipart request's JSON part (SmContextCreateData).
                std::vector<sbi_core::InvalidParam> missing;
                const std::string reason = "required by this build for the SM Policy Association";
                if (!body->supi.has_value()) {
                    missing.push_back(
                        sbi_core::invalid_body_ie(json::json_pointer("/supi"), reason));
                }
                if (!body->pduSessionId.has_value()) {
                    missing.push_back(
                        sbi_core::invalid_body_ie(json::json_pointer("/pduSessionId"), reason));
                }
                if (!body->dnn.has_value()) {
                    missing.push_back(
                        sbi_core::invalid_body_ie(json::json_pointer("/dnn"), reason));
                }
                if (!body->sNssai.has_value()) {
                    missing.push_back(
                        sbi_core::invalid_body_ie(json::json_pointer("/sNssai"), reason));
                }
                return sbi_core::http2::problem_response(
                    400,
                    "Missing mandatory IE",
                    "This build requires supi, pduSessionId, dnn, and sNssai to establish an SM "
                    "Policy Association with PCF",
                    "MANDATORY_IE_MISSING",
                    std::move(missing));
            }

            // The UE is owed a real NAS reason, not just an HTTP status. TS 29.502's
            // SmContextCreateError is the schema that can carry one (`n1SmMsg`), which is why this
            // operation departs from this file's own generic-ProblemDetails convention -- see the
            // file header and ADR-0279 for why the exception is confined to here.
            const auto refuse =
                [&](std::uint8_t sm_cause, const std::string& title, const std::string& detail) {
                    return refuse_session(*body->supi,
                                          static_cast<std::uint8_t>(*body->pduSessionId),
                                          extract_request_pti(req).value_or(0),
                                          sm_cause,
                                          title,
                                          detail);
                };

            const json snssai = json(*body->sNssai);
            // ADR-0876, TS 23.502 4.3.2.2.1 step 4: whether the subscriber may have this session.
            // Without an answer there is none: a barred customer must not get one that way.
            const smf::SubscribedSession subscribed{
                .supi = *body->supi,
                .serving_plmn = {{"mcc", body->servingNetwork.mcc},
                                 {"mnc", body->servingNetwork.mnc}},
                .snssai = snssai,
                .dnn = *body->dnn};
            json sm_data; // ADR-1019
            switch (subscriptions.check(subscribed, &sm_data)) {
                case smf::SessionAccess::Barred:
                    return refuse(8, "Operator determined barring", "The subscriber is barred");
                case smf::SessionAccess::NotSubscribed:
                    return refuse(33, // "requested service option not subscribed"
                                  "No subscription",
                                  "The UDM has no session subscription for this subscriber");
                case smf::SessionAccess::Unknown:
                    return refuse(38, // "network failure"
                                  "No answer from the UDM",
                                  "The session subscription could not be read");
                case smf::SessionAccess::Allowed:
                    break;
            }

            // TS 23.256 5.2.3.2: the USS first, when the session is for UAS services.
            if (anchored == nullptr && drone == nullptr && session_uuaa != nullptr &&
                smf::is_aerial_service(*uuaa_settings, *body->dnn, snssai)) {
                constexpr std::uint8_t kUasServicesNotAllowed = 86;
                const auto aa = drone_of(req);
                if (!aa.has_value() || aa->device_id.empty()) {
                    return refuse(kUasServicesNotAllowed,
                                  "No UAV identity",
                                  "A session for UAS services needs the CAA-level UAV ID");
                }
                if (!body->gpsi.has_value()) { // by which the USS knows the UE
                    return refuse(kUasServicesNotAllowed,
                                  "No GPSI",
                                  "A session for UAS services needs a GPSI of the subscriber");
                }
                {
                    const smf::Turns::Turn turn(release_deps_of_create->turns,
                                                *body->supi + "/" +
                                                    std::to_string(*body->pduSessionId));
                    release_colliding_sessions(*release_deps_of_create, *body);
                }
                const auto ref =
                    sm_contexts.create({{"supi", *body->supi},
                                        {"pduSessionId", *body->pduSessionId},
                                        {"dnn", *body->dnn},
                                        {"anType", body->anType.value},
                                        {"sNssai", snssai},
                                        {"smContextStatusUri", body->smContextStatusUri},
                                        {kUuaaKey, {{"pending", true}}}});
                smf::SessionUuaa::Session session;
                session.ref = ref;
                session.pdu_session_id = static_cast<std::uint8_t>(*body->pduSessionId);
                session.request = req;
                session.login.gpsi = *body->gpsi;
                session.login.device_id = aa->device_id;
                session.login.server_address = aa->server_address;
                session.login.notification_uri = self_base_url + "/nsmf-callback/v1/uuaa/" + ref;
                if (body->pei.has_value()) {
                    session.login.pei = *body->pei;
                }
                session.login.dnn = *body->dnn;
                session.login.snssai = snssai;
                spdlog::info(
                    "smf: smContextRef {}: the USS of the UAV {} is asked", ref, aa->device_id);
                session.only_c2 = uas::only_for_c2(aa->payloads);
                session_uuaa->ask_uss(std::move(session), aa->payloads);
                sbi_gen::SmContextCreatedData_Nsmf_PDUSession created;
                created.pduSessionId = body->pduSessionId;
                created.sNssai = body->sNssai;
                auto resp = sbi_core::http2::Response::json(201, json(created).dump());
                resp.headers.emplace("location", std::string(kApiRoot) + "/sm-contexts/" + ref);
                return resp;
            }

            // ADR-0872, TS 23.501 6.3.3: the UPF first. Without one there is no session.
            constexpr std::uint8_t kSmCauseInsufficientResources = 26;
            // ADR-0939, TS 23.501 5.19.7.3 and 5.19.7.4. Not for emergency calls and priority
            // users; a session that the phone has already is not taken from it either.
            if (anchored == nullptr) {
                const auto type = body->requestType ? body->requestType->value : std::string{};
                const bool exempt = body->priorityUserInd.has_value() ||
                                    type == sbi_gen::RequestType::EXISTING_PDU_SESSION ||
                                    type.contains("EMERGENCY");
                const auto refusal =
                    exempt ? std::nullopt
                           : congestion.ask(
                                 *body->dnn, snssai, smf::congestion::Control::Clock::now());
                smf::ee::SessionInfo asked;
                asked.supi = *body->supi;
                asked.pdu_session_id = static_cast<int>(*body->pduSessionId);
                asked.dnn = *body->dnn;
                asked.snssai = snssai;
                on_session_asked_for(ee_deps, std::move(asked), refusal);
                if (refusal) {
                    if (charging_facts != nullptr) { // ADR-1008
                        charging_facts->tell(*body->supi,
                                             "told-to-wait",
                                             true,
                                             std::chrono::system_clock::now() +
                                                 refusal->back_off.time);
                    }
                    return refuse_session(*body->supi,
                                          static_cast<std::uint8_t>(*body->pduSessionId),
                                          extract_request_pti(req).value_or(0),
                                          refusal->sm_cause,
                                          "Session management congestion",
                                          "Too many new sessions for DNN " + *body->dnn +
                                              " on S-NSSAI " + snssai.dump() + "; back-off " +
                                              std::to_string(refusal->back_off.time.count()) + " s",
                                          &*refusal);
                }
            }

            // Where the UE is, when the AMF says so. Behind a serving SMF it is outside the area of
            // this one's UPFs (ADR-0922).
            json tai;
            if (anchored == nullptr && body->ueLocation.has_value()) {
                const json location = json(*body->ueLocation);
                for (const char* access : {"nrLocation", "eutraLocation"}) {
                    if (const auto it = location.find(access); it != location.end()) {
                        tai = it->at("tai");
                        break;
                    }
                }
            }
            const auto* const vn_group = vn_groups.group_of(*body->dnn, snssai); // ADR-0929
            auto upf = upf_pool.select(snssai, *body->dnn, tai, {}, "", vn_group != nullptr);
            const bool upf_needed = require_upf || !upf_pool.with_association().empty();
            const std::string no_upf = "No UPF serves DNN " + *body->dnn + " on S-NSSAI " +
                                       snssai.dump() + (tai.is_null() ? "" : " in " + tai.dump());
            if (!upf.has_value() && upf_needed) {
                return refuse(kSmCauseInsufficientResources, "No UPF for this session", no_upf);
            }

            // ADR-0279: Network Slice Admission Control, BEFORE any state exists.
            //
            // Placement is the same lesson ADR-0278 learned on the AMF side: this must precede the
            // N4 session, the PCF SM Policy Association and the SM context itself, because a
            // refused session must leave nothing behind to unwind. TS 23.501 §5.15.11 controls how
            // many PDU sessions may BE established on a slice, so the decision belongs before the
            // establishment, not after the 201.
            std::optional<smf::Turns::Turn> turn;
            if (anchored == nullptr) { // ADR-0962; an anchor does it when it has the new session
                turn.emplace(release_deps_of_create->turns,
                             *body->supi + "/" + std::to_string(*body->pduSessionId));
                if (drone == nullptr) { // else done before its USS was asked
                    release_colliding_sessions(*release_deps_of_create, *body);
                }
            }
            smf::SlicePlaces::Hold slice_place( // ADR-0959
                slice_places,
                smf::SlicePlaces::place_of({{"supi", *body->supi},
                                            {"pduSessionId", *body->pduSessionId},
                                            {"anType", body->anType.value},
                                            {"sNssai", snssai}}));
            if (!admit_pdu_session_with_nsacf(nsacf_client,
                                              nsacf_oauth,
                                              nsacf_base_url,
                                              *body->supi,
                                              *body->pduSessionId,
                                              body->anType.value,
                                              *body->sNssai)) {
                return refuse(kSmCauseInsufficientResourcesForSlice,
                              "Slice admission control refused this PDU session",
                              "NSACF refused S-NSSAI sst=" + std::to_string(body->sNssai->sst));
            }

            // ADR-0525, TS 23.501 5.8.2.2.1: the SMF allocates the UE's address before anything
            // else is set up for the session. ADR-0655: first the PDU session type, selected on
            // the UE's request and the DNN's pools (pdu_session_type.hpp); then an IPv4 address
            // for IPv4/IPv4v6 and a /64 IPv6 prefix for IPv6/IPv4v6. A type the DNN cannot serve
            // is rejected with #28/#50/#51; none free (or no pool for the DNN): PDU SESSION
            // ESTABLISHMENT REJECT with 5GSM cause #26 "insufficient resources" (TS 24.501
            // 6.4.1.4.1 lists it for the network's resource shortage).
            const auto est_req = extract_establishment_request(req);
            const auto type_sel = smf::select_pdu_session_type(
                est_req.has_value() ? est_req->pdu_session_type : std::nullopt,
                ue_ip_pool.has_ipv4(*body->dnn),
                ue_ip_pool.has_ipv6(*body->dnn));
            const bool wants_ipv4 = type_sel.selected != smf::nas5gsm::kPduSessionTypeIpv6;
            const bool wants_ipv6 = type_sel.selected != smf::nas5gsm::kPduSessionTypeIpv4;
            std::optional<std::array<std::uint8_t, 4>> ue_ipv4;
            std::optional<smf::UeIpPool::Ipv6Lease> ue_ipv6;
            std::optional<std::uint8_t> refuse_cause = type_sel.reject_cause;
            std::string refuse_detail = "PDU session type not served for DNN " + *body->dnn;
            if (!refuse_cause.has_value()) {
                if (wants_ipv4) {
                    ue_ipv4 = ue_ip_pool.allocate(*body->dnn);
                }
                if (wants_ipv6) {
                    ue_ipv6 = ue_ip_pool.allocate_ipv6(*body->dnn);
                }
                if ((wants_ipv4 && !ue_ipv4.has_value()) || (wants_ipv6 && !ue_ipv6.has_value())) {
                    if (ue_ipv4.has_value()) {
                        ue_ip_pool.release(*body->dnn, *ue_ipv4);
                    }
                    if (ue_ipv6.has_value()) {
                        ue_ip_pool.release_ipv6(*body->dnn, ue_ipv6->prefix);
                    }
                    refuse_cause = kSmCauseInsufficientResources;
                    refuse_detail =
                        std::string("No free ") +
                        (wants_ipv4 && !ue_ipv4.has_value() ? "IPv4 address" : "IPv6 prefix") +
                        " for DNN " + *body->dnn;
                }
            }
            if (refuse_cause.has_value()) {
                return refuse(*refuse_cause,
                              *refuse_cause == 26 ? "No UE IP address available"
                                                  : "PDU session type not served",
                              refuse_detail);
            }
            // Released on every early return below; kept once the 201 is sent.
            struct UeIpLease {
                smf::UeIpPool& pool;
                std::string dnn;
                std::optional<std::array<std::uint8_t, 4>> address;
                std::optional<std::array<std::uint8_t, 16>> prefix;
                bool committed = false;
                ~UeIpLease() {
                    if (committed) {
                        return;
                    }
                    if (address.has_value()) {
                        pool.release(dnn, *address);
                    }
                    if (prefix.has_value()) {
                        pool.release_ipv6(dnn, *prefix);
                    }
                }
            } ue_ip_lease{ue_ip_pool,
                          *body->dnn,
                          ue_ipv4,
                          ue_ipv6.has_value()
                              ? std::optional<std::array<std::uint8_t, 16>>(ue_ipv6->prefix)
                              : std::nullopt};
            const std::string ue_ipv4_text =
                ue_ipv4.has_value() ? smf::UeIpPool::to_string(*ue_ipv4) : std::string{};
            const std::string ue_ipv6_prefix_text =
                ue_ipv6.has_value() ? smf::UeIpPool::ipv6_prefix_to_string(ue_ipv6->prefix)
                                    : std::string{};

            const auto sm_context_ref =
                drone != nullptr ? drone->ref : sm_contexts.create(json::object());
            create_counter->Add(1);
            // ADR-0953: what the PCF changes from here on waits for the end of the set-up, however
            // it ends, and is applied then. Not in this thread: the AMF waits for its answer.
            struct PolicyWaits {
                ReleaseDeps& d;
                std::string ref;
                PolicyWaits(ReleaseDeps& deps, std::string session)
                    : d(deps), ref(std::move(session)) {
                    d.policy_during_setup.begin(ref);
                }
                PolicyWaits(const PolicyWaits&) = delete;
                PolicyWaits& operator=(const PolicyWaits&) = delete;
                ~PolicyWaits() {
                    if (d.policy_during_setup.end_if_none_waits(ref)) {
                        return;
                    }
                    d.path_changes->run_after(
                        std::chrono::milliseconds(20), [&deps = d, session = ref] {
                            deps.policy_during_setup.finish(session, [&](const json& update) {
                                apply_policy_update(deps, session, update);
                            });
                        });
                }
            } const policy_waits{*release_deps_of_create, sm_context_ref};

            auto token = pcf_oauth.get_bearer_token();
            if (!token.has_value()) {
                sm_contexts.remove(sm_context_ref);
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "SMF could not obtain a token for PCF: " +
                                                             token.error(),
                                                         "SYSTEM_FAILURE");
            }

            sbi_gen::SmPolicyContextData pcf_req{};
            pcf_req.supi = *body->supi;
            pcf_req.pduSessionId = *body->pduSessionId;
            // PduSessionType is negotiated inside the NAS SM message (n1SmMsg, an opaque binary
            // blob this build never decodes) -- not available from SmContextCreateData at all.
            // Disclosed fixed default, not the UE's real requested type -- see file header.
            // ADR-0655: the selected type, and the IPv6 prefix next to the IPv4 address.
            pcf_req.pduSessionType.value =
                type_sel.selected == smf::nas5gsm::kPduSessionTypeIpv6
                    ? sbi_gen::PduSessionType::IPV6
                : type_sel.selected == smf::nas5gsm::kPduSessionTypeIpv4v6
                    ? sbi_gen::PduSessionType::IPV4V6
                    : sbi_gen::PduSessionType::IPV4;
            pcf_req.dnn = *body->dnn;
            pcf_req.accessType = body->anType; // ADR-0884
            pcf_req.ratType = body->ratType;
            if (ue_ipv4.has_value()) {
                pcf_req.ipv4Address = ue_ipv4_text; // ADR-0525: the PCF binds AF sessions on it
            }
            if (ue_ipv6.has_value()) {
                pcf_req.ipv6AddressPrefix = ue_ipv6_prefix_text;
            }
            pcf_req.notificationUri = self_base_url + std::string(kApiRoot) + "/sm-contexts/" +
                                      sm_context_ref + "/pcf-notify";
            pcf_req.sliceInfo = *body->sNssai;
            if (body->pcfUeCallbackInfo.has_value()) { // N43 (ADR-0917)
                pcf_req.pcfUeInfo = body->pcfUeCallbackInfo;
                pcf_req.suppFeat = "400000000000000"; // TS 29.512 5.8: feature 59, AMInfluence
            }

            sbi_core::http2::ClientRequest pcf_http_req;
            pcf_http_req.method = "POST";
            pcf_http_req.url = pcf_base_url + "/npcf-smpolicycontrol/v1/sm-policies";
            pcf_http_req.headers.emplace("content-type", "application/json");
            pcf_http_req.headers.emplace("authorization", "Bearer " + *token);
            pcf_http_req.body = json(pcf_req).dump();

            auto pcf_resp = pcf_client.send(pcf_http_req);
            if (!pcf_resp.has_value()) {
                sm_contexts.remove(sm_context_ref);
                return sbi_core::http2::problem_response(
                    500,
                    "Internal Server Error",
                    "SMF could not reach PCF to establish an SM Policy Association: " +
                        pcf_resp.error(),
                    "SYSTEM_FAILURE");
            }
            if (pcf_resp->status != 201) {
                sm_contexts.remove(sm_context_ref);
                return sbi_core::http2::problem_response(
                    500,
                    "Internal Server Error",
                    "PCF CreateSMPolicy returned unexpected status " +
                        std::to_string(pcf_resp->status),
                    "SYSTEM_FAILURE");
            }

            sbi_gen::SmPolicyDecision decision;
            try {
                decision = json::parse(pcf_resp->body).get<sbi_gen::SmPolicyDecision>();
            } catch (const json::exception& e) {
                sm_contexts.remove(sm_context_ref);
                return sbi_core::http2::problem_response(
                    500,
                    "Internal Server Error",
                    "PCF returned a malformed SmPolicyDecision: " + std::string(e.what()),
                    "SYSTEM_FAILURE");
            }
            std::string sm_policy_id;
            if (const auto location_it = pcf_resp->headers.find("location");
                location_it != pcf_resp->headers.end()) {
                const auto& location = location_it->second;
                sm_policy_id = location.substr(location.find_last_of('/') + 1);
            }
            // Not exposed in SmContextCreatedData -- TS29502 has no field for it (matches
            // n2SmInfo's own unpopulated state, see file header); kept internally so
            // ReleaseSMContext can tear the association down again. `supi` is stored here too
            // (ADR-0046) so ReleaseSMContext can populate Nchf_ConvergedCharging_Release's
            // subscriberIdentifier without re-deriving it from anywhere else.
            // What N40 says about the session (ADR-0753, ADR-0851); the SM context keeps it for the
            // later requests.
            json charging_context{
                {"pduSessionId", *body->pduSessionId},
                {"dnn", *body->dnn},
                {"anType", body->anType.value}, // ADR-0884
                // ADR-0660: the N2 SM information of a later
                // downlink-data N1N2MessageTransfer names the S-NSSAI.
                {"sNssai", json(*body->sNssai)},
                {"servingNetwork",
                 json{{"mcc", body->servingNetwork.mcc}, {"mnc", body->servingNetwork.mnc}}}};
            if (body->ratType.has_value()) {
                charging_context["ratType"] = json(*body->ratType);
            }
            if (body->gpsi.has_value()) {
                charging_context["gpsi"] = *body->gpsi; // ADR-1004
            }
            const auto* visitor_of = home_chfs.home_of(*body->supi); // ADR-0919
            if (visitor_of != nullptr) {
                charging_context["hPlmnId"] = visitor_of->plmn_id;
            } else if (auto home = smf::home_plmn_of(*body->supi, home_plmns); home.has_value()) {
                charging_context["hPlmnId"] = std::move(*home);
            }
            if (upf.has_value()) {
                charging_context["upfId"] = upf->id;
            }
            json new_context = json{{"smPolicyId", sm_policy_id},
                                    {"policy", json(decision)},
                                    {"supi", *body->supi},
                                    // ADR-0523: what a network-requested release needs -- the
                                    // PDU session ID (in charging_context) for the N1 command and
                                    // N1N2MessageTransfer, and the AMF's callback for
                                    // SMContextStatusNotify (step 11).
                                    // ADR-0525: released at PDU session release (step 2).
                                    {"ueIpv4", ue_ipv4_text},
                                    // ADR-0655: the /64, released with the session too.
                                    {"ueIpv6Prefix", ue_ipv6_prefix_text},
                                    {"smContextStatusUri", body->smContextStatusUri}};
            new_context.update(charging_context);
            if (auto security = smf::up_security_of(sm_data, *body->dnn, up_security);
                security.is_object()) { // ADR-1019
                const auto asked = extract_establishment_request(req);
                security["atFullRate"] = asked.has_value() && asked->integrity_at_full_rate;
                new_context[kUpSecurityKey] = std::move(security);
            }
            if (anchored != nullptr) {
                new_context[kPeerSmfKey] = anchored->peer;
            }
            if (drone != nullptr) {
                new_context[kUuaaKey] = drone->record;
            }
            sm_contexts.update(sm_context_ref, new_context);
            pcf_sm_policy_create_counter->Add(1);

            // N40, ADR-0044/ADR-0046/ADR-0050: real Nchf_ConvergedCharging_Create, moved ahead of
            // N4 Session Establishment (was previously called after it) -- TS 29.244 Annex
            // C.2.1.1's real online-charging call flow requests credit from the charging function
            // BEFORE provisioning the UP function with the resulting quota (its own steps 1 then
            // 2), so the granted quota is known in time to include a real Create URR in the same
            // N4 Session Establishment Request below, not a separate follow-up call. Best-effort:
            // failure is logged, not fatal to CreateSMContext's own 201 response.
            // ADR-0745: the PCC rules with service data flows (the IMS voice rule): their own QoS
            // flows, PDRs and rating groups. A rule this SMF cannot install is logged and left
            // out; the session is still established with its default flow.
            const auto default_flow_for_sdf = default_qos_flow_from(decision);
            std::vector<smf::pcc::SdfFlow> sdf_flows;
            if (auto parsed = smf::pcc::sdf_flows_from(decision, default_flow_for_sdf.qfi);
                parsed.has_value()) {
                sdf_flows = std::move(*parsed);
            } else {
                spdlog::warn("smf: PCC rules for SUPI {} pduSessionId {} not installed: {}",
                             *body->supi,
                             *body->pduSessionId,
                             parsed.error());
            }
            std::vector<std::int64_t> sdf_rating_groups;
            for (const auto& f : sdf_flows) {
                if (f.online && f.rating_group.has_value()) {
                    sdf_rating_groups.push_back(*f.rating_group);
                }
            }

            std::optional<std::uint64_t> granted_total_volume_octets;
            std::map<std::int64_t, std::uint64_t> granted_by_rg;
            std::map<std::int64_t, std::uint32_t> granted_time_by_rg; // ADR-0806
            std::string charging_data_ref;
            bool blocked_at_create = false; // ADR-0830
            // ADR-0919, TS 32.255 5.2.2.18.2: for a visitor first the CHF of this network, then the
            // one of its home network. Only that one grants quota.
            const auto charge = [&](const std::string& network, bool qos_flows_only) {
                return perform_n40_charging_data_create(
                    chf_client,
                    chf_oauth,
                    chf_base_url,
                    smf_instance_id,
                    *body->supi,
                    static_cast<std::uint8_t>(*body->pduSessionId),
                    charging_context,
                    sdf_rating_groups,
                    network,
                    qos_flows_only);
            };
            const bool charged_twice = charging_enabled && visitor_of != nullptr;
            const auto visited_charging =
                charged_twice ? charge("", /*qos_flows_only=*/true) : std::nullopt;
            if (visited_charging.has_value()) {
                chf_charging_data_create_counter->Add(1);
                if (auto stored = sm_contexts.get(sm_context_ref); stored.has_value()) {
                    (*stored)[kVisitedChargingKey] = visited_charging->charging_data_ref;
                    sm_contexts.update(sm_context_ref, *stored);
                }
            }
            const auto charging_result =
                !charging_enabled || (charged_twice && !visited_charging.has_value())
                    ? std::nullopt
                    : charge(visitor_of == nullptr
                                 ? std::string{}
                                 : sbi_core::roaming::network_id(visitor_of->plmn_id),
                             /*qos_flows_only=*/false);
            if (charging_enabled && !charging_result.has_value()) {
                // ADR-0891: without a CHF there is no quota, and no data without quota.
                if (const auto stored = sm_contexts.get(sm_context_ref); stored.has_value()) {
                    release_visited_charging(*release_deps_of_create, *stored, {});
                    delete_sm_policy(*release_deps_of_create, *stored);
                }
                sm_contexts.remove(sm_context_ref);
                return refuse(38, // "network failure"
                              "No answer from the CHF",
                              "The session cannot be charged");
            }
            if (charging_result.has_value()) {
                chf_charging_data_create_counter->Add(1);
                granted_by_rg = charging_result->granted_by_rg;
                granted_time_by_rg = charging_result->granted_time_by_rg; // ADR-0806
                charging_data_ref = charging_result->charging_data_ref;
                if (upf.has_value()) {
                    charging_sessions.set_upf(charging_data_ref, upf->id);
                }
                // ADR-0826: the default rating group is measured also without a grant. ADR-0891:
                // when the CHF refused, its packets are dropped until there is one.
                const auto volume = granted_by_rg.find(kDefaultRatingGroup);
                if ((volume == granted_by_rg.end() || volume->second == 0) &&
                    !granted_time_by_rg.contains(kDefaultRatingGroup)) {
                    blocked_at_create = smf::no_quota::is_refusal(charging_result->result_code);
                    granted_by_rg[kDefaultRatingGroup] =
                        blocked_at_create ? 0 : smf::usage::without_limit(no_grant_report_octets);
                    spdlog::warn(
                        "smf: the CHF granted nothing for ChargingDataRef={} at Create; {}",
                        charging_data_ref,
                        blocked_at_create ? "its packets are dropped until it does"
                                          : "it authorized the service without units");
                }
                std::map<std::int64_t, std::uint32_t> urrs{{kDefaultRatingGroup, 1}};
                for (const auto rating_group : sdf_rating_groups) {
                    ++urrs[rating_group];
                }
                smf::usage::share_grants(granted_by_rg, urrs);
                smf::usage::share_grants(granted_time_by_rg, urrs);
                if (const auto it = granted_by_rg.find(kDefaultRatingGroup);
                    it != granted_by_rg.end()) {
                    granted_total_volume_octets = it->second;
                }
                // An SDF flow's rating group stays without units: its gate is closed (ADR-0745).
                // Pending-items cleanup turn: seed the real invocation-sequence counter for this
                // ChargingDataRef unconditionally (not just when a grant/URR exists) -- Release can
                // still be called on a no-grant session, and needs a real, non-colliding sequence
                // number too.
                charging_sessions.created(charging_data_ref);
                if (auto stored = sm_contexts.get(sm_context_ref); stored.has_value()) {
                    (*stored)["chargingDataRef"] = charging_result->charging_data_ref;
                    sm_contexts.update(sm_context_ref, *stored);
                }
            }

            // ADR-0042/ADR-0050: real N4 Session Establishment with UPF, using the Sx Association
            // Stage 2 already proved (run_pfcp_lifecycle populates upf_endpoint_store once, at
            // startup), now also provisioning a real Create URR (Stage 1) if CHF granted a quota
            // above. Best-effort, matching the N1N2MessageTransfer call below: no real datapath
            // exists yet for anything beyond decapsulation (Phase 3), so a failure here is
            // disclosed via a log line, not fatal to this response -- the real gap it would block
            // on (no UPF discovered yet) shouldn't also block CreateSMContext's own already-real
            // PCF/AMF/CHF work.
            // ADR-0308: PCF's authorised session AMBR, read BEFORE the N4 establishment so it can
            // be installed as a real QER. It was previously read further down, only to build the
            // NAS Establishment Accept -- which told the UE its rate limit while UPF enforced
            // nothing. Extracted once here and reused for the NAS message below, so the value the
            // UE is told and the value UPF enforces cannot drift apart.
            // ADR-0328: shared with the pcf-notify enforcement path, so a rate decided at
            // establishment and a rate decided later are derived by identical code.
            const auto establishment_ambr = auth_sess_ambr_from(decision);
            std::optional<std::string> policy_ambr_ul = establishment_ambr.uplink;
            std::optional<std::string> policy_ambr_dl = establishment_ambr.downlink;
            // ADR-0953: and a rate that the PCF changed since, which the CHF's grant above can
            // have caused.
            for (const auto& update :
                 release_deps_of_create->policy_during_setup.waiting(sm_context_ref)) {
                const auto now = auth_sess_ambr_from(update.get<sbi_gen::SmPolicyDecision>());
                if (now.uplink.has_value() && smf::ambr_to_kbps(*now.uplink).has_value()) {
                    policy_ambr_ul = now.uplink;
                }
                if (now.downlink.has_value() && smf::ambr_to_kbps(*now.downlink).has_value()) {
                    policy_ambr_dl = now.downlink;
                }
            }
            // ADR-0642: decided once; read by the N4 session QER (QFI), the N2 transfer and the
            // NAS Accept below.
            const auto flow = default_qos_flow_from(decision);

            // ADR-0806: the time grants -- the default rating group's for the session URR, every
            // rating group's for the SDF flows' URRs.
            std::optional<std::uint32_t> session_time_grant;
            if (const auto it = granted_time_by_rg.find(kDefaultRatingGroup);
                it != granted_time_by_rg.end()) {
                session_time_grant = it->second;
            }
            const smf::pcc::TimeGrants time_grants{granted_time_by_rg,
                                                   g_usage_inactivity_detection_s};
            // ADR-0872: a UPF that does not take the session is not asked again for it; the next
            // one is.
            std::optional<std::uint64_t> cc_triggered_seid; // ADR-0464
            // ADR-0464: LI CC-TF, before the request is sent.
            const auto trigger_cc = [&](std::uint64_t cp_seid) {
                if (li_poi && li_poi->cc_enabled()) {
                    smf::LiSession li = smf::li_session_from_create(json(*body));
                    li.cp_seid = cp_seid;
                    li.cp_address = smf_node_address();
                    cc_triggered_seid = cp_seid;
                    li_poi->cc_begin(li);
                }
            };
            const auto withdraw_cc = [&] {
                if (cc_triggered_seid.has_value()) {
                    li_poi->cc_end(*cc_triggered_seid);
                    cc_triggered_seid.reset();
                }
            };
            // ADR-0878: the UPF where the PCF's rules let traffic leave (their DNAIs). With one,
            // the session gets an uplink classifier there.
            std::optional<smf::UpfPool::Upf> local_upf;
            for (auto& f : sdf_flows) {
                for (const auto& dnai : f.dnais) {
                    if (!upf.has_value() || vn_group != nullptr) {
                        break;
                    }
                    const auto at = upf_pool.select(snssai, *body->dnn, tai, {}, dnai);
                    if (at.has_value() && (!local_upf.has_value() || at->ipv4 == local_upf->ipv4)) {
                        local_upf = at;
                        f.local = true;
                        break;
                    }
                }
            }
            const auto without_classifier = [&] {
                local_upf.reset();
                for (auto& f : sdf_flows) {
                    f.local = false;
                }
            };
            const pfcp_core::UeAddresses ue(ue_ipv4, ue_ip_lease.prefix);
            // ADR-0881: at the UPF that the gNB's tunnel is with.
            const auto smf_n4u = ue.ipv6_prefix.has_value() && g_n4u != nullptr
                                     ? std::optional(g_n4u->allocate())
                                     : std::nullopt;
            const auto establish_at = [&](const smf::UpfPool::Upf& at) {
                return perform_n4_session_establishment(
                    pfcp_peer,
                    at.ipv4,
                    static_cast<std::uint8_t>(*body->pduSessionId),
                    granted_total_volume_octets,
                    policy_ambr_ul,
                    policy_ambr_dl,
                    // ADR-0878: the classifier sees every packet for LI.
                    local_upf.has_value() ? std::function<void(std::uint64_t)>{} : trigger_cc,
                    ue,
                    flow.qfi,
                    smf::pcc::flows_at(sdf_flows, /*local=*/false),
                    granted_by_rg,
                    std::optional<bool>(blocked_at_create),
                    session_time_grant,
                    time_grants,
                    local_upf.has_value() ? std::nullopt : smf_n4u,
                    at.traffic_endpoints,
                    !local_upf.has_value() && body->anType.value == "3GPP_ACCESS" &&
                        anchored == nullptr,
                    vn_group != nullptr ? vn_group->instance : std::string{});
            };
            std::optional<N4EstablishmentResult> n4_result;
            std::optional<N4EstablishmentResult> classifier; // ADR-0878, n4_result is the anchor
            std::vector<std::string> failed_upfs;
            while (upf.has_value()) {
                if (local_upf.has_value() && local_upf->ipv4 == upf->ipv4) {
                    without_classifier(); // one UPF for both: everything leaves there
                }
                n4_result = establish_at(*upf);
                if (n4_result.has_value() && local_upf.has_value()) {
                    classifier = insert_uplink_classifier(
                        pfcp_peer,
                        *upf,
                        *n4_result,
                        *local_upf,
                        static_cast<std::uint8_t>(*body->pduSessionId),
                        {.anchor = {},
                         .ue = ue,
                         .smf = smf_n4u,
                         .qfi = flow.qfi,
                         .ambr = mbr_from(policy_ambr_ul, policy_ambr_dl),
                         .flows = smf::pcc::flows_at(sdf_flows, /*local=*/true),
                         .granted_octets = granted_by_rg,
                         .time_grants = time_grants,
                         .traffic_endpoint = local_upf->traffic_endpoints},
                        smf::pcc::flows_at(sdf_flows, /*local=*/false),
                        /*session_qer_installed=*/true,
                        trigger_cc);
                    if (!classifier.has_value()) {
                        spdlog::warn("smf: pduSessionId {} gets no uplink classifier at {}; all "
                                     "its traffic leaves at {}",
                                     *body->pduSessionId,
                                     local_upf->ipv4,
                                     upf->ipv4);
                        withdraw_cc();
                        perform_n4_session_deletion(pfcp_peer, upf->ipv4, n4_result->up_seid);
                        without_classifier();
                        n4_result = establish_at(*upf);
                    }
                }
                if (n4_result.has_value()) {
                    break;
                }
                withdraw_cc(); // the establishment failed after the trigger went out
                failed_upfs.push_back(upf->ipv4);
                upf =
                    upf_pool.select(snssai, *body->dnn, tai, failed_upfs, "", vn_group != nullptr);
            }
            if (!n4_result.has_value() && upf_needed) {
                if (auto stored = sm_contexts.get(sm_context_ref); stored.has_value()) {
                    release_user_plane_and_charging(
                        *release_deps_of_create, sm_context_ref, *stored);
                    delete_sm_policy(*release_deps_of_create, *stored);
                }
                sm_contexts.remove(sm_context_ref);
                return refuse(kSmCauseInsufficientResources,
                              "No UPF took this session",
                              "The UPFs for DNN " + *body->dnn + " did not take the session");
            }
            if (!failed_upfs.empty() && upf.has_value() && !charging_data_ref.empty()) {
                charging_sessions.set_upf(charging_data_ref, upf->id);
            }
            if (upf.has_value()) {
                const auto* const upf_ip = &upf->ipv4;
                // ADR-0050 Stage 3/5: only register a session for later Usage Report handling if a
                // real URR was actually provisioned above -- a session with no granted quota can
                // never produce a Session Report Request in the first place (UPF only counts/
                // reports against TEIDs a Create URR was registered for, see nfs/upf/src/main.cpp).
                // ADR-0806: a URR exists for a volume or a time grant, the session's or an SDF
                // flow's.
                bool any_sdf_urr = false;
                for (const auto& f : sdf_flows) {
                    any_sdf_urr = any_sdf_urr || smf::pcc::granted(f, granted_by_rg, time_grants);
                }
                if (n4_result.has_value() &&
                    (granted_total_volume_octets.has_value() || session_time_grant.has_value() ||
                     any_sdf_urr) &&
                    !charging_data_ref.empty()) {
                    CpSeidSessionInfo seid_info{
                        *body->supi, charging_data_ref, n4_result->up_seid, *upf_ip, {}, {}, {}};
                    seid_info.urr_qers = {{kUrrId, kQerId}};
                    seid_info.urr_rating_groups = {{kUrrId, kDefaultRatingGroup}};
                    seid_info.pdu_charging = // ADR-0753
                        smf::pdu_session_charging_information_from(charging_context);
                    if (session_time_grant.has_value() &&
                        !granted_total_volume_octets.has_value()) {
                        seid_info.time_only_urrs.insert(kUrrId); // ADR-0806
                    }
                    // ADR-0878: the usage reports of the flows that leave at the classifier.
                    CpSeidSessionInfo classifier_info = seid_info;
                    classifier_info.urr_qers.clear();
                    classifier_info.urr_rating_groups.clear();
                    classifier_info.time_only_urrs.clear();
                    std::vector<std::int64_t> local_rating_groups;
                    for (const auto& f : sdf_flows) { // ADR-0745
                        if (!f.rating_group.has_value()) {
                            continue;
                        }
                        auto& info = f.local ? classifier_info : seid_info;
                        if (f.local) {
                            local_rating_groups.push_back(*f.rating_group);
                        }
                        const bool volume = granted_by_rg.contains(*f.rating_group);
                        const bool time = granted_time_by_rg.contains(*f.rating_group);
                        if (volume || time) {
                            info.urr_rating_groups[f.urr_id] = *f.rating_group;
                            info.urr_qers[f.urr_id] = f.qer_id;
                        }
                        if (time && !volume) {
                            info.time_only_urrs.insert(f.urr_id); // ADR-0806
                        }
                    }
                    if (classifier.has_value()) {
                        classifier_info.up_seid = classifier->up_seid;
                        classifier_info.upf_ip = local_upf->ipv4;
                        cp_seid_sessions.put(classifier->cp_seid, classifier_info);
                        charging_sessions.set_local_upf(
                            charging_data_ref, local_upf->id, local_rating_groups);
                    }
                    cp_seid_sessions.put(n4_result->cp_seid, seid_info);
                    if (blocked_at_create) {
                        blocked_flows.block({n4_result->cp_seid, kUrrId, 0},
                                            std::chrono::steady_clock::now() + no_quota_retry);
                    }
                }
                // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #101, ADR-0092): persisted
                // unconditionally (not gated on a granted quota like cp_seid_sessions above --
                // PATH_SWITCH_REQ can arrive for any established session, charged or not), so
                // handle_update_sm_context's own PATH_SWITCH_REQ branch can address a real Session
                // Modification back to UPF and build a real uL-NGU-UP-TNLInformation.
                if (n4_result.has_value()) {
                    if (auto stored = sm_contexts.get(sm_context_ref); stored.has_value()) {
                        // ADR-0878: the UPF that the gNB's tunnel is with.
                        const auto& n3 = classifier.has_value() ? *classifier : *n4_result;
                        const auto& n3_upf = classifier.has_value() ? *local_upf : *upf;
                        if (classifier.has_value()) {
                            (*stored)[kAnchorKey] = {{"upSeid", n4_result->up_seid},
                                                     {"cpSeid", n4_result->cp_seid},
                                                     {"upfIp", upf->ipv4},
                                                     {"upfId", upf->id}};
                            if (n4_result->ul_teid.has_value() && n4_result->ul_ipv4.has_value()) {
                                (*stored)[kAnchorKey]["ulTeid"] = *n4_result->ul_teid;
                                (*stored)[kAnchorKey]["ulIpv4"] = *n4_result->ul_ipv4;
                            }
                            (*stored)[kAnchorKey][kTrafficEndpointKey] = upf->traffic_endpoints;
                        }
                        (*stored)[kTrafficEndpointKey] = n3_upf.traffic_endpoints;
                        if (!tai.is_null()) {
                            (*stored)[kTaiKey] = tai;
                        }
                        (*stored)["upSeid"] = n3.up_seid;
                        if (!sdf_flows.empty()) { // ADR-0745
                            (*stored)["sdfFlows"] = smf::pcc::to_json(sdf_flows);
                        }
                        // Also for the flows that come later (ADR-0883).
                        json grants = json::object();
                        for (const auto& [rg, octets] : granted_by_rg) {
                            grants[std::to_string(rg)] = octets;
                        }
                        (*stored)["grantedByRg"] = grants;
                        json time_grants_json = json::object(); // ADR-0806
                        for (const auto& [rg, seconds] : granted_time_by_rg) {
                            time_grants_json[std::to_string(rg)] = seconds;
                        }
                        (*stored)["grantedTimeByRg"] = time_grants_json;
                        (*stored)["cpSeid"] = n3.cp_seid;        // ADR-0464: LI CC-TF
                        dl_refs.put(n3.cp_seid, sm_context_ref); // ADR-0660
                        (*stored)["cpAddress"] = smf_node_address();
                        if (smf_n4u.has_value()) {
                            (*stored)[kSmfN4uTeidKey] = smf_n4u->teid;
                        }
                        (*stored)["upfIp"] = n3_upf.ipv4;
                        (*stored)["upfId"] = n3_upf.id;
                        // ADR-0328: Update QER from now on, not Create QER. ADR-0830: there is
                        // always one.
                        (*stored)["qerInstalled"] = true;
                        if (n3.ul_teid.has_value()) {
                            (*stored)["ulTeid"] = *n3.ul_teid;
                        }
                        if (n3.ul_ipv4.has_value()) {
                            (*stored)["ulIpv4"] =
                                std::vector<std::uint8_t>(n3.ul_ipv4->begin(), n3.ul_ipv4->end());
                        }
                        if (vn_group != nullptr) { // ADR-0929
                            (*stored)[kVnGroupKey] = {{"instance", vn_group->instance},
                                                      {"n6", vn_group->n6}};
                        }
                        sm_contexts.update(sm_context_ref, *stored);
                        if (vn_group != nullptr && ue_ipv4.has_value()) {
                            vn_groups.add(sm_context_ref, vn_group->instance, upf->ipv4, *ue_ipv4);
                        }
                    }
                }
            } else {
                spdlog::warn("smf: no UPF Sx Association established yet, skipping N4 Session "
                             "Establishment for pduSessionId {} (require_upf is false)",
                             *body->pduSessionId);
            }

            // ADR-0038: the real TS 23.502 §4.3.2.2.1 step 11 -- SMF decodes the UE's actual PDU
            // Session Establishment Request (forwarded by AMF as n1SmMsg, ADR-0038, not the
            // opaque-and-dropped gap ADR-0036 disclosed), builds a real Accept using PCF's actual
            // QoS decision above (not fabricated), and delivers it to the UE via AMF's
            // Namf_Communication N1N2MessageTransfer -- the real mechanism (TS29518_
            // Namf_Communication.yaml), not a field on this response. Best-effort: any failure
            // here is logged, not fatal to CreateSMContext's own 201 -- matches TS 23.502's real
            // procedure, where N1N2MessageTransfer happens after CreateSMContext already returned.
            if (body->n1SmMsg.has_value()) {
                std::vector<std::uint8_t> n1_sm_bytes;
                bool found_n1_sm = false;
                if (const auto content_type_it = req.headers.find("content-type");
                    content_type_it != req.headers.end()) {
                    if (auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
                        parts.has_value()) {
                        for (const auto& part : *parts) {
                            if (part.content_id.has_value() &&
                                *part.content_id == body->n1SmMsg->contentId) {
                                n1_sm_bytes.assign(part.body.begin(), part.body.end());
                                found_n1_sm = true;
                                break;
                            }
                        }
                    }
                }
                const auto req_info = found_n1_sm
                                          ? smf::nas5gsm::decode_establishment_request(n1_sm_bytes)
                                          : std::nullopt;
                if (!req_info.has_value()) {
                    spdlog::warn(
                        "smf: SUPI {} pduSessionId {} -- n1SmMsg referenced but its binary "
                        "part was missing or not a PDU Session Establishment Request, no "
                        "Accept sent",
                        *body->supi,
                        *body->pduSessionId);
                } else {
                    // Sourced from PCF's real SmPolicyDecision.sessRules (built above), not
                    // fabricated -- falls back to nas_5gsm_codec's own disclosed defaults only if
                    // PCF returned no session rule at all.
                    // ADR-0308: the SAME values installed as a QER above, so the rate the UE is
                    // told and the rate UPF enforces are one decision rather than two reads that
                    // could diverge.
                    std::string ambr_ul = policy_ambr_ul.value_or("1 Mbps");
                    std::string ambr_dl = policy_ambr_dl.value_or("1 Mbps");
                    // ADR-0642: `flow` (default_qos_flow_from, above the N4 establishment) is
                    // the one QoS flow the NAS Accept, the N2 transfer and the session QER carry.
                    const std::uint8_t qfi = flow.qfi;

                    // ADR-0655: the selected type, its PDU address and the #50/#51 cause.
                    smf::nas5gsm::PduAddress pdu_address;
                    pdu_address.pdu_session_type = type_sel.selected;
                    pdu_address.ipv4 = ue_ipv4;
                    if (ue_ipv6.has_value()) {
                        pdu_address.ipv6_interface_id = ue_ipv6->interface_id;
                    }
                    // ADR-0745: the SDF flows' QoS rules and QoS flow descriptions go in the same
                    // Accept (TS 24.501 8.3.2.1, TS 23.502 4.3.2.2.1 step 11).
                    std::vector<smf::nas5gsm::QosRule> extra_rules;
                    std::vector<smf::nas5gsm::QosFlowDescription> extra_descriptions;
                    for (std::size_t i = 0; i < sdf_flows.size(); ++i) {
                        extra_rules.push_back(smf::pcc::nas_qos_rule(sdf_flows[i], i));
                        extra_descriptions.push_back(
                            smf::pcc::nas_qos_flow_description(sdf_flows[i]));
                    }
                    std::vector<std::uint8_t> accept_bytes;
                    if (sdf_flows.empty()) {
                        accept_bytes =
                            smf::nas5gsm::encode_establishment_accept(req_info->pdu_session_id,
                                                                      req_info->pti,
                                                                      ambr_ul,
                                                                      ambr_dl,
                                                                      qfi,
                                                                      pdu_address,
                                                                      type_sel.accept_cause);
                    } else if (auto with_flows = smf::nas5gsm::encode_establishment_accept(
                                   req_info->pdu_session_id,
                                   req_info->pti,
                                   ambr_ul,
                                   ambr_dl,
                                   qfi,
                                   pdu_address,
                                   type_sel.accept_cause,
                                   extra_rules,
                                   extra_descriptions);
                               with_flows.has_value()) {
                        accept_bytes = std::move(*with_flows);
                    } else {
                        spdlog::warn("smf: SDF QoS rules of pduSessionId {} cannot be encoded in "
                                     "NAS; the Accept carries the default rule only",
                                     *body->pduSessionId);
                        accept_bytes =
                            smf::nas5gsm::encode_establishment_accept(req_info->pdu_session_id,
                                                                      req_info->pti,
                                                                      ambr_ul,
                                                                      ambr_dl,
                                                                      qfi,
                                                                      pdu_address,
                                                                      type_sel.accept_cause);
                    }
                    // ADR-0818: P-CSCF address delivery (TS 23.501 5.16.3.4), when the UE asked.
                    smf::epco::Ipv4List pcscf_for_ue;
                    smf::epco::Ipv4List dns_for_ue;
                    if (const auto ims = pcscf.load();
                        body->dnn == ims->dnn && smf::epco::requests_pcscf_ipv4(n1_sm_bytes)) {
                        pcscf_for_ue = ims->ipv4_addresses;
                        spdlog::info("smf: pduSessionId {} on DNN {}: UE requested P-CSCF IPv4 "
                                     "addresses, {} sent",
                                     *body->pduSessionId,
                                     ims->dnn,
                                     ims->ipv4_addresses.size());
                    }
                    // ADR-0924: whether the I-SMF may let traffic leave near the UE.
                    const auto local_offloading =
                        anchored != nullptr && anchored->easdf.has_value() && ue_ipv4.has_value()
                            ? smf::edge::offloading_allowed(*edge_dns.settings(), *body->dnn)
                            : json();
                    const bool at_i_smf = !local_offloading.is_null();
                    // ADR-0913: the EASDF as the DNS server (TS 23.548 6.2.3.2.2), or those of the
                    // DNN.
                    if (ue_ipv4.has_value() && smf::epco::requests_dns_ipv4(n1_sm_bytes)) {
                        const auto edge = edge_dns.settings();
                        if (const auto it = edge->dns.find(*body->dnn); it != edge->dns.end()) {
                            dns_for_ue = it->second;
                        }
                        std::vector<const smf::edge::Site*> sites;
                        if (at_i_smf) { // TS 23.548 6.10.2.2: it has the EASDF
                            dns_for_ue = {*anchored->easdf};
                        } else if (edge->used_for(*body->dnn)) {
                            for (const auto& site : edge->sites) {
                                if (upf_pool.select(snssai, *body->dnn, tai, {}, site.dnai)
                                        .has_value()) {
                                    sites.push_back(&site);
                                }
                            }
                        }
                        if (!sites.empty()) {
                            const auto made = edge_dns.create(
                                smf::edge::dns_context(smf::UeIpPool::to_string(*ue_ipv4),
                                                       *body->dnn,
                                                       snssai,
                                                       self_base_url + kApiRoot + "/sm-contexts/" +
                                                           sm_context_ref + "/easdf-notify",
                                                       sites));
                            auto stored = sm_contexts.get(sm_context_ref);
                            if (made.has_value() && stored.has_value()) {
                                dns_for_ue = {made->dns_server};
                                (*stored)[kDnsContextKey] = made->uri;
                                sm_contexts.update(sm_context_ref, *stored);
                            }
                        }
                    }
                    smf::epco::append_servers(accept_bytes, pcscf_for_ue, dns_for_ue);
                    if (drone != nullptr) { // TS 24.501 6.4.1.3
                        smf::append_service_level_aa(accept_bytes, drone->for_ue);
                    }

                    if (auto stored = sm_contexts.get(sm_context_ref); stored.has_value()) {
                        (*stored)["qosFlow"] = qos_flow_record(flow, ambr_ul, ambr_dl);
                        sm_contexts.update(sm_context_ref, *stored);
                        // ADR-0922: the serving SMF tells the UE and the gNB, and its UPF is where
                        // the downlink goes.
                        bool told = false;
                        if (anchored != nullptr) {
                            std::vector<smf::n2::QosFlowSetup> all_flows{flow};
                            for (const auto& f : sdf_flows) {
                                all_flows.push_back(f.qos);
                            }
                            const auto uplink = uplink_tunnel_from(*stored);
                            const auto error =
                                point_downlink_at(pfcp_peer,
                                                  sm_contexts,
                                                  sm_context_ref,
                                                  {anchored->serving.teid, anchored->serving.ipv4},
                                                  "Session Modification (N9 to the serving UPF)",
                                                  /*end_marker=*/false);
                            auto created =
                                error.has_value() || !uplink.has_value()
                                    ? std::nullopt
                                    : smf::n16::created_data(accept_bytes,
                                                             all_flows,
                                                             ambr_ul,
                                                             ambr_dl,
                                                             ue_ipv6_prefix_text,
                                                             {.nf_instance_id = smf_instance_id,
                                                              .tunnel = *uplink,
                                                              .home_routed = anchored->home_routed},
                                                             anchored->n1_info);
                            if (!created.has_value()) {
                                if (stored->contains(kDnsContextKey)) {
                                    edge_dns.remove(stored->at(kDnsContextKey).get<std::string>());
                                }
                                release_user_plane_and_charging(
                                    *release_deps_of_create, sm_context_ref, *stored);
                                delete_sm_policy(*release_deps_of_create, *stored);
                                sm_contexts.remove(sm_context_ref);
                                return refuse(38, // "network failure"
                                              "No way to the UPF of the other SMF",
                                              error.value_or("no F-TEID of the UPF here"));
                            }
                            anchored->created = std::move(*created);
                            if (at_i_smf) {
                                anchored->created["localOffloadMgtInfo"] = local_offloading;
                                if (auto now = sm_contexts.get(sm_context_ref); now.has_value()) {
                                    (*now)[kISmfDnsKey] =
                                        smf::UeIpPool::to_string(*anchored->easdf);
                                    sm_contexts.update(sm_context_ref, *now);
                                }
                            }
                            told = true;
                        } else if (send_accept_via_amf(
                                       *release_deps_of_create, *stored, accept_bytes)) {
                            n1n2_transfer_counter->Add(1);
                            told = true;
                        }
                        // ADR-0463: "the SMF sends PDU SESSION ESTABLISHMENT ACCEPT" (TS 33.128
                        // 6.2.3.2.2) is the LI establishment trigger -- recorded here, read by the
                        // route wrapper that owns the POI.
                        if (auto accepted = sm_contexts.get(sm_context_ref);
                            told && accepted.has_value()) {
                            (*accepted)["acceptSent"] = true;
                            sm_contexts.update(sm_context_ref, *accepted);
                        }
                    }
                }
            }

            sbi_gen::SmContextCreatedData_Nsmf_PDUSession resp_data;
            resp_data.pduSessionId = body->pduSessionId;
            resp_data.sNssai = body->sNssai;
            json j = resp_data;
            sbi_core::http2::Response resp;
            ue_ip_lease.committed = true;
            slice_place.keep();
            subscriptions.watch(sm_context_ref, subscribed); // ADR-0876
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kApiRoot) + "/sm-contexts/" + sm_context_ref);
            resp.body = j.dump();
            return resp;
        };

    ReleaseDeps release_deps{sm_contexts,
                             ue_ip_pool,
                             pfcp_peer,
                             cp_seid_sessions,
                             pcf_client,
                             pcf_oauth,
                             pcf_base_url,
                             chf_client,
                             chf_oauth,
                             chf_base_url,
                             amf_client,
                             amf_oauth,
                             amf_base_url,
                             amf_client,
                             smf_instance_id,
                             charging_sessions,
                             charging_update_queue,
                             li_poi,
                             *n4_session_deletion_counter,
                             *pcf_sm_policy_delete_counter,
                             *chf_charging_data_release_counter,
                             *release_command_counter,
                             *release_completed_counter,
                             ee_deps,
                             dl_refs,
                             usage_reporting_mode,
                             blocked_flows,
                             charging_update_retries,
                             subscriptions,
                             upf_pool,
                             slice_places};
    smf::handover::Later path_changes; // ends before what it uses
    release_deps.path_changes = &path_changes;
    release_deps.policy_updates = pcf_policy_update_counter.get();
    release_deps.policy_enforced = pcf_policy_enforced_counter.get();
    release_deps.edge = &edge_dns;
    release_deps.vn_groups = &vn_groups;
    release_deps.peers = &peer_smfs;
    release_deps.charging_enabled = charging_enabled;
    release_deps.self_base_url = self_base_url;
    release_deps_of_create = &release_deps;
    // ADR-0924: what this SMF sends the UPF of an I-SMF goes to the I-SMF.
    pfcp_peer.set_elsewhere([&release_deps](const auto& address, const auto& pdu) {
        return ask_i_smf(release_deps, address, pdu);
    });
    const std::unique_ptr<smf::PfcpPeer, void (*)(smf::PfcpPeer*)> stop_elsewhere(
        &pfcp_peer, [](smf::PfcpPeer* p) { p->set_elsewhere(nullptr); });
    NetworkReleases network_releases(release_deps);
    subscriptions.start([&network_releases](const std::string& ref, std::uint8_t sm_cause) {
        network_releases.end(ref, sm_cause);
    });
    // Stops before `network_releases` goes.
    const std::unique_ptr<smf::SessionSubscriptions, void (*)(smf::SessionSubscriptions*)>
        stop_subscriptions(&subscriptions, [](smf::SessionSubscriptions* s) { s->stop(); });
    // ADR-0873: the sessions of the run before. Those of a UPF go on once it has said that it has
    // them; usage reports that were on their way to the CHF are sent again.
    for (const auto& [ref, stored] : restored_sessions) {
        const bool at_upf = stored.contains("upSeid") && stored.contains("upfIp");
        if (at_upf) {
            if (!(is_anchored(stored) && stored.contains(kAnchorKey))) { // ADR-0924: the I-SMF's
                upf_pool.restored(
                    {stored.value("upfId", std::string{}), stored.at("upfIp").get<std::string>()});
            }
            if (const auto anchor = stored.find(kAnchorKey); anchor != stored.end()) {
                upf_pool.restored({anchor->value("upfId", std::string{}),
                                   anchor->at("upfIp").get<std::string>()});
            }
        }
        if (stored.value("releasePending", false) || waits_for_uss(stored) ||
            (!at_upf && require_upf)) {
            network_releases.finish(ref);
        } else if (!is_passed_on(stored)) {
            subscriptions.watch(ref, subscribed_session_from(stored)); // ADR-0876
        }
        if (const auto member = smf::UeIpPool::parse(stored.value("ueIpv4", std::string{}));
            at_upf && stored.contains(kVnGroupKey) && member.has_value()) { // ADR-0929
            vn_groups.add(ref,
                          stored.at(kVnGroupKey).at("instance").get<std::string>(),
                          stored.at("upfIp").get<std::string>(),
                          *member);
        }
        if (is_anchored(stored)) {
            peer_smfs.sessions.put(
                stored.value("supi", std::string{}), stored.value("pduSessionId", 0), ref);
        }
    }
    vn_groups.start();
    const auto unfinished = charging_sessions.unfinished();
    for (const auto& report : unfinished) {
        report_retries.at(report.ref, std::chrono::steady_clock::now());
    }
    if (state.kept()) {
        spdlog::info("smf: {} PDU session(s) restored, {} usage report(s) sent to the CHF again",
                     restored_sessions.size(),
                     unfinished.size());
    }

    // ADR-0262: TS 28.552 clause 5.3.1.3-5, taken around the real handler.
    //
    // Where "receipt" begins, stated as a reading rather than left implicit: §5.3.1.3(c) says
    // "on receipt by the SMF from AMF of Nsmf_PDUSession_CreateSMContext Request". A request that
    // fails the OAuth2 check is not a CreateSMContext Request from AMF -- it is an unauthenticated
    // caller -- so 401 is counted as neither a request nor a failure. Everything past
    // authentication is counted, including a request whose body will not parse.
    //
    // This also FIXES a real defect rather than only adding counters: the pre-existing
    // `smf_create_sm_context_total` increments AFTER validation, so it silently under-counts every
    // request rejected during validation and never matched §5.3.1.3's own definition. It is left
    // in place, unchanged, as the "reached the point of allocating an SM context ref" counter it
    // actually is -- renaming or repurposing it would break existing dashboards -- and the
    // spec-named counter above is the one that means what 28.552 says.
    const auto create_session = [create_sm_context_inner,
                                 &pdu_session_creation_req_counter,
                                 &pdu_session_creation_succ_counter,
                                 &pdu_session_creation_fail_counter,
                                 &li_poi,
                                 &sm_contexts,
                                 &ee_deps](const sbi_core::http2::Request& req,
                                           AnchorCall* anchored,
                                           const AuthorizedDrone* drone) {
        auto resp = create_sm_context_inner(req, anchored, drone);
        if (resp.status == 401) {
            return resp;
        }

        // Filter/subcounter values come from the request itself. `requestType` is OPTIONAL in
        // SmContextCreateData (checked against the YAML, not assumed), so an absent one is
        // reported as the literal "absent" rather than defaulted to a real RequestType value
        // this project would then be inventing.
        std::string plmn = "unknown";
        std::string snssai = "unknown";
        std::string req_type = "absent";
        std::optional<json> li_body; // the CreateSMContext JSON part, for the LI POI (ADR-0463)
        const auto content_type_it = req.headers.find("content-type");
        const auto parts =
            content_type_it != req.headers.end() &&
                    sbi_core::multipart::is_multipart_related(content_type_it->second)
                ? sbi_core::multipart::parse(content_type_it->second, req.body)
                : tl::expected<std::vector<sbi_core::multipart::Part>, std::string>(
                      tl::unexpect, "not multipart");
        if (parts.has_value() && !parts->empty()) {
            try {
                const auto body = json::parse((*parts)[0].body);
                li_body = body;
                if (body.contains("servingNetwork")) {
                    const auto& sn = body.at("servingNetwork");
                    if (sn.contains("mcc") && sn.contains("mnc")) {
                        plmn =
                            sn.at("mcc").get<std::string>() + "-" + sn.at("mnc").get<std::string>();
                    }
                }
                if (body.contains("sNssai")) {
                    const auto& sn = body.at("sNssai");
                    snssai = std::to_string(sn.value("sst", 0));
                    if (sn.contains("sd")) {
                        snssai += "-" + sn.at("sd").get<std::string>();
                    }
                }
                if (body.contains("requestType")) {
                    req_type = body.at("requestType").get<std::string>();
                }
            } catch (const nlohmann::json::exception&) {
                // Leave the "unknown" defaults: an unparseable body is still a received
                // request per §5.3.1.3(c), and is counted as one below.
            }
        }

        if (anchored == nullptr && drone == nullptr) { // 5.3.1.3 counts the AMF's requests
            pdu_session_creation_req_counter->Add(
                1, {{"plmn", plmn}, {"snssai", snssai}, {"reqType", req_type}});
        }
        if (const auto loc = resp.headers.find("location");
            resp.status == 201 && drone == nullptr && loc != resp.headers.end()) {
            const auto stored =
                sm_contexts.get(loc->second.substr(loc->second.find_last_of('/') + 1));
            if (stored.has_value() && waits_for_uss(*stored)) {
                return resp; // it is set up, or refused, when the USS has answered
            }
        }
        if (resp.status == 201) {
            // ADR-0662: PDU_SES_EST and the UPF_EVENT relay for the new session.
            if (const auto loc = resp.headers.find("location"); loc != resp.headers.end()) {
                const auto ref = loc->second.substr(loc->second.find_last_of('/') + 1);
                if (const auto stored = sm_contexts.get(ref); stored.has_value()) {
                    on_session_established(ee_deps, smf::ee::session_info(ref, *stored));
                }
            }
            if (anchored == nullptr) {
                pdu_session_creation_succ_counter->Add(
                    1, {{"plmn", plmn}, {"snssai", snssai}, {"reqType", req_type}});
            }

            // ADR-0463: TS 33.128 6.2.3.2.2 -- the PDU session is active once the SMF has sent
            // the Accept. The session's UPF tunnel is the one N4 establishment allocated (sm
            // context).
            if (li_poi && li_body.has_value()) {
                smf::LiSession li = smf::li_session_from_create(*li_body);
                std::string ref;
                if (const auto loc = resp.headers.find("location"); loc != resp.headers.end()) {
                    ref = loc->second.substr(loc->second.find_last_of('/') + 1);
                }
                if (auto ctx = sm_contexts.get(ref); ctx.has_value()) {
                    smf::li_set_tunnel(li, *ctx);
                    (*ctx)["li"] = smf::li_context_record(li);
                    const bool accept_sent = ctx->value("acceptSent", false);
                    sm_contexts.update(ref, *ctx);
                    if (accept_sent) {
                        li_poi->report_establishment(li);
                    }
                }
            }
        } else {
            // ADR-0463: TS 33.128 6.2.3.2.6 -- a refused establishment for a target UE. #26 for
            // an overload (503), #31 "request rejected, unspecified" otherwise: this SMF
            // returns a ProblemDetails to the AMF and sends the UE no 5GSM cause of its own, so
            // the cause is an implementation-defined mapping, not a value taken off the wire
            // (disclosed).
            if (li_poi && li_body.has_value()) {
                smf::LiUnsuccessful failure;
                failure.session = smf::li_session_from_create(*li_body);
                failure.has_pdu_session_id = failure.session.pdu_session_id != 0;
                failure.five_gsm_cause = resp.status == 503 ? 26 : 31;
                li_poi->report_unsuccessful(failure);
            }
            // §5.3.1.5's subcounter is "per rejection cause". This build's rejection cause is
            // the ProblemDetails `title` it already returns -- a real value carried on the
            // wire, not a parallel taxonomy invented for metrics.
            std::string cause = "status-" + std::to_string(resp.status);
            try {
                const auto problem = json::parse(resp.body);
                if (problem.contains("title")) {
                    cause = problem.at("title").get<std::string>();
                }
            } catch (const nlohmann::json::exception&) {
            }
            if (anchored == nullptr) {
                pdu_session_creation_fail_counter->Add(1, {{"plmn", plmn}, {"cause", cause}});
            }
        }
        return resp;
    };

    // TS 23.256 5.2.3.2 and 5.2.4.1: what the answer of the USS leads to.
    const auto after_uuaa = [&](const smf::SessionUuaa::Session& session,
                                const uas::UavLoginStep& result) {
        const auto& ref = session.ref;
        const auto stored = sm_contexts.get(ref);
        if (!stored.has_value() || stored->value("releasePending", false)) {
            return; // released meanwhile
        }
        const bool success = result.result == uas::UavLoginResult::Success;
        const auto for_ue =
            uas::encode_service_level_aa(smf::result_for_ue(result, session.only_c2));
        const json record{{"gpsi", session.login.gpsi},
                          {"deviceId", result.authorized_id},
                          {"corrId", result.notify_corr_id},
                          {"onlyC2", session.only_c2}};
        const auto tell = [&](const std::vector<std::uint8_t>& message) {
            return send_to_ue(release_deps, *stored, message);
        };
        if (session.modification_pti.has_value()) { // TS 23.256 5.2.5.2.2: the session stays
            spdlog::info("smf: smContextRef {}: its USS {} C2 communication",
                         ref,
                         success ? "authorized" : "did not authorize");
            tell(success ? smf::service_level_aa_modification(
                               session.pdu_session_id, *session.modification_pti, for_ue)
                         : smf::modification_reject(session.pdu_session_id,
                                                    *session.modification_pti,
                                                    kUserAuthenticationFailed));
            return;
        }
        if (session.again) {
            if (success) {
                spdlog::info("smf: smContextRef {}: its USS authorized the UAV again", ref);
                sm_contexts.merge(ref, {{kUuaaKey, record}});
                tell(smf::service_level_aa_modification(session.pdu_session_id, 0, for_ue));
            } else if (result.result == uas::UavLoginResult::Failure) {
                spdlog::info("smf: smContextRef {} ends, its USS refuses the UAV", ref);
                network_releases.end(ref, kUserAuthenticationFailed, std::nullopt, for_ue);
            } else { // the USS can still take the authorization back
                spdlog::warn("smf: smContextRef {} stays without a new authentication", ref);
            }
            return;
        }
        // The AMF first: the UE may ask for the same session as soon as it hears.
        const auto refuse = [&](const std::vector<std::uint8_t>& message) {
            notify_sm_context_released(release_deps, ref, *stored);
            tell(message);
            if (sm_contexts.get(ref).has_value()) {
                remove_sm_context(release_deps, ref, *stored);
            }
        };
        if (success) {
            const AuthorizedDrone drone{.ref = ref, .record = record, .for_ue = for_ue};
            spdlog::info(
                "smf: smContextRef {}: its USS authorized the UAV {}", ref, result.authorized_id);
            const auto resp = create_session(*session.request, nullptr, &drone);
            if (resp.status == 201) {
                return;
            }
            // The AMF has its answer already: the UE gets its refusal as any other message.
            const auto type = resp.headers.find("content-type");
            const auto read = read_with_n1(
                type == resp.headers.end() ? std::string{} : type->second, resp.body, "n1SmMsg");
            constexpr std::uint8_t kNetworkFailure = 38;
            refuse(read.has_value() && !read->n1.empty()
                       ? read->n1
                       : smf::nas5gsm::encode_establishment_reject(
                             session.pdu_session_id,
                             extract_request_pti(*session.request).value_or(0),
                             kNetworkFailure));
        } else {
            spdlog::warn(
                "smf: PDU SESSION REFUSED for smContextRef {} -- its USS did not authorize "
                "the UAV {} (5GSM cause #{})",
                ref,
                session.login.device_id,
                static_cast<int>(kUserAuthenticationFailed));
            auto reject = smf::nas5gsm::encode_establishment_reject(
                session.pdu_session_id,
                extract_request_pti(*session.request).value_or(0),
                kUserAuthenticationFailed);
            smf::append_service_level_aa(reject, for_ue);
            refuse(reject);
        }
    };
    std::optional<smf::SessionUuaa> uuaa; // ends before what it uses
    if (uuaa_settings->enabled) {
        const sbi_core::http2::TlsConfig tls{
            .cert_path = CERTS_DIR "/smf/cert.pem",
            .key_path = CERTS_DIR "/smf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
        };
        uuaa.emplace(
            std::make_unique<uas::UavAuthentication>(
                nf_config::require<std::string>(config, "nef_base_url", "SMF_NEF_BASE_URL"),
                nrf_base_url,
                smf_instance_id,
                kNfType,
                tls,
                uuaa_settings->timeout),
            uuaa_settings->t3594,
            [&](const std::string& ref, const smf::Bytes& message) {
                const auto stored = sm_contexts.get(ref);
                return stored.has_value() && send_to_ue(release_deps, *stored, message);
            },
            after_uuaa);
        session_uuaa = &*uuaa;
    }

    // ADR-0922: the N4 session that passes the packets on, at a UPF near the UE, and an SM context
    // with it.
    struct Relay {
        std::string ref;
        json context;
        smf::ulcl::Tunnel from_anchor;
    };
    const auto open_relay = [&](const sbi_gen::SmContextCreateData_Nsmf_PDUSession& asked,
                                const json& snssai) -> tl::expected<Relay, std::string> {
        json tai;
        if (asked.ueLocation.has_value()) {
            const json location = json(*asked.ueLocation);
            for (const char* access : {"nrLocation", "eutraLocation"}) {
                if (const auto it = location.find(access); it != location.end()) {
                    tai = it->at("tai");
                    break;
                }
            }
        }
        std::optional<N4EstablishmentResult> n4;
        std::vector<std::string> failed_upfs;
        auto upf = upf_pool.select(snssai, /*dnn=*/"", tai);
        while (upf.has_value()) {
            n4 = send_n4_session_establishment(pfcp_peer,
                                               upf->ipv4,
                                               static_cast<std::uint8_t>(*asked.pduSessionId),
                                               smf::relay::establishment_rules(),
                                               {},
                                               {});
            if (n4.has_value() && n4->tunnels.contains(smf::relay::kFromGnbPdrId) &&
                n4->tunnels.contains(smf::ulcl::kFromAnchorPdrId)) {
                break;
            }
            if (n4.has_value()) {
                perform_n4_session_deletion(pfcp_peer, upf->ipv4, n4->up_seid);
                n4.reset();
            }
            failed_upfs.push_back(upf->ipv4);
            upf = upf_pool.select(snssai, "", tai, failed_upfs);
        }
        if (!n4.has_value()) {
            return tl::make_unexpected("No UPF takes S-NSSAI " + snssai.dump() +
                                       (tai.is_null() ? "" : " in " + tai.dump()));
        }
        const auto from_gnb = n4->tunnels.at(smf::relay::kFromGnbPdrId);
        Relay out;
        out.from_anchor = n4->tunnels.at(smf::ulcl::kFromAnchorPdrId);
        out.context = {
            {"supi", *asked.supi},
            {"pduSessionId", *asked.pduSessionId},
            {"dnn", *asked.dnn},
            {"sNssai", snssai},
            {"anType", asked.anType.value},
            {"servingNetwork",
             json{{"mcc", asked.servingNetwork.mcc}, {"mnc", asked.servingNetwork.mnc}}},
            {"smContextStatusUri", asked.smContextStatusUri},
            {"upSeid", n4->up_seid},
            {"cpSeid", n4->cp_seid},
            {"cpAddress", smf_node_address()},
            {"upfIp", upf->ipv4},
            {"upfId", upf->id},
            {"ulTeid", from_gnb.teid},
            {"ulIpv4", std::vector<std::uint8_t>(from_gnb.ipv4.begin(), from_gnb.ipv4.end())},
            // The downlink rule is there and has no QER: only its gNB tunnel changes.
            {"qerInstalled", true},
            {smf::handover::kDownlinkInstalledKey, true}};
        if (!tai.is_null()) {
            out.context[kTaiKey] = tai;
        }
        out.ref = sm_contexts.create(out.context);
        dl_refs.put(n4->cp_seid, out.ref);
        return out;
    };

    // N38, TS 23.502 4.23.4.3 steps 3 to 9 and 4.23.3 case e: the UE has left the area of the
    // V-SMF or I-SMF that `smContextRef` names, and this SMF takes its place. The anchor keeps the
    // session as it is.
    const auto take_over = [&](const sbi_core::http2::Request& req) {
        sbi_core::http2::Response err;
        const auto read =
            read_request_with_n1<sbi_gen::SmContextCreateData_Nsmf_PDUSession>(req, "", err);
        if (!read.has_value()) {
            return err;
        }
        const auto& asked = read->first;
        const auto refuse = [&](int status,
                                const std::string& title,
                                const std::string& detail,
                                const std::string& cause) {
            spdlog::warn(
                "smf: a session of another serving SMF was not taken over: {}: {}", title, detail);
            return sbi_core::http2::Response::json(
                status,
                json{{"error",
                      {{"status", status}, {"title", title}, {"detail", detail}, {"cause", cause}}}}
                    .dump());
        };
        if (!asked.supi.has_value() || !asked.pduSessionId.has_value() || !asked.dnn.has_value() ||
            !asked.sNssai.has_value()) {
            return refuse(400,
                          "Missing mandatory IE",
                          "supi, pduSessionId, dnn and sNssai are needed",
                          "MANDATORY_IE_MISSING");
        }
        // Step 4: Nsmf_PDUSession_Context.
        sbi_gen::SmContextRetrieveData query{};
        query.smContextType = sbi_gen::SmContextType{};
        query.smContextType->value = sbi_gen::SmContextType::SM_CONTEXT;
        const auto old = peer_smfs.send({{"uri", *asked.smContextRef}}, "/retrieve", json(query));
        const auto found = old.has_value() ? json::parse(old->body, nullptr, false) : json(nullptr);
        if (!old.has_value() || old->status != 200 || !found.is_object() ||
            !found.contains("smContext")) {
            return refuse(504,
                          "No SM context from the other SMF",
                          old.has_value() ? std::to_string(old->status) : old.error(),
                          "PEER_NOT_RESPONDING");
        }
        const auto& sm_context = found.at("smContext");
        const auto known = smf::n16::read_sm_context(sm_context);
        if (!known.has_value() || sm_context.at("pduSessionId") != *asked.pduSessionId) {
            return refuse(500,
                          "The SM context of the other SMF cannot be used",
                          known.has_value() ? "it is of another PDU session" : known.error(),
                          "SYSTEM_FAILURE");
        }
        if (sm_context.value("localOffloadingMgtAllowedInd", false)) {
            // ADR-0924: the UE's DNS server and the way out near it are the other I-SMF's.
            return refuse(403,
                          "The session uses servers near the other SMF",
                          "a change of the I-SMF with local offloading management is not built",
                          "MODIFICATION_NOT_ALLOWED");
        }
        json peer{{"anchor", true},
                  {"homeRouted", known->home_routed},
                  {"key", sbi_core::generate_uuid_v4()},
                  {"uri", known->resource}};
        if (known->home_routed) {
            const auto* home = home_chfs.network_of(*asked.supi);
            if (home == nullptr) {
                return refuse(500,
                              "No agreement with the home network",
                              "partner_networks does not have the network of " + *asked.supi,
                              "UNSPECIFIED_NF_FAILURE");
            }
            peer["network"] = sbi_core::roaming::network_id(home->plmn_id);
        }
        // Steps 5 and 6. Packets wait at the new UPF until the gNB has its tunnel.
        auto relay = open_relay(asked, json(*asked.sNssai));
        if (!relay.has_value()) {
            return refuse(500, "No UPF for this session", relay.error(), "INSUFFICIENT_RESOURCES");
        }
        auto& context = relay->context;
        const auto undo = [&] {
            release_user_plane_and_charging(release_deps, relay->ref, context);
            sm_contexts.remove(relay->ref);
        };
        const bool activate = asked.upCnxState.has_value() &&
                              asked.upCnxState->value == sbi_gen::UpCnxState::ACTIVATING;
        const auto& ambr = sm_context.at("sessionAmbr");
        std::vector<smf::n2::QosFlowSetup> others;
        for (std::size_t i = 1; i < known->flows.size(); ++i) {
            others.push_back(known->flows[i].qos);
        }
        context[kPeerSmfKey] = peer;
        context[kPassedTypeKey] = sm_context.at("pduSessionType");
        context["qosFlow"] = qos_flow_record(known->flows.front().qos,
                                             ambr.at("uplink").get<std::string>(),
                                             ambr.at("downlink").get<std::string>());
        context[kPassedFlowsKey] = smf::n16::to_json(others);
        context[kPassedContextKey] = sm_context;
        if (!deactivate_user_plane(
                pfcp_peer, context, "Session Modification (buffer until the gNB has a tunnel)") ||
            !send_n4_modification(pfcp_peer,
                                  context,
                                  smf::relay::uplink_to(known->anchor),
                                  "Session Modification (N9 to the anchor UPF)")) {
            undo();
            return refuse(
                500, "The UPF did not take the rules", context.at("upfIp"), "SYSTEM_FAILURE");
        }
        if (activate) {
            context[smf::dl_paging::kUpCnxStateKey] = sbi_gen::UpCnxState::ACTIVATING;
        }
        // Before the anchor knows this SMF, which it may call at once.
        sm_contexts.update(relay->ref, context);
        // Step 8.
        json update{{"requestIndication", "PDU_SES_MOB"}};
        const auto uri = (known->home_routed ? inter_plmn_api_root : self_base_url) +
                         kPassedSessions + "/" + relay->ref + "/" +
                         peer.at("key").get<std::string>();
        update[known->home_routed ? "vsmfPduSessionUri" : "ismfPduSessionUri"] = uri;
        update[known->home_routed ? "vsmfId" : "ismfId"] = smf_instance_id;
        update[known->home_routed ? "vcnTunnelInfo" : "icnTunnelInfo"] =
            smf::n16::tunnel_info(relay->from_anchor);
        if (asked.ueLocation.has_value()) {
            update["ueLocation"] = *asked.ueLocation;
        }
        if (activate) {
            update["upCnxState"] = "ACTIVATING";
        }
        const auto taken = peer_smfs.send(peer, "/modify", update);
        if (!taken.has_value() || (taken->status != 200 && taken->status != 204)) {
            undo();
            return refuse(504,
                          "The anchor SMF did not take this SMF",
                          taken.has_value() ? std::to_string(taken->status) : taken.error(),
                          "PEER_NOT_RESPONDING");
        }
        create_counter->Add(1);
        spdlog::info("smf: smContextRef {}: took PDU session {} of SUPI {} over from {}",
                     relay->ref,
                     *asked.pduSessionId,
                     *asked.supi,
                     *asked.smContextRef);

        sbi_gen::SmContextCreatedData_Nsmf_PDUSession out;
        out.pduSessionId = asked.pduSessionId;
        out.sNssai = asked.sNssai;
        sbi_core::http2::Response resp;
        if (activate) {
            out.upCnxState = sbi_gen::UpCnxState{};
            out.upCnxState->value = sbi_gen::UpCnxState::ACTIVATING;
            out.n2SmInfoType = sbi_gen::N2SmInfoType{};
            out.n2SmInfoType->value = sbi_gen::N2SmInfoType::PDU_RES_SETUP_REQ;
            out.n2SmInfo = sbi_gen::RefToBinaryData{};
            out.n2SmInfo->contentId = "n2SmInfo";
            sbi_core::multipart::Part json_part;
            json_part.content_type = "application/json";
            json_part.body = json(out).dump();
            const auto encoded = sbi_core::multipart::encode(
                {json_part, ngap_part("n2SmInfo", setup_request_transfer_from(context))});
            resp.headers.emplace("content-type", encoded.content_type_header);
            resp.body = encoded.body;
        } else {
            resp = sbi_core::http2::Response::json(201, json(out).dump());
        }
        resp.status = 201;
        resp.headers.emplace("location", std::string(kApiRoot) + "/sm-contexts/" + relay->ref);
        return resp;
    };

    // ADR-0922: the V-SMF or I-SMF of a session (TS 23.502 4.3.2.2.2, 4.23.5.1). It has a UPF that
    // passes the packets on; the anchor SMF decides everything else.
    const auto create_passed_on = [&](const sbi_core::http2::Request& req) {
        sbi_core::http2::Response err;
        auto read =
            read_request_with_n1<sbi_gen::SmContextCreateData_Nsmf_PDUSession>(req, "n1SmMsg", err);
        if (!read.has_value()) {
            return err;
        }
        const auto& [asked, n1_message] = *read;
        const auto request = smf::n16::read_request(n1_message);
        if (!request.has_value() || !asked.supi.has_value() || !asked.pduSessionId.has_value() ||
            !asked.dnn.has_value() || !asked.sNssai.has_value()) {
            return sbi_core::http2::problem_response(
                400,
                "Missing mandatory IE",
                "supi, pduSessionId, dnn, sNssai and a PDU SESSION ESTABLISHMENT REQUEST are "
                "needed for a session with another SMF",
                "MANDATORY_IE_MISSING");
        }
        const auto refuse =
            [&](std::uint8_t sm_cause, const std::string& title, const std::string& detail) {
                return refuse_session(*asked.supi,
                                      static_cast<std::uint8_t>(*asked.pduSessionId),
                                      request->pti,
                                      sm_cause,
                                      title,
                                      detail);
            };
        constexpr std::uint8_t kInsufficientResources = 26;
        constexpr std::uint8_t kNetworkFailure = 38;
        const bool home_routed = asked.hSmfUri.has_value();
        std::vector<std::string> anchors{home_routed ? *asked.hSmfUri : *asked.smfUri};
        const auto& more = home_routed ? asked.additionalHsmfUri : asked.additionalSmfUri;
        if (more.has_value()) {
            anchors.insert(anchors.end(), more->begin(), more->end());
        }
        json peer{
            {"anchor", true}, {"homeRouted", home_routed}, {"key", sbi_core::generate_uuid_v4()}};
        if (home_routed) {
            const auto* home = home_chfs.network_of(*asked.supi);
            if (home == nullptr) {
                return refuse(kNetworkFailure,
                              "No agreement with the home network",
                              "partner_networks does not have the network of " + *asked.supi);
            }
            peer["network"] = sbi_core::roaming::network_id(home->plmn_id);
        }

        const json snssai = json(*asked.sNssai);
        const smf::Turns::Turn turn(release_deps.turns,
                                    *asked.supi + "/" + std::to_string(*asked.pduSessionId));
        release_colliding_sessions(release_deps, asked); // ADR-0962
        auto relay = open_relay(asked, snssai);
        if (!relay.has_value()) {
            return refuse(kInsufficientResources, "No UPF for this session", relay.error());
        }
        auto& context = relay->context;
        const auto& ref = relay->ref;
        const auto undo = [&] {
            release_user_plane_and_charging(release_deps, ref, context);
            if (context.contains(kDnsContextKey)) {
                edge_dns.remove(context.at(kDnsContextKey).get<std::string>());
            }
            sm_contexts.remove(ref);
        };

        const auto uri = (home_routed ? inter_plmn_api_root : self_base_url) + kPassedSessions +
                         "/" + ref + "/" + peer.at("key").get<std::string>();
        auto data = smf::n16::create_data(asked,
                                          {.nf_instance_id = smf_instance_id,
                                           .uri = uri,
                                           .tunnel = relay->from_anchor,
                                           .home_routed = home_routed},
                                          *request);
        // ADR-0924, TS 23.548 6.10.2.2 step 2b: the UE needs the address of the EASDF, whose DNS
        // context is made before the UE has an address.
        auto offloading = offloading_wanted(release_deps, ref, context, asked);
        if (offloading.has_value()) {
            data["localOffloadMgtInfo"] = {
                {"localOffloadingMgtAllowedInd", true},
                {"easdfAddr",
                 {{"ipv4Addr", smf::UeIpPool::to_string(offloading->dns.dns_server)}}}};
        }
        tl::expected<sbi_core::http2::ClientResponse, std::string> answer =
            tl::make_unexpected("no SMF");
        std::string anchor_root;
        for (const auto& api : anchors) { // the next one only when one does not answer
            peer["uri"] = api;
            answer =
                peer_smfs.send(peer, "/pdu-sessions", data, "n1SmInfoFromUe", request->n1_info);
            if (answer.has_value()) {
                anchor_root = api.substr(0, api.find('/', api.find("://") + 3));
                break;
            }
            spdlog::warn("smf: the SMF at {} did not answer: {}", api, answer.error());
        }
        if (!answer.has_value()) {
            undo();
            return refuse(kNetworkFailure, "No answer from the other SMF", answer.error());
        }
        const auto header = [&](const char* name) {
            const auto it = answer->headers.find(name);
            return it == answer->headers.end() ? std::string{} : it->second;
        };
        const auto body = read_with_n1(header("content-type"), answer->body, "n1SmInfoToUe");
        if (answer->status != 201) {
            undo();
            const auto cause =
                body.has_value() && body->body.contains("n1smCause") &&
                        body->body.at("n1smCause").is_string()
                    ? smf::n16::sm_cause_from(body->body.at("n1smCause").get<std::string>())
                    : std::nullopt;
            return refuse(cause.value_or(kNetworkFailure),
                          "Refused by the other SMF",
                          "status " + std::to_string(answer->status) + " " + answer->body);
        }
        const auto location = header("location");
        peer["uri"] = location.starts_with("/") ? anchor_root + location : location;
        context[kPeerSmfKey] = peer;
        const auto give_up = [&](const std::string& why) {
            release_at_anchor(release_deps, ref, context);
            undo();
            return refuse(kNetworkFailure, "The answer of the other SMF cannot be used", why);
        };
        if (location.empty() || !body.has_value()) {
            undo();
            return refuse(kNetworkFailure,
                          "The answer of the other SMF cannot be used",
                          "no Location or no PduSessionCreatedData");
        }
        tl::expected<smf::n16::Created, std::string> created = tl::make_unexpected("");
        try {
            created = smf::n16::read_created(
                body->body.get<sbi_gen::PduSessionCreatedData>(), body->n1, *request);
        } catch (const json::exception& e) {
            created = tl::make_unexpected(std::string(e.what()));
        }
        if (!created.has_value()) {
            return give_up(created.error());
        }
        if (!send_n4_modification(pfcp_peer,
                                  context,
                                  smf::relay::uplink_to(created->anchor),
                                  "Session Modification (N9 to the anchor UPF)")) {
            return give_up("the UPF did not take the tunnel of the anchor UPF");
        }
        std::vector<smf::n2::QosFlowSetup> others;
        for (std::size_t i = 1; i < created->flows.size(); ++i) {
            others.push_back(created->flows[i].qos);
        }
        context[kPassedTypeKey] = created->pdu_session_type;
        context["qosFlow"] = qos_flow_record(
            created->flows.front().qos, created->ambr_uplink, created->ambr_downlink);
        context[kPassedFlowsKey] = smf::n16::to_json(others);
        context[kPassedContextKey] =
            smf::n16::sm_context(asked,
                                 *created,
                                 body->body.get<sbi_gen::PduSessionCreatedData>(),
                                 peer.at("uri").get<std::string>(),
                                 home_routed);
        // Step 3: with the UE's address and what the anchor allows.
        if (offloading.has_value()) {
            if (const auto error = start_offloading(
                    release_deps, ref, context, *offloading, body->body, *created)) {
                return give_up(*error);
            }
        }
        sm_contexts.update(ref, context);
        create_counter->Add(1);
        if (send_accept_via_amf(release_deps, context, created->accept)) {
            n1n2_transfer_counter->Add(1);
        }
        spdlog::info("smf: smContextRef {}: {} session of SUPI {}, its anchor is {}",
                     ref,
                     home_routed ? "home-routed" : "I-SMF",
                     *asked.supi,
                     peer.at("uri").get<std::string>());

        sbi_gen::SmContextCreatedData_Nsmf_PDUSession out;
        out.pduSessionId = asked.pduSessionId;
        out.sNssai = asked.sNssai;
        if (more.has_value()) {
            const auto api = peer.at("uri").get<std::string>();
            (home_routed ? out.hSmfUri : out.smfUri) = api.substr(0, api.rfind("/pdu-sessions/"));
        }
        auto resp = sbi_core::http2::Response::json(201, json(out).dump());
        resp.headers.emplace("location", std::string(kApiRoot) + "/sm-contexts/" + ref);
        return resp;
    };

    // Nnef_Authentication_AuthNotify, TS 29.256 5.2.2.3: the USS wants a session's UAV
    // authenticated again (TS 23.256 5.2.4.1), has something for it, or takes the authorization
    // back (5.2.7).
    server.add_route(
        "POST",
        "/nsmf-callback/v1/uuaa/{smContextRef}",
        [&](const sbi_core::http2::Request& req) {
            const auto type = req.headers.find("content-type");
            const auto notice = uas::parse_uav_notice(
                type == req.headers.end() ? std::string{} : type->second, req.body);
            if (!notice.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Bad Request", notice.error(), "MANDATORY_IE_INCORRECT");
            }
            const auto& ref = req.path_params.at("smContextRef");
            const auto stored = sm_contexts.get(ref);
            const auto known =
                stored.has_value() ? stored->value(kUuaaKey, json::object()) : json::object();
            if (session_uuaa == nullptr || known.empty() || known.value("pending", false) ||
                known.value("corrId", std::string{}) != notice->notify_corr_id ||
                stored->value("releasePending", false)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such UAV has a session here", "CONTEXT_NOT_FOUND");
            }
            uas::ServiceLevelAa aa;
            aa.payloads = notice->payloads;
            const bool only_c2 = known.value("onlyC2", false);
            const auto pdu_session_id = static_cast<std::uint8_t>(stored->value("pduSessionId", 0));
            using What = uas::UavNotice::What;
            if (notice->what == What::Revoke) {
                spdlog::info("smf: smContextRef {} ends, its USS takes the authorization back",
                             ref);
                session_uuaa->forget(ref);
                (only_c2 ? aa.c2_result : aa.result) = uas::AaResult::Failed;
                network_releases.end(
                    ref, kUserAuthenticationFailed, std::nullopt, uas::encode_service_level_aa(aa));
            } else if (notice->what == What::Reauthenticate) {
                smf::SessionUuaa::Session session;
                session.ref = ref;
                session.pdu_session_id = pdu_session_id;
                session.again = true;
                session.login.gpsi = known.value("gpsi", std::string{});
                session.login.device_id = known.value("deviceId", std::string{});
                session.login.notification_uri = self_base_url + "/nsmf-callback/v1/uuaa/" + ref;
                session.login.dnn = stored->value("dnn", std::string{});
                session.login.snssai = stored->at("sNssai");
                session.login.ip = address_of(*stored);
                session.only_c2 = only_c2;
                if (notice->payloads.empty()) {
                    session_uuaa->ask_uss(std::move(session), {});
                } else {
                    session_uuaa->ask_ue(std::move(session), notice->payloads);
                }
            } else {
                (only_c2 ? aa.c2_result : aa.result) = uas::AaResult::Successful;
                aa.device_id = known.value("deviceId", std::string{});
                send_to_ue(release_deps,
                           *stored,
                           smf::service_level_aa_modification(
                               pdu_session_id, 0, uas::encode_service_level_aa(aa)));
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    server.add_route(
        "POST", std::string(kApiRoot) + "/sm-contexts", [&](const sbi_core::http2::Request& req) {
            const auto type = req.headers.find("content-type");
            const auto read = read_with_n1(
                type == req.headers.end() ? std::string{} : type->second, req.body, "n1SmMsg");
            if (read.has_value() && read->body.contains("smContextRef")) {
                return take_over(req);
            }
            if (read.has_value() &&
                (read->body.contains("hSmfUri") || read->body.contains("smfUri"))) {
                return create_passed_on(req);
            }
            return create_session(req, nullptr, nullptr);
        });

    // TS 29.502 5.2.2.7: this SMF is the anchor (H-SMF, or SMF) of a session that another one
    // serves. The session is set up as any other; the UE and the gNB are told by the other SMF.
    server.add_route(
        "POST", std::string(kApiRoot) + "/pdu-sessions", [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto read =
                read_request_with_n1<sbi_gen::PduSessionCreateData>(req, "n1SmInfoFromUe", err);
            if (!read.has_value()) {
                return err;
            }
            const auto& [asked, n1_info] = *read;
            const auto refuse = [&](int status,
                                    const std::string& title,
                                    const std::string& detail,
                                    const std::string& cause,
                                    std::optional<std::uint8_t> sm_cause = std::nullopt) {
                json error{{"error", {{"status", status}, {"title", title}, {"detail", detail}}}};
                if (!cause.empty()) {
                    error["error"]["cause"] = cause;
                }
                if (sm_cause.has_value()) {
                    error["n1smCause"] = smf::n16::sm_cause_text(*sm_cause);
                }
                return sbi_core::http2::Response::json(status, error.dump());
            };
            const bool home_routed = asked.vsmfPduSessionUri.has_value();
            const auto& uri = home_routed ? asked.vsmfPduSessionUri : asked.ismfPduSessionUri;
            const auto& instance = home_routed ? asked.vsmfId : asked.ismfId;
            const auto tunnel =
                smf::n16::tunnel_from(home_routed ? asked.vcnTunnelInfo : asked.icnTunnelInfo);
            if (!uri.has_value() || !instance.has_value() || !tunnel.has_value() ||
                !asked.pduSessionId.has_value() || !asked.supi.has_value() ||
                !asked.sNssai.has_value()) {
                return refuse(400,
                              "Missing mandatory IE",
                              "supi, pduSessionId, sNssai, the serving SMF's ID and resource URI "
                              "and an IPv4 tunnel of its UPF are needed",
                              "MANDATORY_IE_MISSING");
            }
            const json serving_plmn{{"mcc", asked.servingNetwork.mcc},
                                    {"mnc", asked.servingNetwork.mnc}};
            const auto sent_by = peer_smfs.networks().sent_by_network(req);
            std::string network;
            if (home_routed) {
                network = sbi_core::roaming::network_id(serving_plmn);
                if (peer_smfs.networks().partner(serving_plmn) == nullptr ||
                    (!sent_by.empty() && sent_by != network)) {
                    return refuse(403,
                                  "No agreement with the serving network",
                                  "partner_networks does not have " + network +
                                      ", or another network asked",
                                  "",
                                  38);
                }
            } else if (!sent_by.empty()) {
                return refuse(403, "Not for another network", "an I-SMF is of this network", "");
            }

            std::optional<smf::edge::Ipv4> easdf;
            if (const auto& offloading = asked.localOffloadMgtInfo;
                !home_routed && offloading.has_value() &&
                offloading->localOffloadingMgtAllowedInd.value_or(false) &&
                offloading->easdfAddr.has_value()) {
                easdf = smf::UeIpPool::parse(
                    json(*offloading->easdfAddr).value("ipv4Addr", std::string{}));
            }
            AnchorCall call{.peer = {{"uri", *uri},
                                     {"anchor", false},
                                     {"homeRouted", home_routed},
                                     {"network", network}},
                            .serving = *tunnel,
                            .home_routed = home_routed,
                            .easdf = easdf,
                            .created = {},
                            .n1_info = {}};
            // What the session set-up takes, SmContextCreateData. The members that both have mean
            // the same.
            const json from = asked;
            json data{{"servingNfId", *instance},
                      {"smContextStatusUri", *uri},
                      {"n1SmMsg", {{"contentId", "n1SmMsg"}}}};
            for (const char* key : {"supi",
                                    "unauthenticatedSupi",
                                    "pei",
                                    "gpsi",
                                    "pduSessionId",
                                    "dnn",
                                    "selectedDnn",
                                    "sNssai",
                                    "servingNetwork",
                                    "requestType",
                                    "anType",
                                    "ratType",
                                    "ueLocation",
                                    "ueTimeZone",
                                    "guami",
                                    "pcfUeCallbackInfo"}) {
                if (const auto it = from.find(key); it != from.end()) {
                    data[key] = *it;
                }
            }
            const auto message = smf::n16::establishment_request(
                static_cast<std::uint8_t>(*asked.pduSessionId), n1_info);
            sbi_core::multipart::Part json_part;
            json_part.content_type = "application/json";
            json_part.body = data.dump();
            sbi_core::multipart::Part n1_part;
            n1_part.content_type = "application/vnd.3gpp.5gnas";
            n1_part.content_id = "n1SmMsg";
            n1_part.body.assign(message.begin(), message.end());
            const auto encoded = sbi_core::multipart::encode({json_part, n1_part});
            auto as_from_amf = req;
            as_from_amf.headers.erase("content-type");
            as_from_amf.headers.emplace("content-type", encoded.content_type_header);
            as_from_amf.body = encoded.body;
            const auto made = create_session(as_from_amf, &call, nullptr);
            if (made.status != 201) {
                const auto type = made.headers.find("content-type");
                const auto why =
                    read_with_n1(type == made.headers.end() ? std::string{} : type->second,
                                 made.body,
                                 "n1SmMsg");
                const json problem =
                    why.has_value() ? why->body.value("error", why->body) : json::object();
                // PDU SESSION ESTABLISHMENT REJECT: its 5GSM cause is the fifth octet.
                return refuse(made.status,
                              problem.value("title", std::string("No session")),
                              problem.value("detail", std::string{}),
                              problem.value("cause", std::string{}),
                              why.has_value() && why->n1.size() >= 5 ? std::optional(why->n1[4])
                                                                     : std::nullopt);
            }
            const auto where = made.headers.find("location")->second;
            const auto ref = where.substr(where.find_last_of('/') + 1);
            // 5.2.2.7.1: a session with the same ID that is still here is an old one.
            if (const auto before = peer_smfs.sessions.put(*asked.supi, *asked.pduSessionId, ref)) {
                if (auto stored = sm_contexts.get(*before); stored.has_value()) {
                    release_user_plane_and_charging(release_deps, *before, *stored);
                    if (stored->at(kPeerSmfKey).at("uri") != *uri) {
                        notify_serving_released(
                            release_deps,
                            *before,
                            *stored,
                            sbi_gen::Cause_Nsmf_PDUSession::REL_DUE_TO_DUPLICATE_SESSION_ID);
                    }
                    delete_sm_policy(release_deps, *stored);
                    remove_sm_context(release_deps, *before, *stored);
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("location",
                                 (home_routed ? inter_plmn_api_root : self_base_url) +
                                     std::string(kApiRoot) + "/pdu-sessions/" + ref);
            if (call.n1_info.empty()) {
                resp.headers.emplace("content-type", "application/json");
                resp.body = call.created.dump();
                return resp;
            }
            json_part.body = call.created.dump();
            n1_part.content_id = "n1SmInfoToUe";
            n1_part.body.assign(call.n1_info.begin(), call.n1_info.end());
            const auto answer = sbi_core::multipart::encode({json_part, n1_part});
            resp.headers.emplace("content-type", answer.content_type_header);
            resp.body = answer.body;
            return resp;
        });

    // The session that a request of the serving SMF is about; not one of another network.
    const auto anchored_session = [&](const sbi_core::http2::Request& req) -> std::optional<json> {
        auto stored = sm_contexts.get(req.path_params.at("pduSessionRef"));
        if (!stored.has_value() || !is_anchored(*stored)) {
            return std::nullopt;
        }
        const auto sent_by = peer_smfs.networks().sent_by_network(req);
        const auto network = stored->at(kPeerSmfKey).value("network", std::string{});
        return sent_by.empty() || sent_by == network ? stored : std::nullopt;
    };
    const auto no_such_session = [] {
        return sbi_core::http2::Response::json(
            404,
            json{{"error",
                  {{"status", 404}, {"title", "Not Found"}, {"cause", "CONTEXT_NOT_FOUND"}}}}
                .dump());
    };

    // 5.2.2.8.2: the serving SMF tells the anchor something.
    server.add_route(
        "POST",
        std::string(kApiRoot) + "/pdu-sessions/{pduSessionRef}/modify",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto read =
                read_request_with_n1<sbi_gen::HsmfUpdateData>(req, "n1SmInfoFromUe", err);
            if (!read.has_value()) {
                return err;
            }
            const auto& update = read->first;
            const auto ref = req.path_params.at("pduSessionRef");
            const auto stored = anchored_session(req);
            if (!stored.has_value()) {
                return no_such_session();
            }
            sbi_core::http2::Response done;
            done.status = 204;
            const auto& what = update.requestIndication.value;
            using Indication = sbi_gen::RequestIndication;
            if (update.n4Info.has_value()) { // ADR-0924, 5.2.2.8.2.11
                return usage_from_i_smf(req, *stored, on_session_report);
            }
            if (update.psaInfo.has_value()) { // 5.2.2.8.2.7
                return sites_at_i_smf(release_deps, ref, *update.psaInfo);
            }
            if (what == Indication::UE_REQ_PDU_SES_REL) { // TS 23.502 4.3.4.3 steps 1a to 3a
                constexpr std::uint8_t kRegularDeactivation = 36;
                network_releases.end(
                    ref, kRegularDeactivation, static_cast<std::uint8_t>(update.pti.value_or(0)));
                return done;
            }
            if (what == Indication::UE_REQ_PDU_SES_MOD) {
                constexpr std::uint8_t kServiceOptionNotSupported = 32;
                json error{{"error",
                            {{"status", 403},
                             {"title", "No modification at the UE's request"},
                             {"cause", "N1_SM_ERROR"}}},
                           {"n1smCause", smf::n16::sm_cause_text(kServiceOptionNotSupported)}};
                if (update.pti.has_value()) {
                    error["pti"] = *update.pti;
                }
                return sbi_core::http2::Response::json(403, error.dump());
            }
            if (update.vcnTunnelInfo.has_value() || update.icnTunnelInfo.has_value()) {
                const auto tunnel = smf::n16::tunnel_from(
                    update.vcnTunnelInfo.has_value() ? update.vcnTunnelInfo : update.icnTunnelInfo);
                const auto error =
                    tunnel.has_value()
                        ? point_downlink_at(pfcp_peer,
                                            sm_contexts,
                                            ref,
                                            {tunnel->teid, tunnel->ipv4},
                                            "Session Modification (another serving UPF)",
                                            /*end_marker=*/true)
                        : std::optional<std::string>("no IPv4 tunnel of the serving UPF");
                if (error.has_value()) {
                    return sbi_core::http2::Response::json(
                        500,
                        json{{"error",
                              {{"status", 500}, {"title", *error}, {"cause", "SYSTEM_FAILURE"}}}}
                            .dump());
                }
            }
            // N38: another serving SMF from now on.
            const auto& new_uri = stored->at(kPeerSmfKey).at("homeRouted").get<bool>()
                                      ? update.vsmfPduSessionUri
                                      : update.ismfPduSessionUri;
            if (new_uri.has_value()) {
                if (auto now = sm_contexts.get(ref); now.has_value()) {
                    (*now)[kPeerSmfKey]["uri"] = *new_uri;
                    (*now)["smContextStatusUri"] = *new_uri;
                    sm_contexts.update(ref, *now);
                }
            }
            return done;
        });

    // 5.2.2.9: the AMF ended the session at the serving SMF.
    server.add_route(
        "POST",
        std::string(kApiRoot) + "/pdu-sessions/{pduSessionRef}/release",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!req.body.empty() &&
                !read_request_with_n1<sbi_gen::ReleaseData>(req, "", err).has_value()) {
                return err;
            }
            const auto type = req.headers.find("content-type");
            const auto n4 = smf::offload::read_from(
                type == req.headers.end() ? std::string{} : type->second, req.body);
            if (!n4.has_value()) {
                return sbi_core::http2::problem_response(400,
                                                         "N4 information that cannot be read",
                                                         n4.error(),
                                                         "MANDATORY_IE_INCORRECT");
            }
            const auto ref = req.path_params.at("pduSessionRef");
            auto stored = anchored_session(req);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No PDU session " + ref, "CONTEXT_NOT_FOUND");
            }
            // ADR-0924: what left at the I-SMF since its last report. Without a report nobody asks
            // for one: the I-SMF is ending the session, and waits for this answer.
            const auto offloaded = stored->contains(kISmfSitesKey) && stored->contains("cpSeid")
                                       ? stored->at("cpSeid").get<std::uint64_t>()
                                       : 0;
            if (offloaded != 0) {
                peer_smfs.keep_last_report(offloaded,
                                           n4->empty() ? smf::offload::Bytes{} : n4->front().ies);
            }
            release_user_plane_and_charging(release_deps, ref, *stored);
            if (offloaded != 0) {
                peer_smfs.keep_last_report(offloaded, std::nullopt);
                peer_smfs.expect_first_rules(offloaded, false);
            }
            delete_sm_policy(release_deps, *stored);
            remove_sm_context(release_deps, ref, *stored);
            if (!n4->empty()) {
                return n4_response(smf::offload::answers_to(
                    *n4, n4->front().seid, 0, g_pfcp_node_ipv4, /*accepted=*/true, {}));
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // The callbacks of the anchor to this SMF as the serving one, at the URI that it gave. They are
    // callbacks (TS 29.500 Annex B) and so carry no token (TS 33.501 13.4.1.0): the URI has a key
    // that only the anchor knows.
    const auto passed_session = [&](const sbi_core::http2::Request& req) -> std::optional<json> {
        auto stored = sm_contexts.get(req.path_params.at("smContextRef"));
        if (!stored.has_value() || !is_passed_on(*stored) ||
            stored->at(kPeerSmfKey).at("key") != req.path_params.at("key")) {
            return std::nullopt;
        }
        return stored;
    };
    const auto passed_uri = std::string(kPassedSessions) + "/{smContextRef}/{key}";

    // 5.2.2.8.3: the anchor wants something from the UE and the gNB.
    server.add_route(
        "POST",
        passed_uri + "/modify",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto read =
                read_request_with_n1<sbi_gen::VsmfUpdateData>(req, "n1SmInfoToUe", err);
            if (!read.has_value()) {
                return err;
            }
            const auto& [update, n1_info] = *read;
            const auto ref = req.path_params.at("smContextRef");
            auto stored = passed_session(req);
            if (!stored.has_value()) {
                return no_such_session();
            }
            const auto fail = [](int status, const char* title, const char* cause) {
                return sbi_core::http2::Response::json(
                    status,
                    json{{"error", {{"status", status}, {"title", title}, {"cause", cause}}}}
                        .dump());
            };
            sbi_core::http2::Response done;
            done.status = 204;
            const auto pdu_session_id =
                static_cast<std::uint8_t>(stored->at("pduSessionId").get<int>());
            const auto& what = update.requestIndication.value;
            using Indication = sbi_gen::RequestIndication;
            auto& answers = peer_smfs.answers;

            if (what == Indication::NW_REQ_PDU_SES_REL || what == Indication::UE_REQ_PDU_SES_REL) {
                // TS 23.502 4.3.4.3 steps 4 to 10.
                if (stored->value("releasePending", false)) {
                    return done;
                }
                release_user_plane_and_charging(release_deps, ref, *stored);
                (*stored)["releasePending"] = true;
                sm_contexts.update(ref, *stored);
                constexpr std::uint8_t kRegularDeactivation = 36;
                const auto command = smf::nas5gsm::encode_release_command(
                    pdu_session_id,
                    static_cast<std::uint8_t>(update.pti.value_or(0)),
                    smf::n16::sm_cause_from(update.n1smCause).value_or(kRegularDeactivation));
                const bool waits = answers.expect(ref);
                const bool sent = send_release_command_via_amf(
                    release_deps, *stored, command, /*page_idle_ue=*/true);
                if (sent) {
                    release_deps.release_command_counter.Add(1);
                } else {
                    answers.arrived(ref, {}); // nobody will
                }
                if (waits) {
                    answers.wait(ref, PeerSmfs::kAnswerWithin);
                }
                network_releases.finish(ref); // when the anchor's StatusNotify does not come
                return done;
            }
            if (what != Indication::NW_REQ_PDU_SES_MOD) {
                return done;
            }
            // ADR-0924: rules for the uplink classifier, also when the UE is idle.
            if (stored->contains(kOffloadedRulesKey)) {
                if (update.sessionAmbr.has_value() &&
                    !ambr_at_classifier(release_deps, *stored, *update.sessionAmbr)) {
                    return fail(500, "The UPF did not take the Session-AMBR", "SYSTEM_FAILURE");
                }
                if (update.n4Info.has_value()) {
                    return rules_from_anchor(release_deps, ref, req);
                }
                if (update.sessionAmbr.has_value() && n1_info.empty() &&
                    !update.qosFlowsAddModRequestList.has_value()) {
                    return done;
                }
            } else if (update.n4Info.has_value()) {
                return fail(403, "No uplink classifier here", "MODIFICATION_NOT_ALLOWED");
            }
            // 4.3.3.3 steps 4 to 12.
            if (stored->value(smf::dl_paging::kUpCnxStateKey, std::string{}) ==
                sbi_gen::UpCnxState::DEACTIVATED) {
                return fail(409, "The UE is idle", "UE_IN_CM_IDLE_STATE");
            }
            const auto change = smf::n16::read_modification(update, n1_info, pdu_session_id);
            if (!change.has_value()) {
                return fail(400, "QoS flows that cannot be read", "MANDATORY_IE_INCORRECT");
            }
            smf::modification::Plan plan;
            plan.n1_command = change->command;
            plan.n2_transfer = smf::modification::encode_modify_request_transfer(
                change->flows, change->released_qfis);
            const bool for_gnb = !plan.n2_transfer.empty();
            if (for_gnb && !answers.expect(ref)) {
                return fail(503, "Another change is going on", "NF_CONGESTION");
            }
            const bool sent = send_modification_via_amf(release_deps, *stored, plan);
            if (!sent && for_gnb) {
                answers.arrived(ref, {});
            }
            const auto answer = for_gnb ? answers.wait(ref, PeerSmfs::kAnswerWithin)
                                        : std::optional<smf::n16::Answers::Answer>(std::in_place);
            if (!sent) {
                return fail(409, "The AMF did not take the command", "UE_IN_CM_IDLE_STATE");
            }
            if (!answer.has_value()) {
                return fail(504, "No answer from the gNB", "PEER_NOT_RESPONDING");
            }
            std::vector<smf::n2::QosFlowSetup> flows;
            json accepted = json::array();
            json failed = json::array();
            json released = json::array();
            for (const auto& flow : change->flows) {
                const bool taken =
                    !answer->refused && std::ranges::find(answer->accepted_qfis, flow.qfi) !=
                                            answer->accepted_qfis.end();
                (taken ? accepted : failed).push_back({{"qfi", flow.qfi}});
                if (taken) {
                    flows.push_back(flow);
                }
            }
            for (const auto qfi : change->released_qfis) {
                released.push_back({{"qfi", qfi}});
            }
            if (auto now = sm_contexts.get(ref); now.has_value()) {
                auto kept =
                    smf::n16::flows_from_context(now->value(kPassedFlowsKey, json::array()));
                std::erase_if(kept, [&](const auto& old) {
                    return std::ranges::find(change->released_qfis, old.qfi) !=
                               change->released_qfis.end() ||
                           std::ranges::any_of(flows,
                                               [&](const auto& f) { return f.qfi == old.qfi; });
                });
                kept.insert(kept.end(), flows.begin(), flows.end());
                (*now)[kPassedFlowsKey] = smf::n16::to_json(kept);
                if (now->contains(kPassedContextKey)) {
                    std::vector<std::uint8_t> taken;
                    std::ranges::transform(
                        flows, std::back_inserter(taken), &smf::n2::QosFlowSetup::qfi);
                    smf::n16::update_flows((*now)[kPassedContextKey], update, taken);
                }
                sm_contexts.update(ref, *now);
            }
            json out = json::object();
            for (const auto& [key, list] : {std::pair{"qosFlowsAddModList", &accepted},
                                            std::pair{"qosFlowsFailedtoAddModList", &failed},
                                            std::pair{"qosFlowsRelList", &released}}) {
                if (!list->empty()) {
                    out[key] = std::move(*list);
                }
            }
            return sbi_core::http2::Response::json(200, out.dump());
        },
        sbi_core::http2::RouteAuth::None);

    // 5.2.2.10: the anchor has ended the session.
    server.add_route(
        "POST",
        passed_uri,
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::StatusNotification>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ref = req.path_params.at("smContextRef");
            auto stored = passed_session(req);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No PDU session " + ref, "CONTEXT_NOT_FOUND");
            }
            if (body->statusInfo.resourceStatus.value == sbi_gen::ResourceStatus::RELEASED) {
                release_user_plane_and_charging(release_deps, ref, *stored);
                if (body->statusInfo.cause.has_value() &&
                    body->statusInfo.cause->value ==
                        sbi_gen::Cause_Nsmf_PDUSession::REL_DUE_TO_DUPLICATE_SESSION_ID) {
                    remove_sm_context(release_deps, ref, *stored); // the AMF has the new one
                } else {
                    complete_release(release_deps, ref, *stored);
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0286 (the user's standing N28/Sy directive, SMF half): the callback SMF has been
    // ADVERTISING to PCF since ADR-0038 and never implemented.
    //
    // SMF supplies `notificationUri` = .../sm-contexts/{ref}/pcf-notify when it creates the SM
    // Policy Association, and until now nothing served that path -- PCF's own file header records
    // the same gap from its side ("neither AMF nor SMF implements the receiver"). So a policy
    // change PCF decided, including one driven by a CHF spending-limit status change over N28,
    // had nowhere to land. This is that receiver.
    //
    // ADR-0328 makes this enforce, which ADR-0286 explicitly deferred. A changed `authSessAmbr`
    // is re-authorised onto the session QER over N4, so a CHF spending-limit status change now
    // actually rate-limits the subscriber's traffic instead of only being recorded.
    //
    // What it still does NOT do: infer a gate closure. `TrafficControlData.flowStatus` is
    // per-PCC-rule and this SMF installs a single session-level QER, so mapping one onto the other
    // would assert that blocking one flow blocks the session -- an enforcement semantic the spec
    // does not state. Fully barring a subscriber is a PDU session release, a different procedure.
    // Named here rather than approximated.
    //
    // ADR-0521 (REVIEW-5ae0ef1 SPEC-05): TS 29.512's callbacks are "{notificationUri}/update"
    // (SmPolicyUpdateNotification) and "{notificationUri}/terminate"
    // (SmPolicyControlTerminationRequestNotification); the bare notificationUri is not served.
    // ADR-0660: the N1N2TransferFailure Notification (TS29518 callback onN1N2TransferFailure, POST
    // to the n1n2FailureTxfNotifURI the SMF sent with the downlink-data N1N2MessageTransfer),
    // e.g. cause UE_NOT_RESPONDING when paging timed out. The SMF takes TS 23.502 4.2.3.3 step 3c:
    // the buffered data is discarded at the UPF and no further transfer is attempted until the UE
    // is heard from again (Service Request).
    server.add_route(
        "POST",
        std::string(kApiRoot) + "/sm-contexts/{smContextRef}/n1n2-failure",
        [&sm_contexts, &pfcp_peer](const sbi_core::http2::Request& req) {
            // No bearer check: a notification on a URI the SMF supplied itself (TS 33.501
            // 13.4.1.0 exempts notifications), as for pcf-notify below.
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::N1N2MsgTxfrFailureNotification>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ref = req.path_params.at("smContextRef");
            auto ctx = sm_contexts.get(ref);
            if (!ctx.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No SM context " + ref, "CONTEXT_NOT_FOUND");
            }
            (*ctx)[smf::dl_paging::kPagingPendingKey] = false;
            (*ctx)[smf::dl_paging::kUeUnreachableKey] = true;
            sm_contexts.update(ref, *ctx);
            if (!send_n4_modification(pfcp_peer,
                                      *ctx,
                                      smf::dl_paging::build_discard_ies(),
                                      "Session Modification (N1N2 transfer failed, discard)")) {
                spdlog::warn("smf: UPF did not accept discarding the buffered data for "
                             "smContextRef {}",
                             ref);
            }
            spdlog::info("smf: N1N2 transfer failure ({}) for smContextRef {}: buffered "
                         "downlink data discarded",
                         body->cause.value,
                         ref);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0913: Neasdf_DNSContext_Notify (TS 29.556 5.2.2.5), at the notifyUri of the SMF's own.
    server.add_route(
        "POST",
        std::string(kApiRoot) + "/sm-contexts/{smContextRef}/easdf-notify",
        [&sm_contexts, &edge_dns, &path_changes, &release_deps](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::DnsContextNotification>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ref = req.path_params.at("smContextRef");
            const auto ctx = sm_contexts.get(ref);
            if (!ctx.has_value() || !ctx->contains(kDnsContextKey)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No SM context " + ref, "DNS_CONTEXT_NOT_FOUND");
            }
            const auto edge = edge_dns.settings();
            for (const auto* site : smf::edge::sites_in(*edge, json(*body))) {
                path_changes.run_after(std::chrono::milliseconds(0),
                                       [&release_deps, ref, edge, site] {
                                           const auto now = release_deps.sm_contexts.get(ref);
                                           if (now.has_value() && is_passed_on(*now)) { // ADR-0924
                                               ask_anchor_for_site(release_deps, ref, *site);
                                           } else {
                                               use_edge_site(release_deps, ref, *site);
                                           }
                                       });
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/sm-contexts/{smContextRef}/pcf-notify/update",
        [&sm_contexts, &release_deps](const sbi_core::http2::Request& req) {
            // No bearer check: this is a notification endpoint PCF calls back on a URI SMF itself
            // supplied, matching how every other callback receiver in this project is reached.
            const auto ref = req.path_params.at("smContextRef");
            if (!sm_contexts.get(ref).has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No SM context " + ref + " for this policy notification",
                    "POLICY_CONTEXT_NOT_FOUND"); // TS 29.512 4.2.3.2, table 5.7.3-2
            }

            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SmPolicyNotification>(req, err);
            if (!body.has_value()) {
                return err;
            }

            if (body->smPolicyDecision.has_value()) {
                json decision(*body->smPolicyDecision);
                switch (release_deps.policy_during_setup.hold(ref, decision)) {
                    case smf::PolicyDuringSetup::Held::Yes:
                        spdlog::info("smf: PCF's updated decision for smContextRef {} waits until "
                                     "the session is set up",
                                     ref);
                        break;
                    case smf::PolicyDuringSetup::Held::Full:
                        return sbi_core::http2::problem_response(
                            503,
                            "Service Unavailable",
                            "Too many policy updates wait for the set-up of " + ref,
                            "NF_CONGESTION");
                    case smf::PolicyDuringSetup::Held::NotInSetup:
                        apply_policy_update(release_deps, ref, decision);
                        break;
                }
            } else {
                spdlog::info("smf: PCF notification for smContextRef {} carried no "
                             "smPolicyDecision -- nothing to apply",
                             ref);
            }

            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // ADR-0521 / ADR-0523: TS 29.512 4.2.3.3, PCF-requested SM Policy Association termination --
    // TS 23.502 4.3.4.2 trigger 1b. Step 2 (+2ch), then 3b: the PDU SESSION RELEASE COMMAND (PTI
    // "no procedure transaction identity assigned") over N1N2MessageTransfer. When the AMF cannot
    // reach the UE (any answer other than N1_N2_TRANSFER_INITIATED) the procedure goes straight to
    // step 11 (step 3, first paragraph); otherwise steps 11-12 run when the UE's PDU SESSION
    // RELEASE COMPLETE arrives (the /modify route). The 204 is the TS 29.512 acknowledgement.
    server.add_route(
        "POST",
        std::string(kApiRoot) + "/sm-contexts/{smContextRef}/pcf-notify/terminate",
        [&release_deps, &pcf_termination_request_counter](const sbi_core::http2::Request& req) {
            const auto ref = req.path_params.at("smContextRef");
            auto stored = release_deps.sm_contexts.get(ref);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No SM context " + ref + " for this termination request",
                    "POLICY_CONTEXT_NOT_FOUND"); // TS 29.512 table 5.7.3-2
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::TerminationNotification_Npcf_SMPolicyControl>(req, err);
            if (!body.has_value()) {
                return err;
            }
            pcf_termination_request_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            if (stored->value("releasePending", false)) {
                return resp; // a release is already under way
            }
            (*stored)["pcfTerminationRequest"] = json(*body);
            release_user_plane_and_charging(release_deps, ref, *stored);
            const auto command = smf::nas5gsm::encode_release_command(
                static_cast<std::uint8_t>(stored->value("pduSessionId", 0)),
                0,
                sm_cause_for_pcf_release(json(body->cause).get<std::string>()));
            if (send_release_command_via_amf(release_deps, *stored, command)) {
                release_deps.release_command_counter.Add(1);
                (*stored)["releasePending"] = true;
                release_deps.sm_contexts.update(ref, *stored);
                spdlog::info("smf: PCF-requested release of smContextRef {}: PDU SESSION RELEASE "
                             "COMMAND sent, waiting for the UE",
                             ref);
            } else {
                spdlog::info("smf: PCF-requested release of smContextRef {}: the UE could not be "
                             "reached, releasing without it (TS 23.502 4.3.4.2 step 3)",
                             ref);
                complete_release(release_deps, ref, *stored);
            }
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/sm-contexts/{smContextRef}/retrieve",
        [&sm_contexts, &retrieve_counter, &peer_smfs](const sbi_core::http2::Request& req) {
            const auto sm_context_ref = req.path_params.at("smContextRef");
            const auto stored = sm_contexts.get(sm_context_ref);
            if (!stored.has_value() || stored->value("releasePending", false)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No SM context with ref " + sm_context_ref,
                                                         "CONTEXT_NOT_FOUND");
            }
            // SmContextRetrieveData is optional per spec (required: false) -- an empty
            // body is valid, not a parse error.
            if (!req.body.empty()) {
                sbi_core::http2::Response err;
                auto body =
                    sbi_core::http2::parse_json_body<sbi_gen::SmContextRetrieveData>(req, err);
                if (!body.has_value()) {
                    return err;
                }
                if (body->smContextType.has_value() &&
                    body->smContextType->value == sbi_gen::SmContextType::SM_CONTEXT) {
                    // N38: the serving SMF of the UE's new area asks. One of another network would
                    // need this network's anchor addresses for it (inter-PLMN), which is not built.
                    if (!is_passed_on(*stored) || !stored->contains(kPassedContextKey) ||
                        !peer_smfs.networks().sent_by_network(req).empty()) {
                        return sbi_core::http2::problem_response(
                            400,
                            "Not for this SM context",
                            "only the context of an I-SMF or V-SMF, for one of the same network",
                            "UNSPECIFIED_MSG_FAILURE");
                    }
                    retrieve_counter->Add(1);
                    return sbi_core::http2::Response::json(
                        200,
                        json{{"ueEpsPdnConnection", ""},
                             {"smContext", stored->at(kPassedContextKey)}}
                            .dump());
                }
            }
            retrieve_counter->Add(1);
            // Disclosed simplification: ueEpsPdnConnection (mandatory per spec) is an
            // opaque base64 container with nothing real behind it in this build (no
            // EPS interworking state exists) -- emitted as an empty string, a
            // schema-valid but empty value.
            sbi_gen::SmContextRetrievedData resp_data;
            resp_data.ueEpsPdnConnection = "";
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/sm-contexts/{smContextRef}/modify",
        [&sm_contexts,
         &update_counter,
         &pfcp_peer,
         &li_poi,
         &release_deps,
         &handover_settings,
         &network_releases,
         &later,
         &session_uuaa,
         self_base_url](const sbi_core::http2::Request& req) {
            // Real, both-real-shapes content negotiation (TS29502_Nsmf_PDUSession.yaml's own
            // UpdateSmContext requestBody: application/json "message without binary body part" OR
            // multipart/related "message with binary body part(s)") -- unlike CreateSMContext,
            // which is multipart-ONLY, most real Updates (upCnxState-only, etc.) carry no N2SmInfo
            // and use plain JSON; gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #101,
            // ADR-0092) is the first real reason this handler ever needs the multipart branch.
            std::optional<sbi_gen::SmContextUpdateData_Nsmf_PDUSession> body;
            std::vector<std::uint8_t> n2_sm_info_bytes;
            bool has_n2_sm_info_bytes = false;
            std::optional<std::vector<std::uint8_t>> n1_sm_msg_bytes; // ADR-0523
            const auto content_type_it = req.headers.find("content-type");
            const bool is_multipart =
                content_type_it != req.headers.end() &&
                sbi_core::multipart::is_multipart_related(content_type_it->second);
            if (is_multipart) {
                auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
                if (!parts.has_value() || parts->empty()) {
                    return sbi_core::http2::problem_response(
                        400, "Malformed multipart body", "no parts found", "INVALID_MSG_FORMAT");
                }
                try {
                    body = json::parse((*parts)[0].body)
                               .get<sbi_gen::SmContextUpdateData_Nsmf_PDUSession>();
                } catch (const json::exception& e) {
                    return sbi_core::http2::problem_response(400,
                                                             "Missing or invalid mandatory IE",
                                                             e.what(),
                                                             sbi_core::http2::dto_error_cause(e));
                }
                if (body->n1SmMsg.has_value()) {
                    for (const auto& part : *parts) {
                        if (part.content_id.has_value() &&
                            *part.content_id == body->n1SmMsg->contentId) {
                            n1_sm_msg_bytes.emplace(part.body.begin(), part.body.end());
                            break;
                        }
                    }
                }
                if (body->n2SmInfo.has_value()) {
                    for (const auto& part : *parts) {
                        if (part.content_id.has_value() &&
                            *part.content_id == body->n2SmInfo->contentId) {
                            n2_sm_info_bytes.assign(part.body.begin(), part.body.end());
                            has_n2_sm_info_bytes = true;
                            break;
                        }
                    }
                }
            } else {
                sbi_core::http2::Response err;
                body =
                    sbi_core::http2::parse_json_body<sbi_gen::SmContextUpdateData_Nsmf_PDUSession>(
                        req, err);
                if (!body.has_value()) {
                    return err;
                }
            }
            const auto sm_context_ref = req.path_params.at("smContextRef");
            auto stored_ctx = sm_contexts.get(sm_context_ref);
            if (!stored_ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No SM context with ref " + sm_context_ref,
                                                         "CONTEXT_NOT_FOUND");
            }
            update_counter->Add(1);
            // ADR-0903, TS 23.502 4.2.2.2.2 step 17: another AMF has the UE. Its callback URI is
            // also where it is reached.
            if (body->smContextStatusUri.has_value()) {
                const auto& uri = *body->smContextStatusUri;
                (*stored_ctx)["smContextStatusUri"] = uri;
                if (const auto host = uri.find("://"); host != std::string::npos) {
                    (*stored_ctx)["amfBase"] = uri.substr(0, uri.find('/', host + 3));
                }
                sm_contexts.update(sm_context_ref, *stored_ctx);
            }

            // TS 29.502 5.2.2.3.17: the AMF wants the session gone, for whatever reason. ADR-0907:
            // the UE may not use the slice any more.
            if (body->release.value_or(false)) {
                constexpr std::uint8_t kUserAuthorizationFailed = 29, kRegularDeactivation = 36;
                const auto cause = body->cause.has_value() ? body->cause->value : std::string{};
                spdlog::info("smf: smContextRef {} ends, the AMF asks for it ({})",
                             sm_context_ref,
                             cause.empty() ? "no cause given" : cause);
                network_releases.end(sm_context_ref,
                                     cause == "REL_DUE_TO_SLICE_NOT_AUTHORIZED"
                                         ? kUserAuthorizationFailed
                                         : kRegularDeactivation);
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            }

            if (n1_sm_msg_bytes.has_value()) { // TS 23.256 5.2.3.2 step 3
                if (const auto aa = smf::service_level_aa_of_complete(*n1_sm_msg_bytes)) {
                    if (session_uuaa == nullptr || !session_uuaa->answered(sm_context_ref, *aa)) {
                        spdlog::warn("smf: smContextRef {}: an answer to its USS that nobody waits "
                                     "for",
                                     sm_context_ref);
                    }
                    sbi_core::http2::Response resp;
                    resp.status = 204;
                    return resp;
                }
                // TS 23.256 5.2.5.2.2: the drone wants C2 communication on the session it has.
                const auto wanted = smf::service_level_aa_of_modification(*n1_sm_msg_bytes);
                const auto authorized = stored_ctx->value(kUuaaKey, json::object());
                if (wanted.has_value() && session_uuaa != nullptr && !authorized.empty() &&
                    !waits_for_uss(*stored_ctx)) {
                    constexpr std::uint8_t kRequestRejected = 31;
                    auto aa = uas::decode_service_level_aa(*wanted);
                    const auto& message = *n1_sm_msg_bytes;
                    if (!aa.has_value() || aa->device_id.empty()) {
                        send_to_ue(
                            release_deps,
                            *stored_ctx,
                            smf::modification_reject(message[1], message[2], kRequestRejected));
                    } else if (!session_uuaa->busy_with(sm_context_ref)) { // else it is repeated
                        smf::SessionUuaa::Session session;
                        session.ref = sm_context_ref;
                        session.pdu_session_id = message[1];
                        session.only_c2 = true;
                        session.modification_pti = message[2];
                        session.login.gpsi = authorized.value("gpsi", std::string{});
                        session.login.device_id = aa->device_id;
                        session.login.notification_uri =
                            self_base_url + "/nsmf-callback/v1/uuaa/" + sm_context_ref;
                        session.login.dnn = stored_ctx->value("dnn", std::string{});
                        session.login.snssai = stored_ctx->at("sNssai");
                        session.login.ip = address_of(*stored_ctx);
                        if (aa->payloads.empty()) { // the USS may know the pair without it
                            aa->payloads.push_back({.type = uas::kC2Payload, .data = {}});
                        }
                        session_uuaa->ask_uss(std::move(session), aa->payloads);
                    }
                    sbi_core::http2::Response resp;
                    resp.status = 204;
                    return resp;
                }
            }

            // ADR-0523, TS 23.502 4.3.4.2: the 5GSM messages of a PDU session release.
            //   PDU SESSION RELEASE REQUEST (trigger 1a): step 2 (+2ch), then 3a -- this response
            //   carries the PDU SESSION RELEASE COMMAND (the UE's PTI, 5GSM cause #36 "regular
            //   deactivation") and, with the user plane active, the N2 SM Resource Release request.
            //   PDU SESSION RELEASE COMPLETE (10a): 10b, and steps 11-12.
            if (n1_sm_msg_bytes.has_value()) {
                const auto sm = smf::nas5gsm::decode_sm_header(*n1_sm_msg_bytes);
                using smf::nas5gsm::SmMessage;
                if (sm.has_value() &&
                    sm->message_type == static_cast<std::uint8_t>(SmMessage::kReleaseRequest)) {
                    auto ctx = *stored_ctx;
                    if (is_passed_on(ctx) && !ctx.value("releasePending", false)) {
                        // ADR-0922, 4.3.4.3 step 1a: the anchor decides, and asks for it here. When
                        // it does not answer, the session ends here.
                        json update = sbi_gen::HsmfUpdateData{};
                        update["requestIndication"] =
                            sbi_gen::RequestIndication::UE_REQ_PDU_SES_REL;
                        update["pti"] = sm->pti;
                        const auto asked =
                            release_deps.peers->send(ctx.at(kPeerSmfKey), "/modify", update);
                        if (asked.has_value() && (asked->status == 204 || asked->status == 200)) {
                            sbi_core::http2::Response resp;
                            resp.status = 204;
                            return resp;
                        }
                        spdlog::warn("smf: the anchor SMF of smContextRef {} did not take the UE's "
                                     "release request ({})",
                                     sm_context_ref,
                                     asked.has_value() ? std::to_string(asked->status)
                                                       : asked.error());
                    }
                    if (!ctx.value("releasePending", false)) {
                        release_user_plane_and_charging(release_deps, sm_context_ref, ctx);
                        ctx["releasePending"] = true;
                        release_deps.sm_contexts.update(sm_context_ref, ctx);
                    }
                    constexpr std::uint8_t kRegularDeactivation = 36;
                    const auto command = smf::nas5gsm::encode_release_command(
                        sm->pdu_session_id, sm->pti, kRegularDeactivation);
                    release_deps.release_command_counter.Add(1);
                    sbi_gen::SmContextUpdatedData updated{};
                    sbi_gen::RefToBinaryData n1_ref{};
                    n1_ref.contentId = "n1SmMsg";
                    updated.n1SmMsg = n1_ref;
                    std::vector<sbi_core::multipart::Part> parts(2);
                    if (ctx.value(kActiveAtGnbKey, false)) {
                        updated.n2SmInfoType = sbi_gen::N2SmInfoType{};
                        updated.n2SmInfoType->value = sbi_gen::N2SmInfoType::PDU_RES_REL_CMD;
                        sbi_gen::RefToBinaryData n2_ref{};
                        n2_ref.contentId = "n2SmInfo";
                        updated.n2SmInfo = n2_ref;
                        parts.push_back(ngap_part("n2SmInfo", release_command_transfer()));
                    }
                    sbi_core::multipart::Part& json_part = parts[0];
                    json_part.content_type = "application/json";
                    json_part.body = json(updated).dump();
                    sbi_core::multipart::Part& bin_part = parts[1];
                    bin_part.content_type = "application/vnd.3gpp.5gnas";
                    bin_part.content_id = "n1SmMsg";
                    bin_part.body.assign(command.begin(), command.end());
                    const auto encoded = sbi_core::multipart::encode(parts);
                    sbi_core::http2::Response resp;
                    resp.status = 200;
                    resp.headers.emplace("content-type", encoded.content_type_header);
                    resp.body = encoded.body;
                    spdlog::info("smf: UE requested release of smContextRef {} (PTI {}): PDU "
                                 "SESSION RELEASE COMMAND returned to the AMF",
                                 sm_context_ref,
                                 sm->pti);
                    return resp;
                }
                if (sm.has_value() &&
                    sm->message_type == static_cast<std::uint8_t>(SmMessage::kReleaseComplete)) {
                    if (release_deps.peers->answers.arrived(sm_context_ref, {})) {
                        // ADR-0922: the anchor hears of it, and its StatusNotify ends the session.
                    } else if (stored_ctx->value("releasePending", false)) {
                        complete_release(release_deps, sm_context_ref, *stored_ctx);
                    } else {
                        spdlog::warn("smf: PDU SESSION RELEASE COMPLETE for smContextRef {} with "
                                     "no release under way -- ignored",
                                     sm_context_ref);
                    }
                    sbi_core::http2::Response resp;
                    resp.status = 204;
                    return resp;
                }
                // ADR-0745 phase 2, TS 23.502 4.3.3.2 step 11: the UE's answer to a network-
                // requested modification. A COMMAND REJECT is recorded, not rolled back (the
                // SDF rules of step 8 stay on the UPF; disclosed in the ADR).
                if (const auto answer = smf::modification::decode_ue_answer(*n1_sm_msg_bytes);
                    answer.has_value()) {
                    auto ctx = *stored_ctx;
                    ctx["lastModificationAnswer"] =
                        answer->complete
                            ? json{{"complete", true}}
                            : json{{"complete", false}, {"cause", answer->cause.value_or(0)}};
                    sm_contexts.update(sm_context_ref, ctx);
                    if (answer->complete) {
                        spdlog::info("smf: PDU SESSION MODIFICATION COMPLETE for smContextRef {}",
                                     sm_context_ref);
                    } else {
                        spdlog::warn("smf: PDU SESSION MODIFICATION COMMAND REJECT for "
                                     "smContextRef {}, 5GSM cause {}",
                                     sm_context_ref,
                                     answer->cause.value_or(0));
                    }
                    sbi_core::http2::Response resp;
                    resp.status = 204;
                    return resp;
                }
            }

            // ADR-0660, TS 23.502 4.2.6 steps 5-7 (AN release): upCnxState DEACTIVATED. Step 6a,
            // N4 Session Modification "Buffering on": the downlink FAR buffers and the UPF
            // reports the first downlink packet (steps 2a-3c of 4.2.3.3 take it from there).
            if (body->upCnxState.has_value() &&
                body->upCnxState->value == sbi_gen::UpCnxState::DEACTIVATED) {
                auto ctx = *stored_ctx;
                if (!deactivate_user_plane(
                        pfcp_peer, ctx, "Session Modification (AN release, buffering on)")) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "The UPF did not accept the N4 Session Modification that turns "
                        "downlink buffering on",
                        "SYSTEM_FAILURE");
                }
                sm_contexts.update(sm_context_ref, ctx);
                sbi_gen::SmContextUpdatedData updated{};
                updated.upCnxState = sbi_gen::UpCnxState{};
                updated.upCnxState->value = sbi_gen::UpCnxState::DEACTIVATED;
                sbi_core::http2::Response resp;
                resp.status = 200;
                resp.headers.emplace("content-type", "application/json");
                resp.body = json(updated).dump();
                spdlog::info("smf: user plane of smContextRef {} deactivated, downlink buffering "
                             "on at the UPF",
                             sm_context_ref);
                return resp;
            }

            // ADR-0660, TS 23.502 4.2.3.2 (Service Request), the SMF's answer to upCnxState
            // ACTIVATING: the N2 SM information (PDU Session Resource Setup Request Transfer,
            // with the UPF's N3 F-TEID) for the gNB. The gNB's PDU_RES_SETUP_RSP then moves the
            // downlink FAR back to forwarding (install_downlink_far below), which releases the
            // UPF's buffer.
            if (body->upCnxState.has_value() &&
                body->upCnxState->value == sbi_gen::UpCnxState::ACTIVATING) {
                const auto setup_bytes = setup_request_transfer_from(*stored_ctx);
                if (setup_bytes.empty()) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "No UPF N3 F-TEID on record -- cannot build the "
                        "PDUSessionResourceSetupRequestTransfer",
                        "SYSTEM_FAILURE");
                }
                auto ctx = *stored_ctx;
                ctx[smf::dl_paging::kUpCnxStateKey] = sbi_gen::UpCnxState::ACTIVATING;
                ctx[smf::dl_paging::kPagingPendingKey] = false;
                ctx[smf::dl_paging::kUeUnreachableKey] = false;
                sm_contexts.update(sm_context_ref, ctx);

                sbi_gen::SmContextUpdatedData resp_data{};
                resp_data.upCnxState = sbi_gen::UpCnxState{};
                resp_data.upCnxState->value = sbi_gen::UpCnxState::ACTIVATING;
                resp_data.n2SmInfoType = sbi_gen::N2SmInfoType{};
                resp_data.n2SmInfoType->value = sbi_gen::N2SmInfoType::PDU_RES_SETUP_REQ;
                sbi_gen::RefToBinaryData n2_info_ref{};
                n2_info_ref.contentId = "n2SmInfo";
                resp_data.n2SmInfo = n2_info_ref;
                sbi_core::multipart::Part json_part;
                json_part.content_type = "application/json";
                json_part.body = json(resp_data).dump();
                sbi_core::multipart::Part bin_part;
                bin_part.content_type = "application/vnd.3gpp.ngap";
                bin_part.content_id = "n2SmInfo";
                bin_part.body.assign(setup_bytes.begin(), setup_bytes.end());
                const auto encoded = sbi_core::multipart::encode({json_part, bin_part});
                sbi_core::http2::Response resp;
                resp.status = 200;
                resp.headers.emplace("content-type", encoded.content_type_header);
                resp.body = encoded.body;
                spdlog::info("smf: user plane of smContextRef {} activating: N2 SM information "
                             "returned to the AMF",
                             sm_context_ref);
                return resp;
            }

            // The answer to an UpdateSMContext that carries N2 SM information.
            const auto n2_answer = [](const std::string& type,
                                      const std::vector<std::uint8_t>& transfer,
                                      const std::optional<std::string>& ho_state = std::nullopt) {
                sbi_gen::SmContextUpdatedData data{};
                data.n2SmInfoType = sbi_gen::N2SmInfoType{};
                data.n2SmInfoType->value = type;
                sbi_gen::RefToBinaryData ref{};
                ref.contentId = "n2SmInfo";
                data.n2SmInfo = ref;
                if (ho_state.has_value()) {
                    data.hoState = sbi_gen::HoState{};
                    data.hoState->value = *ho_state;
                }
                sbi_core::multipart::Part json_part;
                json_part.content_type = "application/json";
                json_part.body = json(data).dump();
                sbi_core::multipart::Part bin_part;
                bin_part.content_type = "application/vnd.3gpp.ngap";
                bin_part.content_id = "n2SmInfo";
                bin_part.body.assign(transfer.begin(), transfer.end());
                const auto encoded = sbi_core::multipart::encode({json_part, bin_part});
                sbi_core::http2::Response resp;
                resp.status = 200;
                resp.headers.emplace("content-type", encoded.content_type_header);
                resp.body = encoded.body;
                return resp;
            };

            // ADR-0249, ADR-0882: TS 23.502 4.9.1.3.2 steps 4 to 7, N2 handover preparation. The
            // target gNB gets the session as it is now: the UPF's N3 tunnel, every QoS flow and
            // the Session-AMBR. The source gNB's Handover Required Transfer, when the AMF sends it,
            // says whether it has a direct path to the target.
            if (body->n2SmInfoType.has_value() &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::HANDOVER_REQUIRED) {
                std::optional<bool> direct_path;
                if (has_n2_sm_info_bytes) {
                    direct_path = smf::handover::direct_path_available(n2_sm_info_bytes);
                    if (!direct_path.has_value()) {
                        return n2_sm_info_not_decodable("HandoverRequiredTransfer");
                    }
                }
                const auto setup_bytes = setup_request_transfer_from(*stored_ctx);
                if (setup_bytes.empty()) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "No UPF N3 F-TEID on record for this SM context -- cannot build the "
                        "PDUSessionResourceSetupRequestTransfer for the handover",
                        "SYSTEM_FAILURE");
                }
                auto ctx = *stored_ctx;
                ctx[smf::handover::kStateKey] = sbi_gen::HoState::PREPARING;
                ctx[smf::handover::kDirectPathKey] = direct_path.value_or(false);
                ctx.erase(smf::handover::kTargetKey);
                sm_contexts.update(sm_context_ref, ctx);
                spdlog::info("smf: smContextRef {}: handover prepared, {} path between the gNBs",
                             sm_context_ref,
                             direct_path.value_or(false) ? "direct" : "no direct");
                return n2_answer(sbi_gen::N2SmInfoType::PDU_RES_SETUP_REQ,
                                 setup_bytes,
                                 sbi_gen::HoState::PREPARING);
            }

            // ADR-0248, ADR-0882: the same, steps 10 and 11. The target gNB's tunnel is kept, and
            // the downlink stays where it is until the UE has arrived (hoState COMPLETED). The
            // source gNB is told where to send what still reaches it.
            if (body->n2SmInfoType.has_value() && has_n2_sm_info_bytes &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::HANDOVER_REQ_ACK) {
                const auto answer = smf::handover::decode_request_acknowledge(n2_sm_info_bytes);
                if (!answer.has_value()) {
                    spdlog::warn("smf: HandoverRequestAcknowledgeTransfer for smContextRef {}: {}",
                                 sm_context_ref,
                                 answer.error());
                    return n2_sm_info_not_decodable("HandoverRequestAcknowledgeTransfer");
                }
                auto ctx = *stored_ctx;
                auto forwarding = answer->forwarding;
                if (forwarding.has_value() && !ctx.value(smf::handover::kDirectPathKey, false)) {
                    std::vector<std::pair<std::uint16_t, smf::ulcl::Tunnel>> created;
                    const bool made =
                        handover_settings.indirect_forwarding &&
                        send_n4_modification(pfcp_peer,
                                             ctx,
                                             smf::handover::build_forwarding_ies(*forwarding),
                                             "Session Modification (handover, forwarding)",
                                             nullptr,
                                             &created);
                    forwarding.reset();
                    for (const auto& [pdr_id, tunnel] : created) {
                        if (made && pdr_id == smf::handover::kForwardingPdrId) {
                            forwarding = tunnel;
                        }
                    }
                    if (forwarding.has_value()) {
                        ctx[smf::handover::kForwardingKey] =
                            ctx.value(smf::handover::kForwardingKey, std::uint64_t{0}) + 1;
                        ctx[smf::handover::kForwardsKey] = true;
                    } else if (handover_settings.indirect_forwarding) {
                        spdlog::warn("smf: smContextRef {}: no forwarding tunnel at the UPF; the "
                                     "handover goes on without",
                                     sm_context_ref);
                    }
                }
                const auto command =
                    smf::handover::encode_command(forwarding, answer->forwarded_qfis);
                if (command.empty()) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "Failed to PER-encode a HandoverCommandTransfer",
                        "SYSTEM_FAILURE");
                }
                ctx[smf::handover::kStateKey] = sbi_gen::HoState::PREPARED;
                ctx[smf::handover::kTargetKey] = smf::handover::to_json(answer->downlink);
                sm_contexts.update(sm_context_ref, ctx);
                spdlog::info("smf: smContextRef {}: the target gNB took the session, {}",
                             sm_context_ref,
                             !forwarding.has_value() ? "without forwarding"
                             : ctx.value(smf::handover::kDirectPathKey, false)
                                 ? "with direct forwarding"
                                 : "with forwarding through the UPF");
                return n2_answer(
                    sbi_gen::N2SmInfoType::HANDOVER_CMD, command, sbi_gen::HoState::PREPARED);
            }

            // ADR-0092, TS 23.502 4.9.1.2.2 steps 2 to 6: the UE is at the target gNB already
            // (handover over Xn), so its tunnel is the downlink's at once.
            if (body->n2SmInfoType.has_value() && has_n2_sm_info_bytes &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::PATH_SWITCH_REQ) {
                auto* request = static_cast<PathSwitchRequestTransfer_t*>(
                    ngap_per_decode(&asn_DEF_PathSwitchRequestTransfer, n2_sm_info_bytes));
                if (request == nullptr) {
                    return n2_sm_info_not_decodable("PathSwitchRequestTransfer");
                }
                const auto gnb = read_gtp_tunnel(request->dL_NGU_UP_TNLInformation);
                ASN_STRUCT_FREE(asn_DEF_PathSwitchRequestTransfer, request);
                if (!gnb.has_value()) {
                    return sbi_core::http2::problem_response(
                        400,
                        "Bad Request",
                        "PathSwitchRequestTransfer has no IPv4 GTP-U dL-NGU-UP-TNLInformation",
                        "UNSPECIFIED_MSG_FAILURE");
                }
                if (const auto error = point_downlink_at(pfcp_peer,
                                                         sm_contexts,
                                                         sm_context_ref,
                                                         {gnb->teid, gnb->ipv4},
                                                         "Session Modification (path switch)",
                                                         /*end_marker=*/true)) {
                    return sbi_core::http2::problem_response(
                        500, "Internal Server Error", *error, "SYSTEM_FAILURE");
                }
                const auto acknowledge = path_switch_acknowledge_from(*stored_ctx);
                if (acknowledge.empty()) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "Failed to PER-encode a PathSwitchRequestAcknowledgeTransfer",
                        "SYSTEM_FAILURE");
                }
                // ADR-0463: TS 33.128 6.2.3.2.3 -- the Xn handover (path switch) modifies the
                // session and the SMF answers UpdateSMContext.
                if (li_poi && stored_ctx->contains("li")) {
                    li_poi->report_modification(smf::li_session_from_context(*stored_ctx));
                }
                return n2_answer(sbi_gen::N2SmInfoType::PATH_SWITCH_REQ_ACK, acknowledge);
            }

            // ADR-0259: three more real N2SmInfoType values. All three hand SMF a new NG-RAN
            // DOWNLINK endpoint, so all three have exactly the real UPF consequence ADR-0092
            // built for PATH_SWITCH_REQ -- repoint the downlink FAR. That code is factored into
            // install_downlink_far rather than copied three more times. What differs per value is
            // the transfer it arrives in, where the tunnel sits inside it, and what SMF answers:
            //
            //   PDU_RES_SETUP_RSP  PDUSessionResourceSetupResponseTransfer    dLQosFlowPerTNL  204
            //   PDU_RES_MOD_RSP    PDUSessionResourceModifyResponseTransfer   dL_NGU_UP_TNL*   204
            //   PDU_RES_MOD_IND    PDUSessionResourceModifyIndicationTransfer dLQosFlowPerTNL  200
            //
            // (*) OPTIONAL in the real ASN.1 -- read from the generated struct, not assumed.
            // Absent means the modification changed no downlink endpoint, which is a legal
            // answer: SMF acknowledges without touching UPF rather than rejecting.
            //
            // PDU_RES_MOD_IND is the only one of the three that owes an N2 answer:
            // PDUSessionResourceModifyConfirmTransfer (TS 38.413 §9.3.4.6), whose
            // qosFlowModifyConfirmList and uLNGU-UP-TNLInformation are both MANDATORY -- the QFIs
            // are echoed from the indication's own associatedQosFlowList (SMF confirms the flows
            // NG-RAN actually named, it does not invent a set), and the uplink tunnel is UPF's
            // own real N3 F-TEID, the same one PATH_SWITCH_REQ_ACK returns.
            const bool is_setup_rsp =
                body->n2SmInfoType.has_value() &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::PDU_RES_SETUP_RSP;
            const bool is_mod_rsp =
                body->n2SmInfoType.has_value() &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::PDU_RES_MOD_RSP;
            const bool is_mod_ind =
                body->n2SmInfoType.has_value() &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::PDU_RES_MOD_IND;
            if ((is_setup_rsp || is_mod_rsp || is_mod_ind) && has_n2_sm_info_bytes) {
                const char* type_name = is_setup_rsp ? "PDUSessionResourceSetupResponseTransfer"
                                        : is_mod_rsp ? "PDUSessionResourceModifyResponseTransfer"
                                                     : "PDUSessionResourceModifyIndicationTransfer";
                std::optional<GtpTunnelEndpoint> dl_endpoint;
                std::vector<long> confirmed_qfis;
                std::vector<long> mod_accepted_qfis;
                std::vector<long> mod_failed_qfis;           // ADR-0837
                std::optional<smf::ulcl::Tunnel> mod_uplink; // ADR-0883
                {
                    PDUSessionResourceSetupResponseTransfer_t* setup_rsp = nullptr;
                    PDUSessionResourceModifyResponseTransfer_t* mod_rsp = nullptr;
                    PDUSessionResourceModifyIndicationTransfer_t* mod_ind = nullptr;
                    const QosFlowPerTNLInformation_t* per_tnl = nullptr;
                    const UPTransportLayerInformation_t* bare_tnl = nullptr;
                    bool decode_failed = false;
                    if (is_setup_rsp) {
                        setup_rsp = static_cast<PDUSessionResourceSetupResponseTransfer_t*>(
                            ngap_per_decode(&asn_DEF_PDUSessionResourceSetupResponseTransfer,
                                            n2_sm_info_bytes));
                        decode_failed = setup_rsp == nullptr;
                        if (setup_rsp != nullptr) {
                            per_tnl = setup_rsp->dLQosFlowPerTNLInformation;
                        }
                    } else if (is_mod_rsp) {
                        mod_rsp = static_cast<PDUSessionResourceModifyResponseTransfer_t*>(
                            ngap_per_decode(&asn_DEF_PDUSessionResourceModifyResponseTransfer,
                                            n2_sm_info_bytes));
                        decode_failed = mod_rsp == nullptr;
                        if (mod_rsp != nullptr) {
                            bare_tnl = mod_rsp->dL_NGU_UP_TNLInformation;
                            if (mod_rsp->uL_NGU_UP_TNLInformation != nullptr) {
                                if (const auto named =
                                        read_gtp_tunnel(mod_rsp->uL_NGU_UP_TNLInformation);
                                    named.has_value()) {
                                    mod_uplink = smf::ulcl::Tunnel{named->teid, named->ipv4};
                                }
                            }
                            // ADR-0745 phase 2: the QoS flows the AN added (TS 38.413 9.3.4.4).
                            const auto* added = mod_rsp->qosFlowAddOrModifyResponseList;
                            for (int i = 0; added != nullptr && i < added->list.count; ++i) {
                                if (const auto* item = added->list.array[i]; item != nullptr) {
                                    mod_accepted_qfis.push_back(item->qosFlowIdentifier);
                                }
                            }
                            const auto* failed = mod_rsp->qosFlowFailedToAddOrModifyList;
                            for (int i = 0; failed != nullptr && i < failed->list.count; ++i) {
                                if (const auto* item = failed->list.array[i]; item != nullptr) {
                                    mod_failed_qfis.push_back(item->qosFlowIdentifier);
                                }
                            }
                        }
                    } else {
                        mod_ind = static_cast<PDUSessionResourceModifyIndicationTransfer_t*>(
                            ngap_per_decode(&asn_DEF_PDUSessionResourceModifyIndicationTransfer,
                                            n2_sm_info_bytes));
                        decode_failed = mod_ind == nullptr;
                        if (mod_ind != nullptr) {
                            per_tnl = mod_ind->dLQosFlowPerTNLInformation;
                        }
                    }
                    auto free_transfer = [&]() {
                        if (setup_rsp != nullptr) {
                            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceSetupResponseTransfer,
                                            setup_rsp);
                        }
                        if (mod_rsp != nullptr) {
                            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceModifyResponseTransfer,
                                            mod_rsp);
                        }
                        if (mod_ind != nullptr) {
                            ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceModifyIndicationTransfer,
                                            mod_ind);
                        }
                    };
                    if (decode_failed) {
                        free_transfer();
                        return n2_sm_info_not_decodable(type_name);
                    }
                    if (per_tnl != nullptr) {
                        dl_endpoint = read_gtp_tunnel(per_tnl->uPTransportLayerInformation);
                        if (!dl_endpoint.has_value()) {
                            free_transfer();
                            return sbi_core::http2::problem_response(
                                400,
                                "Bad Request",
                                std::string(type_name) +
                                    "'s dLQosFlowPerTNLInformation carries no real IPv4 GTP-U "
                                    "tunnel",
                                "UNSPECIFIED_MSG_FAILURE");
                        }
                        const auto* associated = per_tnl->associatedQosFlowList;
                        for (int i = 0; associated != nullptr && i < associated->list.count; ++i) {
                            const auto* item = associated->list.array[i];
                            if (item != nullptr) {
                                confirmed_qfis.push_back(item->qosFlowIdentifier);
                            }
                        }
                    } else if (bare_tnl != nullptr) {
                        // Present-but-malformed is a real error; ABSENT is not (see above).
                        dl_endpoint = read_gtp_tunnel(bare_tnl);
                        if (!dl_endpoint.has_value()) {
                            free_transfer();
                            return sbi_core::http2::problem_response(
                                400,
                                "Bad Request",
                                std::string(type_name) +
                                    "'s dL-NGU-UP-TNLInformation is present but carries no real "
                                    "IPv4 GTP-U tunnel",
                                "UNSPECIFIED_MSG_FAILURE");
                        }
                    }
                    free_transfer();
                }

                if (dl_endpoint.has_value()) {
                    if (!stored_ctx->contains("upSeid") || !stored_ctx->contains("upfIp")) {
                        return sbi_core::http2::problem_response(
                            500,
                            "Internal Server Error",
                            "No real N4 session on record for this SM context (established before "
                            "UPF was reachable) -- cannot address a real PFCP Session "
                            "Modification",
                            "SYSTEM_FAILURE");
                    }
                    const auto error = point_downlink_at(
                        pfcp_peer,
                        sm_contexts,
                        sm_context_ref,
                        {dl_endpoint->teid, dl_endpoint->ipv4},
                        is_setup_rsp ? "PDU_RES_SETUP_RSP"
                                     : (is_mod_rsp ? "PDU_RES_MOD_RSP" : "PDU_RES_MOD_IND"),
                        /*end_marker=*/false);
                    if (error.has_value()) {
                        return sbi_core::http2::problem_response(
                            500, "Internal Server Error", *error, "SYSTEM_FAILURE");
                    }
                } else {
                    spdlog::info("smf: {} carried no downlink endpoint -- acknowledged with no "
                                 "UPF change, which is what an absent OPTIONAL "
                                 "dL-NGU-UP-TNLInformation means",
                                 type_name);
                }

                // ADR-0745 phase 2, TS 23.502 4.3.3.2 steps 7-8: the SDF flows of a network-
                // requested modification go to the UPF once the AN has accepted their QFIs.
                if (is_mod_rsp && is_passed_on(*stored_ctx)) { // ADR-0922
                    release_deps.peers->answers.arrived(sm_context_ref,
                                                        {mod_accepted_qfis, mod_failed_qfis});
                } else if (is_mod_rsp) {
                    if (const auto error = finish_pcc_modification(release_deps,
                                                                   sm_context_ref,
                                                                   mod_accepted_qfis,
                                                                   mod_failed_qfis,
                                                                   mod_uplink,
                                                                   AnAnswer::Modified);
                        error.has_value()) {
                        // ADR-0750: say why, so a 500 here is diagnosable from the SMF log.
                        spdlog::warn("smf: new SDF QoS flows for smContextRef {} not installed: {}",
                                     sm_context_ref,
                                     *error);
                        return sbi_core::http2::problem_response(
                            500, "Internal Server Error", *error, "SYSTEM_FAILURE");
                    }
                } else {
                    run_waiting(release_deps, sm_context_ref); // ADR-0883
                }

                if (!is_mod_ind) {
                    sbi_core::http2::Response resp;
                    resp.status = 204;
                    return resp;
                }

                // PDU_RES_MOD_CFM: both of its fields are MANDATORY in the real ASN.1.
                if (!stored_ctx->contains("ulTeid") || !stored_ctx->contains("ulIpv4")) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "No real UPF N3 uplink F-TEID on record for this SM context -- "
                        "PDUSessionResourceModifyConfirmTransfer's uLNGU-UP-TNLInformation is "
                        "mandatory and this build will not fabricate one",
                        "SYSTEM_FAILURE");
                }
                const auto ul_teid = stored_ctx->at("ulTeid").get<std::uint32_t>();
                const auto ul_ipv4 = stored_ctx->at("ulIpv4").get<std::vector<std::uint8_t>>();
                if (ul_ipv4.size() != 4) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "Stored UPF N3 address is not a real 4-octet IPv4 address",
                        "SYSTEM_FAILURE");
                }

                PDUSessionResourceModifyConfirmTransfer_t confirm{};
                for (const auto qfi : confirmed_qfis) {
                    auto* item = static_cast<QosFlowModifyConfirmItem_t*>(
                        std::calloc(1, sizeof(QosFlowModifyConfirmItem_t)));
                    item->qosFlowIdentifier = qfi;
                    ASN_SEQUENCE_ADD(&::ngap::ensure(confirm.qosFlowModifyConfirmList).list, item);
                }
                ::ngap::ensure(confirm.uLNGU_UP_TNLInformation).present =
                    UPTransportLayerInformation_PR_gTPTunnel;
                auto* ul_gtp_tunnel =
                    static_cast<GTPTunnel_t*>(std::calloc(1, sizeof(GTPTunnel_t)));
                const std::uint8_t ul_teid_bytes[4] = {
                    static_cast<std::uint8_t>((ul_teid >> 24) & 0xFF),
                    static_cast<std::uint8_t>((ul_teid >> 16) & 0xFF),
                    static_cast<std::uint8_t>((ul_teid >> 8) & 0xFF),
                    static_cast<std::uint8_t>(ul_teid & 0xFF)};
                ul_gtp_tunnel->gTP_TEID.buf = static_cast<std::uint8_t*>(std::malloc(4));
                std::memcpy(ul_gtp_tunnel->gTP_TEID.buf, ul_teid_bytes, 4);
                ul_gtp_tunnel->gTP_TEID.size = 4;
                ul_gtp_tunnel->transportLayerAddress.buf =
                    static_cast<std::uint8_t*>(std::malloc(4));
                std::memcpy(ul_gtp_tunnel->transportLayerAddress.buf, ul_ipv4.data(), 4);
                ul_gtp_tunnel->transportLayerAddress.size = 4;
                ul_gtp_tunnel->transportLayerAddress.bits_unused = 0;
                confirm.uLNGU_UP_TNLInformation->choice.gTPTunnel = ul_gtp_tunnel;

                const auto confirm_bytes =
                    ngap_per_encode(&asn_DEF_PDUSessionResourceModifyConfirmTransfer, &confirm);
                ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceModifyConfirmTransfer,
                                              &confirm);
                if (confirm_bytes.empty()) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "Failed to PER-encode a real PDUSessionResourceModifyConfirmTransfer",
                        "SYSTEM_FAILURE");
                }

                sbi_gen::SmContextUpdatedData resp_data{};
                resp_data.n2SmInfoType = sbi_gen::N2SmInfoType{};
                resp_data.n2SmInfoType->value = sbi_gen::N2SmInfoType::PDU_RES_MOD_CFM;
                sbi_gen::RefToBinaryData n2_info_ref{};
                n2_info_ref.contentId = "n2SmInfo";
                resp_data.n2SmInfo = n2_info_ref;

                sbi_core::multipart::Part json_part;
                json_part.content_type = "application/json";
                json_part.body = json(resp_data).dump();
                sbi_core::multipart::Part bin_part;
                bin_part.content_type = "application/vnd.3gpp.ngap";
                bin_part.content_id = "n2SmInfo";
                bin_part.body.assign(confirm_bytes.begin(), confirm_bytes.end());
                const auto encoded = sbi_core::multipart::encode({json_part, bin_part});

                sbi_core::http2::Response resp;
                resp.status = 200;
                resp.headers.emplace("content-type", encoded.content_type_header);
                resp.body = encoded.body;
                return resp;
            }

            // ADR-0261, ADR-0271, ADR-0882: the end of an N2 handover, told in `hoState`. COMPLETED
            // (TS 23.502 4.9.1.3.3 step 7): the UE is at the target gNB, whose tunnel is the
            // downlink's from now on; a session the target did not take has no user plane any
            // more. CANCELLED (4.9.1.4): everything stays at the source gNB.
            if (body->hoState.has_value() &&
                (body->hoState->value == sbi_gen::HoState::COMPLETED ||
                 body->hoState->value == sbi_gen::HoState::CANCELLED)) {
                const bool completed = body->hoState->value == sbi_gen::HoState::COMPLETED;
                const auto before = stored_ctx->value(smf::handover::kStateKey, std::string{});
                const bool in_handover =
                    before == sbi_gen::HoState::PREPARING || before == sbi_gen::HoState::PREPARED;
                const auto target =
                    smf::handover::tunnel_from(*stored_ctx, smf::handover::kTargetKey);
                if (completed && in_handover && target.has_value()) {
                    if (const auto error = point_downlink_at(pfcp_peer,
                                                             sm_contexts,
                                                             sm_context_ref,
                                                             *target,
                                                             "Session Modification (handover)",
                                                             /*end_marker=*/true)) {
                        return sbi_core::http2::problem_response(
                            500, "Internal Server Error", *error, "SYSTEM_FAILURE");
                    }
                }
                auto ctx = sm_contexts.get(sm_context_ref).value_or(*stored_ctx);
                if (completed && in_handover && !target.has_value() &&
                    !deactivate_user_plane(
                        pfcp_peer, ctx, "Session Modification (not taken by the target gNB)")) {
                    return sbi_core::http2::problem_response(
                        500,
                        "Internal Server Error",
                        "The UPF did not accept the end of the user plane at the source gNB",
                        "SYSTEM_FAILURE");
                }
                ctx[smf::handover::kStateKey] = body->hoState->value;
                ctx.erase(smf::handover::kTargetKey);
                ctx.erase(smf::handover::kDirectPathKey);
                ctx.erase(smf::handover::kForwardsKey);
                sm_contexts.update(sm_context_ref, ctx);
                run_waiting(release_deps, sm_context_ref); // ADR-0883
                if (stored_ctx->value(smf::handover::kForwardsKey, false)) {
                    const auto tunnel = ctx.value(smf::handover::kForwardingKey, std::uint64_t{0});
                    // After the arrival the source gNB still has packets to forward (step 11).
                    later.run_after(
                        std::chrono::milliseconds(
                            completed ? handover_settings.forwarding_release_milliseconds : 0),
                        [&pfcp_peer, &sm_contexts, sm_context_ref, tunnel] {
                            release_forwarding_tunnel(
                                pfcp_peer, sm_contexts, sm_context_ref, tunnel);
                        });
                }
                spdlog::info("smf: smContextRef {}: handover {}{}",
                             sm_context_ref,
                             completed ? "completed" : "cancelled",
                             completed && in_handover && !target.has_value()
                                 ? ", the target gNB did not take this session: no user plane"
                                 : "");

                sbi_gen::SmContextUpdatedData resp_data{};
                resp_data.hoState = sbi_gen::HoState{};
                resp_data.hoState->value = body->hoState->value;
                // ADR-0463: TS 33.128 6.2.3.2.3 -- N2 handover execution completed (4.9.1.3).
                if (completed && li_poi && ctx.contains("li")) {
                    li_poi->report_modification(smf::li_session_from_context(ctx));
                }
                sbi_core::http2::Response resp;
                resp.status = 200;
                resp.headers.emplace("content-type", "application/json");
                resp.body = json(resp_data).dump();
                return resp;
            }

            // ADR-0260: the remainder of TS 29.502's 26 N2SmInfoType values, so the enum is fully
            // accounted for rather than falling through to a blanket 204 that acknowledged
            // anything at all.
            //
            // Ten more values really arrive at SMF from AMF. Every one decodes its own real
            // transfer -- which is what turns a malformed peer message into a 400 instead of a
            // silently accepted 204 -- and three of them owe a real N2 answer back.
            static const AckOnlyN2SmInfo kAckOnlyN2SmInfos[] = {
                {&sbi_gen::N2SmInfoType::PDU_RES_SETUP_FAIL,
                 &asn_DEF_PDUSessionResourceSetupUnsuccessfulTransfer,
                 "PDUSessionResourceSetupUnsuccessfulTransfer"},
                {&sbi_gen::N2SmInfoType::PDU_RES_MOD_FAIL,
                 &asn_DEF_PDUSessionResourceModifyUnsuccessfulTransfer,
                 "PDUSessionResourceModifyUnsuccessfulTransfer"},
                {&sbi_gen::N2SmInfoType::PDU_RES_REL_RSP,
                 &asn_DEF_PDUSessionResourceReleaseResponseTransfer,
                 "PDUSessionResourceReleaseResponseTransfer"},
                {&sbi_gen::N2SmInfoType::PDU_RES_NTY,
                 &asn_DEF_PDUSessionResourceNotifyTransfer,
                 "PDUSessionResourceNotifyTransfer"},
                {&sbi_gen::N2SmInfoType::PDU_RES_NTY_REL,
                 &asn_DEF_PDUSessionResourceNotifyReleasedTransfer,
                 "PDUSessionResourceNotifyReleasedTransfer"},
                {&sbi_gen::N2SmInfoType::SECONDARY_RAT_USAGE,
                 &asn_DEF_SecondaryRATDataUsageReportTransfer,
                 "SecondaryRATDataUsageReportTransfer"},
                {&sbi_gen::N2SmInfoType::UE_CONTEXT_SUSPEND_REQ,
                 &asn_DEF_UEContextSuspendRequestTransfer,
                 "UEContextSuspendRequestTransfer"},
            };
            if (body->n2SmInfoType.has_value()) {
                for (const auto& entry : kAckOnlyN2SmInfos) {
                    if (body->n2SmInfoType->value != *entry.type_value) {
                        continue;
                    }
                    if (has_n2_sm_info_bytes) {
                        void* decoded = ngap_per_decode(entry.descriptor, n2_sm_info_bytes);
                        if (decoded == nullptr) {
                            return n2_sm_info_not_decodable(entry.transfer_name);
                        }
                        ASN_STRUCT_FREE(*entry.descriptor, decoded);
                    }
                    // Real, disclosed: SMF validates and records these, and does not act further
                    // on them. There is no per-QoS-flow rule state in this build for PDU_RES_NTY's
                    // notify/released lists to modify, no charging path consuming
                    // SECONDARY_RAT_USAGE's usage report, and no RRC-Inactive suspend state for
                    // UE_CONTEXT_SUSPEND_REQ to enter. Each is a real, separate gap, named here
                    // rather than implied by a 204 that looks like success.
                    spdlog::info("smf: {} ({}) accepted and validated for smContextRef {}",
                                 body->n2SmInfoType->value,
                                 entry.transfer_name,
                                 sm_context_ref);
                    if (body->n2SmInfoType->value == sbi_gen::N2SmInfoType::PDU_RES_MOD_FAIL) {
                        release_deps.peers->answers.arrived(sm_context_ref, {.refused = true});
                        finish_pcc_modification(
                            release_deps, sm_context_ref, {}, {}, std::nullopt, AnAnswer::Refused);
                    }
                    sbi_core::http2::Response resp;
                    resp.status = 204;
                    return resp;
                }
            }

            // The three that owe a real N2 answer. Each echoes the cause NG-RAN reported rather
            // than inventing one -- see copy_cause for the single case that cannot be echoed.
            //
            //   PATH_SWITCH_SETUP_FAIL  -> PATH_SWITCH_REQ_FAIL
            //   (PathSwitchRequestUnsuccessfulTransfer) HANDOVER_RES_ALLOC_FAIL ->
            //   HANDOVER_PREP_FAIL    (HandoverPreparationUnsuccessfulTransfer)
            //   UE_CONTEXT_RESUME_REQ   -> UE_CONTEXT_RESUME_RSP (UEContextResumeResponseTransfer)
            const bool is_ps_setup_fail =
                body->n2SmInfoType.has_value() &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::PATH_SWITCH_SETUP_FAIL;
            const bool is_ho_alloc_fail =
                body->n2SmInfoType.has_value() &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::HANDOVER_RES_ALLOC_FAIL;
            const bool is_resume_req =
                body->n2SmInfoType.has_value() &&
                body->n2SmInfoType->value == sbi_gen::N2SmInfoType::UE_CONTEXT_RESUME_REQ;
            if (is_ps_setup_fail || is_ho_alloc_fail || is_resume_req) {
                if (!has_n2_sm_info_bytes) {
                    return sbi_core::http2::problem_response(
                        400,
                        "Bad Request",
                        body->n2SmInfoType->value +
                            " requires an n2SmInfo binary part and none was sent",
                        "UNSPECIFIED_MSG_FAILURE");
                }
                std::vector<std::uint8_t> answer_bytes;
                std::string answer_type;
                if (is_resume_req) {
                    auto* req_transfer = static_cast<UEContextResumeRequestTransfer_t*>(
                        ngap_per_decode(&asn_DEF_UEContextResumeRequestTransfer, n2_sm_info_bytes));
                    if (req_transfer == nullptr) {
                        return n2_sm_info_not_decodable("UEContextResumeRequestTransfer");
                    }
                    const int failed_count =
                        req_transfer->qosFlowFailedToResumeList != nullptr
                            ? req_transfer->qosFlowFailedToResumeList->list.count
                            : 0;
                    ASN_STRUCT_FREE(asn_DEF_UEContextResumeRequestTransfer, req_transfer);
                    // Every field of UEContextResumeResponseTransfer is OPTIONAL. An empty one is
                    // spec-legal and means "all flows resumed" -- it is not a placeholder standing
                    // in for a value SMF failed to compute. SMF has no per-flow resume state to
                    // report a failure from, which is why the list is omitted rather than guessed.
                    UEContextResumeResponseTransfer_t rsp_transfer{};
                    answer_bytes =
                        ngap_per_encode(&asn_DEF_UEContextResumeResponseTransfer, &rsp_transfer);
                    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_UEContextResumeResponseTransfer,
                                                  &rsp_transfer);
                    answer_type = sbi_gen::N2SmInfoType::UE_CONTEXT_RESUME_RSP;
                    spdlog::info(
                        "smf: UE_CONTEXT_RESUME_REQ for smContextRef {} ({} flow(s) NG-RAN "
                        "could not resume) -- answering UE_CONTEXT_RESUME_RSP",
                        sm_context_ref,
                        failed_count);
                } else {
                    Cause_t reported_cause{};
                    bool cause_read = false;
                    if (is_ps_setup_fail) {
                        auto* fail =
                            static_cast<PathSwitchRequestSetupFailedTransfer_t*>(ngap_per_decode(
                                &asn_DEF_PathSwitchRequestSetupFailedTransfer, n2_sm_info_bytes));
                        if (fail == nullptr) {
                            return n2_sm_info_not_decodable("PathSwitchRequestSetupFailedTransfer");
                        }
                        cause_read =
                            fail->cause != nullptr && copy_cause(*fail->cause, reported_cause);
                        ASN_STRUCT_FREE(asn_DEF_PathSwitchRequestSetupFailedTransfer, fail);
                    } else {
                        auto* fail = static_cast<HandoverResourceAllocationUnsuccessfulTransfer_t*>(
                            ngap_per_decode(&asn_DEF_HandoverResourceAllocationUnsuccessfulTransfer,
                                            n2_sm_info_bytes));
                        if (fail == nullptr) {
                            return n2_sm_info_not_decodable(
                                "HandoverResourceAllocationUnsuccessfulTransfer");
                        }
                        cause_read =
                            fail->cause != nullptr && copy_cause(*fail->cause, reported_cause);
                        ASN_STRUCT_FREE(asn_DEF_HandoverResourceAllocationUnsuccessfulTransfer,
                                        fail);
                    }
                    if (!cause_read) {
                        return sbi_core::http2::problem_response(
                            500,
                            "Internal Server Error",
                            "NG-RAN reported an extension-coded Cause, which this build will not "
                            "echo (echoing it would require deep-copying an unbounded extension "
                            "container) and will not replace with a cause of its own",
                            "SYSTEM_FAILURE");
                    }
                    if (is_ps_setup_fail) {
                        // ADR-0882: the UE has left the gNB of this session's downlink, and the
                        // new one did not take the session.
                        if (auto ctx = *stored_ctx; deactivate_user_plane(
                                pfcp_peer, ctx, "Session Modification (not switched)")) {
                            sm_contexts.update(sm_context_ref, ctx);
                        }
                        PathSwitchRequestUnsuccessfulTransfer_t unsucc{};
                        unsucc.cause = &reported_cause;
                        answer_bytes = ngap_per_encode(
                            &asn_DEF_PathSwitchRequestUnsuccessfulTransfer, &unsucc);
                        answer_type = sbi_gen::N2SmInfoType::PATH_SWITCH_REQ_FAIL;
                    } else {
                        HandoverPreparationUnsuccessfulTransfer_t unsucc{};
                        unsucc.cause = &reported_cause;
                        answer_bytes = ngap_per_encode(
                            &asn_DEF_HandoverPreparationUnsuccessfulTransfer, &unsucc);
                        answer_type = sbi_gen::N2SmInfoType::HANDOVER_PREP_FAIL;
                    }
                    // No ASN_STRUCT_FREE_CONTENTS_ONLY on the outgoing transfer: its only field
                    // points at the stack-held, value-copied Cause above, which owns no heap memory
                    // (see copy_cause) and must not be freed.
                    spdlog::info("smf: {} for smContextRef {} -- answering {} with NG-RAN's own "
                                 "reported cause (present={})",
                                 body->n2SmInfoType->value,
                                 sm_context_ref,
                                 answer_type,
                                 static_cast<int>(reported_cause.present));
                }
                if (answer_bytes.empty()) {
                    return sbi_core::http2::problem_response(500,
                                                             "Internal Server Error",
                                                             "Failed to PER-encode a real " +
                                                                 answer_type + " transfer",
                                                             "SYSTEM_FAILURE");
                }

                sbi_gen::SmContextUpdatedData resp_data{};
                resp_data.n2SmInfoType = sbi_gen::N2SmInfoType{};
                resp_data.n2SmInfoType->value = answer_type;
                sbi_gen::RefToBinaryData n2_info_ref{};
                n2_info_ref.contentId = "n2SmInfo";
                resp_data.n2SmInfo = n2_info_ref;

                sbi_core::multipart::Part json_part;
                json_part.content_type = "application/json";
                json_part.body = json(resp_data).dump();
                sbi_core::multipart::Part bin_part;
                bin_part.content_type = "application/vnd.3gpp.ngap";
                bin_part.content_id = "n2SmInfo";
                bin_part.body.assign(answer_bytes.begin(), answer_bytes.end());
                const auto encoded = sbi_core::multipart::encode({json_part, bin_part});

                sbi_core::http2::Response resp;
                resp.status = 200;
                resp.headers.emplace("content-type", encoded.content_type_header);
                resp.body = encoded.body;
                return resp;
            }

            // The remaining ten values name transfers TS 38.413 defines as NG-RAN-bound -- ones
            // SMF PRODUCES and sends towards the RAN, not ones it can be asked to process. Stated
            // honestly: TS 29.502 does not itself tabulate a direction per N2SmInfoType value, so
            // this is a reading of TS 38.413's own definition of who builds each transfer, not a
            // quoted rule. A 400 is still strictly better than the blanket 204 that stood here
            // before, which acknowledged an impossible request as though it had been processed.
            static const std::string* const kSmfOriginatedN2SmInfos[] = {
                &sbi_gen::N2SmInfoType::PDU_RES_SETUP_REQ,
                &sbi_gen::N2SmInfoType::PDU_RES_REL_CMD,
                &sbi_gen::N2SmInfoType::PDU_RES_MOD_REQ,
                &sbi_gen::N2SmInfoType::PDU_RES_MOD_CFM,
                &sbi_gen::N2SmInfoType::PDU_RES_MOD_IND_FAIL,
                &sbi_gen::N2SmInfoType::PATH_SWITCH_REQ_ACK,
                &sbi_gen::N2SmInfoType::PATH_SWITCH_REQ_FAIL,
                &sbi_gen::N2SmInfoType::HANDOVER_CMD,
                &sbi_gen::N2SmInfoType::HANDOVER_PREP_FAIL,
                &sbi_gen::N2SmInfoType::UE_CONTEXT_RESUME_RSP,
            };
            if (body->n2SmInfoType.has_value()) {
                for (const auto* originated : kSmfOriginatedN2SmInfos) {
                    if (body->n2SmInfoType->value == *originated) {
                        return sbi_core::http2::problem_response(
                            400,
                            "Bad Request",
                            body->n2SmInfoType->value +
                                " is an SMF-originated N2 SM information type (SMF builds this "
                                "transfer and sends it towards NG-RAN); it is not something SMF "
                                "can be asked to process in an UpdateSMContext request",
                            "UNSPECIFIED_MSG_FAILURE");
                    }
                }
            }

            // Disclosed simplification: acknowledges every other N2SmInfoType/plain update (204)
            // rather than fabricating SmContextUpdatedData content (EBI allocation, other N1/N2
            // info, ...) with no real PCF/UPF backing it yet -- see file header for the full,
            // real, disclosed scope (only PATH_SWITCH_REQ above has real datapath behavior).
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0876: Nudm_SDM datachangeNotification (TS 29.503 5.2.2.5.2) for one session. Its content
    // is not used: the SMF reads the subscription again, so two changes cannot be mixed up. A
    // notification carries no access token (TS 33.501 13.4.1.0).
    server.add_route(
        "POST",
        std::string(kSubscriptionChangeCallback) + "/{smContextRef}",
        [&subscriptions](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::ModificationNotification>(req, err)
                     .has_value()) {
                return err;
            }
            subscriptions.changed(req.path_params.at("smContextRef"));
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/sm-contexts/{smContextRef}/release",
        [&release_deps, &release_counter](const sbi_core::http2::Request& req) {
            const auto sm_context_ref = req.path_params.at("smContextRef");
            // ADR-0962: the AMF repeats a release that takes longer than it waits.
            const smf::Turns::Turn turn(release_deps.turns, sm_context_ref);
            auto stored = release_deps.sm_contexts.get(sm_context_ref);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No SM context with ref " + sm_context_ref,
                                                         "CONTEXT_NOT_FOUND");
            }
            // SmContextReleaseData is optional per spec (required: false).
            bool only_here = false; // N38: another serving SMF has the session
            if (!req.body.empty()) {
                sbi_core::http2::Response err;
                auto body =
                    sbi_core::http2::parse_json_body<sbi_gen::SmContextReleaseData_Nsmf_PDUSession>(
                        req, err);
                if (!body.has_value()) {
                    return err;
                }
                only_here =
                    body->ismfReleaseOnly.value_or(false) || body->vsmfReleaseOnly.value_or(false);
            }
            if (is_passed_on(*stored) && !only_here) { // ADR-0922
                release_at_anchor(release_deps, sm_context_ref, *stored);
            }
            // TS 23.502 4.3.4.2 trigger 1c: step 2 (+2ch), then 3c (this response); steps 4-11 are
            // skipped. The SM policy is deleted here too (step 12 / TS 29.512 4.2.5) --
            // best-effort, see the file header for why it does not gate local release.
            release_user_plane_and_charging(release_deps, sm_context_ref, *stored);
            delete_sm_policy(release_deps, *stored);
            remove_sm_context(release_deps, sm_context_ref, *stored);
            release_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ---- TS29508_Nsmf_EventExposure.yaml (ADR-0201) ----

    server.add_route(
        "POST",
        std::string(kEventExposureApiRoot) + "/subscriptions",
        [&event_subs, &event_sub_create_counter, &ee_deps, &sm_contexts](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NsmfEventExposure>(req, err);
            if (!body.has_value()) {
                return err;
            }
            // ADR-0662: a UPF_EVENT subscription is relayed to the UPF of every live session it
            // targets before it is acknowledged (TS 23.502 4.15.4.5.2 step 4).
            if (const auto rejection = smf::ee::check_upf_event_subscription(json(*body))) {
                return ee_rejection(*rejection);
            }
            const auto sub_id = event_subs.create(*body);
            body->subId = sub_id;
            json j = *body;
            event_subs.update(sub_id, j);
            if (auto failure = relay_for_live_sessions(ee_deps, sm_contexts, sub_id, j)) {
                event_subs.remove(sub_id);
                return *failure;
            }
            event_sub_create_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kEventExposureApiRoot) + "/subscriptions/" + sub_id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kEventExposureApiRoot) + "/subscriptions/{subId}",
                     [&event_subs, &event_sub_get_counter](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subId");
                         auto stored = event_subs.get(sub_id);
                         if (!stored.has_value()) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such subscription",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         event_sub_get_counter->Add(1);
                         return sbi_core::http2::Response::json(200, stored->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kEventExposureApiRoot) + "/subscriptions/{subId}",
        [&event_subs, &event_sub_replace_counter, &ee_deps, &sm_contexts](
            const sbi_core::http2::Request& req) {
            const auto sub_id = req.path_params.at("subId");
            if (!event_subs.get(sub_id).has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NsmfEventExposure>(req, err);
            if (!body.has_value()) {
                return err;
            }
            body->subId = sub_id;
            json j = *body;
            // ADR-0662: the UPF subscriptions of the old subscription go; the new one is relayed
            // afresh. A refused replacement leaves the subscription without UPF subscriptions.
            if (const auto rejection = smf::ee::check_upf_event_subscription(j)) {
                return ee_rejection(*rejection);
            }
            unsubscribe_upf(ee_deps, ee_deps.upf_links.take_subscription(sub_id));
            event_subs.update(sub_id, j);
            if (auto failure = relay_for_live_sessions(ee_deps, sm_contexts, sub_id, j)) {
                return *failure;
            }
            event_sub_replace_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "DELETE",
        std::string(kEventExposureApiRoot) + "/subscriptions/{subId}",
        [&event_subs, &event_sub_delete_counter, &ee_deps](const sbi_core::http2::Request& req) {
            const auto sub_id = req.path_params.at("subId");
            if (!event_subs.get(sub_id).has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            event_subs.remove(sub_id);
            // ADR-0662: and the UPF subscriptions made for it.
            unsubscribe_upf(ee_deps, ee_deps.upf_links.take_subscription(sub_id));
            event_sub_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ---- TS29542_Nsmf_NIDD.yaml (ADR-0201) ----

    server.add_route(
        "POST",
        std::string(kNiddApiRoot) + "/pdu-sessions/{pduSessionRef}/deliver",
        [&sm_contexts, &nidd_deliver_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_multipart_json_body<sbi_gen::DeliverReqData_Nsmf_NIDD>(req,
                                                                                              err);
            if (!body.has_value()) {
                return err;
            }
            // Disclosed simplification (see file header): pduSessionRef is treated as referring
            // to this project's own smContextRef id space -- there is no separate real
            // "pdu-sessions" resource anywhere else in this build.
            const auto pdu_session_ref = req.path_params.at("pduSessionRef");
            if (!sm_contexts.get(pdu_session_ref).has_value()) {
                // TS 29.542 table 6.1.7.3-1 defines no 404 cause, so none is set (ADR-0589).
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such PDU session: " + pdu_session_ref, std::nullopt);
            }
            nidd_deliver_counter->Add(1);
            // Disclosed simplification: no real NAS/5G-SM NIDD delivery pipeline exists to
            // actually push the MT data to a UE, same class of gap as every other NAS-adjacent
            // simplification in this file.
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ---- ADR-0257: SendMoData / TransferMoData (TS29502_Nsmf_PDUSession.yaml) ----
    // The last two genuinely-absent paths in ADR-0252's whole-project audit. Deferred at SMF's
    // first turn (ADR-0032) as "peripheral to Phase 2" -- a scoping call, not a spec blocker, and
    // closed here.
    //
    // Both are the mobile-ORIGINATED mirror of Nsmf_NIDD's own mobile-terminated Deliver
    // implemented just above, and are implemented the same way for the same reasons. Both are
    // multipart/related-ONLY in the real spec (no application/json alternative exists for either),
    // and both define exactly one success response: 204, no body.
    //
    // Real, disclosed simplification, identical in class to Deliver's own and to every other
    // NAS-adjacent gap in this file: the binary `moData` part is parsed and its presence validated
    // by the multipart codec, but there is no real onward path to a DN or to NEF's own
    // Nnef_SMContext for it to be forwarded to. The operation accepts and validates; it does not
    // pretend to deliver. `moExpDataCounter`/`ueLocation` are likewise accepted and not acted on.

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/sm-contexts/{smContextRef}/send-mo-data",
        [&sm_contexts, &send_mo_data_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_multipart_json_body<sbi_gen::SendMoDataReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto sm_context_ref = req.path_params.at("smContextRef");
            if (!sm_contexts.get(sm_context_ref).has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such SM context: " + sm_context_ref, "CONTEXT_NOT_FOUND");
            }
            send_mo_data_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/pdu-sessions/{pduSessionRef}/transfer-mo-data",
        [&sm_contexts, &transfer_mo_data_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_multipart_json_body<sbi_gen::TransferMoDataReqData>(
                req, err);
            if (!body.has_value()) {
                return err;
            }
            // Same disclosed identifier simplification Nsmf_NIDD's own Deliver makes: this build
            // has no separate real `/pdu-sessions` resource, so pduSessionRef is resolved against
            // the smContextRef id space. Stated here rather than inherited silently.
            const auto pdu_session_ref = req.path_params.at("pduSessionRef");
            if (!sm_contexts.get(pdu_session_ref).has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No such PDU session: " + pdu_session_ref,
                                                         "CONTEXT_NOT_FOUND");
            }
            transfer_mo_data_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle,
                               smf_instance_id,
                               nrf_base_url,
                               profile_ipv4,
                               port,
                               config.value("served_slices", json::array()),
                               config.value("served_tais", json::array()));
    // ADR-0394 (extended): NOT detached -- this thread holds references to upf_pool/
    // pfcp_peer, both main()-local and destructed on return. While UPF association hasn't yet
    // succeeded (its own retry loop, real in this project's own test logs: "smf: no UPF
    // registered with NRF yet, retrying discovery in 2s"), this thread is still alive and would
    // touch both after they were destructed if SIGTERM arrived mid-retry and this thread were
    // left to run past main()'s own return the way it used to be -- the same bug class found and
    // fixed for AMF's NGAP thread (nfs/amf/src/ngap_task.cpp, NgapShutdownCoordinator) and
    // NSACF's own periodic-reporting thread (nfs/nsacf/src/main.cpp), reproduced there as a real
    // crash, fixed here before it was.
    std::atomic<bool> pfcp_lifecycle_stop{false};
    sbi_core::on_shutdown_signal([&pfcp_lifecycle_stop] { pfcp_lifecycle_stop.store(true); });
    std::thread pfcp_lifecycle_thread(
        run_pfcp_lifecycle,
        smf_instance_id,
        nrf_base_url,
        std::ref(upf_pool),
        std::ref(pfcp_peer),
        upf_heartbeat,
        [&](const std::string& ip) {
            vn_groups.upf_lost(ip);
            network_releases.add(ip);
        },
        std::ref(pfcp_lifecycle_stop));

    // ADR-0379: the Nsmf_EventExposure QOS_MON producer. A background thread periodically emits a
    // QOS_MON notification, per subscribed slice/session, to each subscription's notifUri -- the
    // feed the NWDAF collects for SERVICE_EXPERIENCE analytics (TS 23.288 6.4). The per-flow
    // latency is synthesized (this project has no real UPF QoS measurement) -- a disclosed lab data
    // source; the subscription matching, notification shape and delivery are real. Off (interval 0)
    // leaves Nsmf_EventExposure a subscription-only shell exactly as before.
    const int qos_mon_interval =
        nf_config::optional<int>(config, "qos_mon_interval_seconds", "SMF_QOS_MON_INTERVAL_SECONDS")
            .value_or(30);
    // ADR-0394 (extended): NOT detached when active -- this thread captures event_subs/sm_contexts
    // by reference, both main()-local, same real dangling-reference risk on shutdown as every
    // other instance of this bug class found in this same pass (see run_periodic_reporting's own
    // comment in nfs/nsacf/src/main.cpp for the original crash this was found from). Optional
    // (std::optional<std::thread>) because spawning it at all is itself conditional
    // (qos_mon_interval > 0); joined below only when it was actually started. A condition
    // variable, not a plain sleep_for + flag check, so shutdown is prompt even at this NF's own
    // configured interval (defaults to 30s -- a plain post-sleep flag check would make every
    // shutdown wait up to that long, an unacceptably slow bound for a test suite or a real
    // rolling restart alike).
    std::atomic<bool> qos_mon_stop{false};
    std::mutex qos_mon_mutex;
    std::condition_variable qos_mon_cv;
    std::optional<std::thread> qos_mon_thread;
    if (qos_mon_interval > 0) {
        sbi_core::on_shutdown_signal([&qos_mon_stop, &qos_mon_mutex, &qos_mon_cv] {
            qos_mon_stop.store(true);
            const std::lock_guard<std::mutex> lock(qos_mon_mutex);
            qos_mon_cv.notify_all();
        });
        qos_mon_thread.emplace([&event_subs,
                                &sm_contexts,
                                qos_mon_interval,
                                &qos_mon_stop,
                                &qos_mon_mutex,
                                &qos_mon_cv] {
            const sbi_core::http2::TlsConfig notif_tls{
                .cert_path = CERTS_DIR "/smf/cert.pem",
                .key_path = CERTS_DIR "/smf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            };
            sbi_core::http2::Client notif_client(notif_tls);
            std::uint64_t tick = 0;
            std::unique_lock<std::mutex> lock(qos_mon_mutex);
            while (!qos_mon_cv.wait_for(lock,
                                        std::chrono::seconds(qos_mon_interval),
                                        [&qos_mon_stop] { return qos_mon_stop.load(); })) {
                lock.unlock();
                ++tick;
                std::time_t now = std::time(nullptr);
                std::tm tm{};
                gmtime_r(&now, &tm);
                char timestamp[32];
                std::strftime(timestamp, sizeof timestamp, "%Y-%m-%dT%H:%M:%SZ", &tm);
                const auto notifs = smf::qos_mon::build_qos_mon_notifications(
                    event_subs.snapshot(), sm_contexts.snapshot(), tick, timestamp);
                for (const auto& notif : notifs) {
                    sbi_core::http2::ClientRequest req;
                    req.method = "POST";
                    req.url = notif.notif_uri;
                    req.headers.emplace(sbi_core::headers::kCallback,
                                        "Nsmf_EventExposure_myNotification");
                    req.headers.emplace("content-type", "application/json");
                    req.body = notif.body.dump();
                    if (const auto r = notif_client.send(req); !r) {
                        spdlog::debug(
                            "smf: QOS_MON notify to {} failed: {}", notif.notif_uri, r.error());
                    }
                }
                lock.lock();
            }
        });
        spdlog::info("smf: Nsmf_EventExposure QOS_MON producer on (every {}s)", qos_mon_interval);
    }

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("smf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("smf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    pfcp_lifecycle_thread.join();
    if (qos_mon_thread.has_value()) {
        qos_mon_thread->join();
    }
    // ADR-0789, TSan (train 3): the PFCP receive thread feeds both queues from the session-report
    // handler, and pfcp_peer is declared before them, so it outlived them: a report arriving while
    // a queue was destroyed enqueued into it. Now, in order:
    //  1. the DL report queue closes while PFCP still runs, so the report in flight gets its
    //     Session Modification Response; later Downlink Data Reports are refused (logged);
    //  2. the receive thread stops: no handler runs after this;
    //  3. the charging queue closes and drains every usage report received up to step 2 to the
    //     CHF, as before. A usage task whose CHF answer needs a Session Modification now waits out
    //     the PFCP retries (TS 29.244 6.4, T1 x N1) instead of getting a response.
    charging_retries.request_stop(); // it feeds the charging queue
    charging_retries.join();
    dl_report_queue.close();
    pfcp_peer.stop();
    charging_update_queue.close();
    return 0;
}
