// nfs/pcf: PCF (Policy Control Function), Npcf_AMPolicyControl + Npcf_SMPolicyControl services.
// Source: specs/5G_APIs-REL-19/TS29507_Npcf_AMPolicyControl.yaml,
// TS29512_Npcf_SMPolicyControl.yaml (commit bca84b60a37773133bcae97e5c6c0d10a93b47b6). Phase 2's
// seventh and final originally-scoped NF (PROMPT.md/CLAUDE.md order:
// NRF -> AMF -> SMF -> UDM -> UDR -> AUSF -> PCF).
//
// In scope, agreed with the user before implementation -- the two services CLAUDE.md's Phase 2
// end goal actually needs (UE registration -> AMF gets AM policy from PCF; PDU session
// establishment -> SMF gets SM policy from PCF):
// Npcf_AMPolicyControl -- CreateIndividualAMPolicyAssociation, ReadIndividualAMPolicyAssociation,
// DeleteIndividualAMPolicyAssociation, ReportObservedEventTriggersForIndividualAMPolicyAssociation.
// Npcf_SMPolicyControl -- CreateSMPolicy, GetSMPolicy, UpdateSMPolicy, DeleteSMPolicy.
//
// Deliberately deferred, not dropped: both services' callback notifications (PolicyUpdate/
// TerminationNotification pushed BY PCF TO the notificationUri AMF/SMF supplied) -- neither AMF
// nor SMF has a receiver for these yet, same shape as every other proactive/callback flow this
// build has deferred so far. Npcf_UEPolicyControl (URSP), Npcf_EventExposure,
// Npcf_BDTPolicyControl, Npcf_PDTQPolicyControl, Npcf_AMPolicyAuthorization,
// Npcf_MBSPolicyControl/Authorization -- separate PCF sub-services, not needed for the core
// registration/PDU-session flows. Also deferred: actually wiring AMF/SMF to call this PCF -- this
// turn stands up PCF's own API surface + tests standalone, same precedent as UDR's turn
// (ADR-0025) and UDM's Nudm_UEAU turn (ADR-0026) before AUSF called it -- a deliberate future turn
// touching already-committed AMF/SMF code, reviewable on its own. See ADR-0028.
//
// UPDATE (ADR-0080, gap-closure task #103): Npcf_PolicyAuthorization (specs/5G_APIs-REL-19/
// TS29514_Npcf_PolicyAuthorization.yaml) added -- the real AF/IMS-facing interface an IMS AS
// (P-CSCF/VoNR call setup) uses to request media/QoS policy authorization, flagged by
// docs/CAPABILITY_GAP_ANALYSIS.md as a real, high-impact gap both free5GC and open5GS implement.
// PostAppSessions/GetAppSession/ModAppSession/DeleteAppSession/updateEventsSubsc/
// DeleteEventsSubsc/PcscfRestoration all implemented, route-for-route. Real, disclosed
// simplification, same category as the AM/SM policy defaults above: this lab has no real
// PCC-rule/session-rule engine to actually authorize a requested media flow against, so
// CreateAppSession stores the real request and returns a schema-correct AppSessionContext with NO
// ServAuthInfo failure code set -- per the real spec, ServAuthInfo only enumerates FAILURE reasons
// (TP_NOT_KNOWN, TP_EXPIRED, ...); there is no "AUTHORIZED" value, so an absent servAuthInfo IS
// the real, correct "authorized" outcome, not a fabricated approval decision. No real trigger
// exists in this lab for PcscfRestoration's own real use case (a P-CSCF actually restoring and
// needing to terminate stale App Session Contexts), so it acknowledges (204) without any real
// per-UE inventory to search -- same disclosed shape as this file's other "no real trigger source
// yet" gaps. AF-pushed callback notifications (eventNotification/terminationRequest) are, like
// PolicyUpdate/TerminationNotification above, deferred -- no receiver exists on the AF side in
// this lab.
//
// Disclosed simplification, stated up front: real PCF policy decisions are computed from
// subscriber data UDR would hold (Npcf's own UDR client for the policy-data group), which UDR's
// turn (ADR-0025) never implemented (UDR's provisioned-data group is GET-only with nothing to
// provision anyway). So PCF's policy responses here are schema-valid, real objects built from the
// request plus a small fixed default policy (5QI 9 non-GBR, a placeholder ARP priority level not
// sourced from any TS 23.501 table, the session AMBR of the setting `default_session_ambr` when the
// request doesn't supply one, ADR-0947) -- not real subscriber-specific decisioning. Same category
// of gap as UDM's SDM stub.
//
// UPDATE (ADR-0072, gap-closure: real N28 end-to-end): CreateSMPolicy now does one real piece of
// subscriber-specific decisioning -- fetches the subscriber's real SmPolicyData from UDR
// (TS29519_Policy_Data.yaml), and if `subscSpendingLimits` is real+true for the request's own
// S-NSSAI+DNN, opens a real Nchf_SpendingLimitControl subscription with CHF (real "CHF hosts, PCF
// subscribes" architecture, TS29594) and tracks it so DeleteSMPolicy can unsubscribe and so a real
// statusNotification callback (`/sm-policies/{smPolicyId}/spending-limit-notify`, this project's
// own chosen notifUri path) can receive later CHF-pushed updates. Real, disclosed non-scope: the
// pushed spending-limit status does NOT yet drive any automated PCC/session-rule change -- 3GPP
// itself leaves that mapping operator-defined (PolicyCounterInfo.currentStatus is explicitly a
// free-form, unspecified string per the real spec text), so inventing that business logic here
// would mean fabricating a rule no spec or user decision actually named.
//
// UPDATE (ADR-0204, gap-closure task #163, first PCF slice): Npcf_UEPolicyControl (TS29525,
// CreateIndividualUEPolicyAssociation/ReadIndividualUEPolicyAssociation/
// DeleteIndividualUEPolicyAssociation/ReportObservedEventTriggersForIndividualUEPolicyAssociation)
// and Npcf_EventExposure (TS29523, PostPcEventExposureSubsc/GetPcEventExposureSubsc/
// PutPcEventExposureSubsc/DeletePcEventExposureSubsc) added -- both real Tier-A gaps found by
// ADR-0193's audit, previously named as deferred above and never wired. Disclosed: no real URSP
// (UE Route Selection Policy) or ANDSP generation logic exists in this build, so
// ReportObservedEventTriggersForIndividualUEPolicyAssociation's real, structurally-valid
// PolicyUpdate response always has an absent `uePolicy` -- same "acknowledge the real report, no
// real policy content to hand back" class of gap as Nudm_NIDDAU/Nudm_SSAU (ADR-0202). No real
// event notification delivery pipeline exists for Npcf_EventExposure either, same disclosed
// non-scope as every other Nnf_EventExposure service in this project (Namf/Nsmf/Nupf). Real name
// collisions found and fixed wiring Npcf_UEPolicyControl in: `PolicyAssociationRequest`,
// `PolicyAssociation`, `PolicyAssociationUpdateRequest`, `PolicyUpdate`, `RequestTrigger` (all
// independently declared by the already-wired TS29507_Npcf_AMPolicyControl.yaml too) --
// disambiguated by the codegen to `*_Npcf_AMPolicyControl`/`*_Npcf_UEPolicyControl`; every
// pre-existing bare-name reference to the AM-Policy-Control variant (this file's own AM Policy
// Association routes above, plus `nfs/amf/src/ngap_task.cpp`'s real PCF client call and
// `tests/integration/test_pcf_policy_control.cpp`) updated to the disambiguated name -- a real,
// necessary fix required by this pilot-set change, not a functional change to AM Policy Control's
// own behavior. `TerminationNotification` also collides three ways
// (AM/SM/UE Policy Control) but was never referenced bare anywhere in this codebase, so nothing to
// fix there.
//
// UPDATE (ADR-0205, gap-closure task #163, second PCF slice): Npcf_AMPolicyAuthorization
// (TS29534, 6 ops: PostAppAmContexts/GetAppAmContext/ModAppAmContext/DeleteAppAmContext/
// updateAmEventsSubsc/DeleteAmEventsSubsc), Npcf_MBSPolicyAuthorization (TS29537, 4 ops:
// CreateMBSAppSessionCtxt/GetMBSAppSessionCtxt/ModifyMBSAppSessionCtxt/DeleteMBSAppSessionCtxt),
// and Npcf_MBSPolicyControl (TS29537, 4 ops: CreateMBSPolicy/GetIndMBSPolicy/DeleteIndMBSPolicy/
// UpdateIndMBSPolicy) added -- 3 of the remaining 5 real Tier-A gaps (2 remain:
// Npcf_PDTQPolicyControl, Npcf_BDTPolicyControl). AppAmContextRespData and AmEventsSubscRespData
// are real anyOf-of-two-full-objects shapes tools/sbi-codegen falls back to an opaque
// nlohmann::json typedef for (see TS26510_CommonData_grp.hpp's own "OPAQUE FALLBACK" comment) --
// routes return the real stored representation directly rather than fabricating a merged shape.
// Real name collision found and fixed wiring Npcf_MBSPolicyAuthorization: MbsExtProblemDetails is
// independently declared by the already-wired TS29521_Nbsf_Management.yaml too (an unrelated real
// BSF schema of the same name) -- disambiguated by the codegen; BSF's own pre-existing bare-name
// reference (nfs/bsf/src/main.cpp) updated, a real necessary fix with no functional change to
// BSF's own behavior. Disclosed: no real MBS PCC-rule/QoS decision engine exists in this build, so
// UpdateIndMBSPolicy's accepted mbsPcrts/mbsErrorReport are structurally validated but never
// applied to any real mbsPolicies decision data, same class of gap as this file's own pre-existing
// SM/AM policy fixed-default disclosure above.
//
// UPDATE (ADR-0206, gap-closure task #163, third and final PCF slice): Npcf_PDTQPolicyControl
// (TS29543, 4 ops: CreatePDTQPolicy/GetIndPDTQPolicy/ModifyIndPDTQPolicy/DeleteIndPDTQPolicy) and
// Npcf_BDTPolicyControl (TS29554, 4 ops: CreateBDTPolicy/GetBDTPolicy/UpdateBDTPolicy/
// DeleteBDTPolicy) added -- the final 2 of PCF's own 7 real Tier-A gaps, closing task #163
// entirely. No new name collisions found wiring either file. What is offered, chosen and booked:
// background_data.hpp (ADR-1015). Without windows in the configuration nothing is offered.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/charging_facts.hpp"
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
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>

#include "TS26510_CommonData_grp.hpp"
#include "TS29537_Npcf_MBSPolicyAuthorization.hpp"
#include "TS29537_Npcf_MBSPolicyControl.hpp"
#include "access_policies.hpp"
#include "access_time.hpp"
#include "analytics.hpp"
#include "background_data.hpp"
#include "bsf_bindings.hpp"
#include "dnn_policy.hpp"
#include "influence.hpp"
#include "influence_service.hpp"
#include "mbs_policies.hpp"
#include "media_policy.hpp"
#include "serving_amf.hpp"
#include "stores.hpp"
#include "ue_policy_delivery.hpp"
#include "ue_policy_roaming.hpp"
#include "v2x.hpp"

// docs/DECISIONS.md ADR-0077 -- no hardcoded deployment literal in source.
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/pcf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/pcf/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "PCF";
constexpr const char* kAmApiRoot = "/npcf-am-policy-control/v1";
constexpr const char* kSmApiRoot = "/npcf-smpolicycontrol/v1";
// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #103, ADR-0080).
// ADR-0883: the notificationUri this PCF gives the UDR; its own choice (TS 29.519 6.3.3.2).
constexpr const char* kInfluenceNotifyPath = "/pcf-notify/influence-data";
constexpr const char* kAnalyticsNotifyPath = "/pcf-notify/analytics";
constexpr const char* kPolicyAuthApiRoot = "/npcf-policyauthorization/v1";
// Gap-closure (ADR-0204, task #163). Real api roots confirmed from each YAML's own `servers:`
// block.
constexpr const char* kUePolicyApiRoot = "/npcf-ue-policy-control/v1";
constexpr const char* kEventExposureApiRoot = "/npcf-eventexposure/v1";
// ADR-0205 (gap-closure task #163, second PCF slice). Real api roots confirmed from each YAML's
// own `servers:` block.
constexpr const char* kAmPolicyAuthApiRoot = "/npcf-am-policyauthorization/v1";
constexpr const char* kMbsPolicyAuthApiRoot = "/npcf-mbspolicyauth/v1";
constexpr const char* kMbsPolicyControlApiRoot = "/npcf-mbspolicycontrol/v1";
// ADR-0206 (gap-closure task #163, third and final PCF slice). Real api roots confirmed from
// each YAML's own `servers:` block.
constexpr const char* kPdtqPolicyControlApiRoot = "/npcf-pdtq-policy-control/v1";
constexpr const char* kBdtPolicyControlApiRoot = "/npcf-bdtpolicycontrol/v1";

// ADR-0072 (gap-closure: real N28 end-to-end). PCF's real UDR client (fetches SmPolicyData,
// TS29519_Policy_Data.yaml) and CHF client (Nchf_SpendingLimitControl, TS29594) -- same
// separate-http2::Client-per-target-NF pattern nfs/udm/src/main.cpp's own udr_client already
// established.
constexpr const char* kUdrApiRoot = "/nudr-dr/v2";
constexpr const char* kChfSpendingLimitApiRoot = "/nchf-spendinglimitcontrol/v1";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Builds a default AuthorizedDefaultQos: 5QI 9 (non-GBR, per TS 23.501's 5QI table -- the one
// piece of this sourced from a real spec table) with a fixed ARP. The ARP priorityLevel (8) is an
// arbitrary placeholder, NOT sourced from any TS 23.501 table -- disclosed here, not just in the
// file header, since it's the one field in this default with no spec backing at all.
sbi_gen::AuthorizedDefaultQos default_authorized_qos() {
    sbi_gen::AuthorizedDefaultQos qos{};
    qos.n5qi = 9;
    sbi_gen::Arp arp{};
    arp.priorityLevel = 8;
    arp.preemptCap.value = sbi_gen::PreemptionCapability::NOT_PREEMPT;
    arp.preemptVuln.value = sbi_gen::PreemptionVulnerability::NOT_PREEMPTABLE;
    qos.arp = arp;
    return qos;
}

sbi_gen::Ambr default_ue_ambr() {
    sbi_gen::Ambr ambr{};
    ambr.uplink = "1 Gbps";
    ambr.downlink = "1 Gbps";
    return ambr;
}

// Builds the SmPolicyDecision this PCF returns for both CreateSMPolicy and UpdateSMPolicy: one
// default SessionRule, using the request's own subsSessAmbr/subsDefQos when supplied so the
// decision at least reflects what the request actually said, falling back to the fixed defaults
// above otherwise. See file header for the disclosed simplification this represents.
sbi_gen::SmPolicyDecision build_default_decision(const sbi_gen::SmPolicyContextData& context,
                                                 const sbi_gen::Ambr& session_ambr) {
    sbi_gen::SessionRule rule{};
    rule.sessRuleId = "default";
    rule.authSessAmbr = context.subsSessAmbr.value_or(session_ambr);
    if (context.subsDefQos.has_value()) {
        sbi_gen::AuthorizedDefaultQos qos{};
        qos.n5qi = context.subsDefQos->n5qi;
        qos.arp = context.subsDefQos->arp;
        rule.authDefQos = qos;
    } else {
        rule.authDefQos = default_authorized_qos();
    }

    sbi_gen::SmPolicyDecision decision{};
    // sessRules is an opaque map (TS29512's additionalProperties-keyed-by-sessRuleId shape isn't
    // representable as a typed map by tools/sbi-codegen -- see nfs/pcf/src/stores.hpp), built by
    // hand as {sessRuleId: SessionRule}.
    decision.sessRules = json{{rule.sessRuleId, json(rule)}};
    decision.online = context.online;
    decision.offline = context.offline;
    decision.suppFeat = context.suppFeat.value_or("");
    return decision;
}

// ADR-0072 (gap-closure: real N28 end-to-end). Real 3GPP text only says "the key of the map is
// the S-NSSAI" for smPolicySnssaiData -- no wire encoding is spec-mandated (checked, not assumed).
// This project's own disclosed, deliberate choice: decimal sst + "-" + sd, used consistently by
// every writer/reader of this key in this project (this file, and the seed data the new N28
// integration test provisions via UDR's real PATCH). Not a claim of interop with any other real
// implementation's own choice, since none is spec-mandated to match against.
std::string snssai_map_key(const sbi_gen::Snssai& snssai) {
    return std::to_string(snssai.sst) + "-" + snssai.sd.value_or("");
}

// Real GET to UDR's `/policy-data/ues/{ueId}/sm-data` (TS29519_Policy_Data.yaml), navigating the
// real nested SmPolicyData -> SmPolicySnssaiData -> SmPolicyDnnData shape down to the one DNN this
// SM Policy request is actually for. Returns std::nullopt on any real failure (UDR unreachable,
// 404, malformed body, or the specific snssai/dnn combination genuinely not provisioned) -- the
// caller treats that as "no spending-limit enforcement for this session", not an error, matching
// this project's own established fail-open convention for this kind of best-effort policy lookup.
std::optional<json> fetch_sm_policy_dnn_data(sbi_core::http2::Client& udr_client,
                                             sbi_core::OAuth2Client& udr_oauth,
                                             const std::string& udr_base,
                                             const std::string& supi,
                                             const sbi_gen::Snssai& snssai,
                                             const std::string& dnn) {
    auto token = udr_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("pcf: OAuth2 token fetch failed for UDR SmPolicyData lookup: {}",
                     token.error());
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    // ADR-0641 (ADR-0570 class, PCF part): the SUPI comes from the SmPolicyContextData body, so it
    // is encoded as one path segment; a "/", "?", "#" or "%" in it must not reach another UE's
    // resource.
    req.url = udr_base + kUdrApiRoot + "/policy-data/ues/" +
              sbi_core::uri::encode_path_segment(supi) + "/sm-data";
    req.headers.emplace("authorization", "Bearer " + *token);
    auto resp = udr_client.send(req);
    if (!resp.has_value() || resp->status != 200) {
        return std::nullopt;
    }
    json doc;
    try {
        doc = json::parse(resp->body);
    } catch (const json::parse_error&) {
        return std::nullopt;
    }
    const auto snssai_key = snssai_map_key(snssai);
    auto snssai_it = doc.find("smPolicySnssaiData");
    if (snssai_it == doc.end() || !snssai_it->contains(snssai_key)) {
        return std::nullopt;
    }
    const auto& snssai_data = (*snssai_it)[snssai_key];
    auto dnn_it = snssai_data.find("smPolicyDnnData");
    if (dnn_it == snssai_data.end() || !dnn_it->contains(dnn)) {
        return std::nullopt;
    }
    return std::make_optional((*dnn_it)[dnn]);
}

// Real POST to CHF's `/nchf-spendinglimitcontrol/v1/subscriptions`
// (TS29594_Nchf_SpendingLimitControl.yaml). Returns the real subscriptionId (parsed from the real
// Location header CHF's own handler sets, matching that handler's own real, confirmed shape) plus
// the real SpendingLimitStatus body. std::nullopt on any failure -- caller treats that as
// "spending-limit tracking unavailable this call", not a reason to fail the whole SM Policy request
// (CHF being unreachable shouldn't block a PDU session from getting service, same fail-open
// reasoning as the UDR lookup above).
std::optional<std::pair<std::string, json>>
subscribe_spending_limit(sbi_core::http2::Client& chf_client,
                         sbi_core::OAuth2Client& chf_oauth,
                         const std::string& chf_base,
                         const std::string& supi,
                         const std::vector<std::string>& policy_counter_ids,
                         const std::string& notif_uri) {
    auto token = chf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("pcf: OAuth2 token fetch failed for CHF spending-limit subscribe: {}",
                     token.error());
        return std::nullopt;
    }
    sbi_gen::SpendingLimitContext ctx{};
    ctx.supi = supi;
    ctx.policyCounterIds = policy_counter_ids;
    ctx.notifUri = notif_uri;
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = chf_base + kChfSpendingLimitApiRoot + "/subscriptions";
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace("authorization", "Bearer " + *token);
    json j = ctx;
    req.body = j.dump();
    auto resp = chf_client.send(req);
    if (!resp.has_value() || resp->status != 201) {
        spdlog::warn("pcf: CHF spending-limit subscribe failed (status {})",
                     resp.has_value() ? resp->status : -1);
        return std::nullopt;
    }
    const auto location_it = resp->headers.find("location");
    if (location_it == resp->headers.end()) {
        return std::nullopt;
    }
    const auto& location = location_it->second;
    const auto slash = location.find_last_of('/');
    const std::string subscription_id =
        slash == std::string::npos ? location : location.substr(slash + 1);
    json status_body;
    try {
        status_body = json::parse(resp->body);
    } catch (const json::parse_error&) {
        status_body = json::object();
    }
    return std::make_optional(std::make_pair(subscription_id, status_body));
}

// Real DELETE to CHF's `/nchf-spendinglimitcontrol/v1/subscriptions/{subscriptionId}`. Best-effort
// -- a failure here leaves a real, disclosed CHF-side subscription orphaned until its own real
// `expiry` lapses (no cleanup sweep exists in this build); logged, not retried.
void unsubscribe_spending_limit(sbi_core::http2::Client& chf_client,
                                sbi_core::OAuth2Client& chf_oauth,
                                const std::string& chf_base,
                                const std::string& subscription_id) {
    auto token = chf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("pcf: OAuth2 token fetch failed for CHF spending-limit unsubscribe: {}",
                     token.error());
        return;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = chf_base + kChfSpendingLimitApiRoot + "/subscriptions/" + subscription_id;
    req.headers.emplace("authorization", "Bearer " + *token);
    auto resp = chf_client.send(req);
    if (!resp.has_value() || resp->status != 204) {
        spdlog::warn("pcf: CHF spending-limit unsubscribe failed for {} (status {})",
                     subscription_id,
                     resp.has_value() ? resp->status : -1);
    }
}

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/udr/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019). The thread is a
// std::jthread that main() stops and joins before it returns, as the UDR's (ADR-0757): detached, it
// could still be inside OpenSSL while the exit handlers freed OpenSSL's locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& pcf_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       std::uint16_t port,
                       const std::string& inter_plmn_fqdn,
                       bool v2x) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", pcf_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", pcf_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    // Every service with routes here (the NRF grants a token only for a service in the list), with
    // info.version of its YAML: an SCP finds this NF by it (ADR-0883).
    for (const auto& [name, version, full] :
         {std::array{"npcf-am-policy-control", "v1", "1.4.1"},
          std::array{"npcf-smpolicycontrol", "v1", "1.4.1"},
          std::array{"npcf-policyauthorization", "v1", "1.4.1"},
          std::array{"npcf-ue-policy-control", "v1", "1.4.1"},
          std::array{"npcf-eventexposure", "v1", "1.4.1"},
          std::array{"npcf-am-policyauthorization", "v1", "1.2.0"},
          std::array{"npcf-mbspolicyauth", "v1", "1.2.0"},
          std::array{"npcf-mbspolicycontrol", "v1", "1.2.0"},
          std::array{"npcf-pdtq-policy-control", "v1", "1.1.0"},
          std::array{"npcf-bdtpolicycontrol", "v1", "1.4.0"}}) {
        profile["nfServices"].push_back(
            sbi_core::nrf::service_entry(name, version, full, profile_ipv4, port));
    }

    if (!inter_plmn_fqdn.empty()) {
        profile["interPlmnFqdn"] = inter_plmn_fqdn;
    }
    if (v2x) { // ADR-0977: the policies are those of the UDR, for either radio
        profile["pcfInfo"] = {{"v2xSupportInd", true},
                              {"v2xCapability", {{"lteV2x", true}, {"nrV2x", true}}},
                              {"a2xSupportInd", true},
                              {"a2xCapability", {{"lteA2x", true}, {"nrA2x", true}}}};
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + pcf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();

        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("pcf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("pcf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = pcf_instance_id,
                                   .profile = profile,
                                   .log_name = "pcf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// ADR-0833: the operator's `policy_counter_actions` entries that match a SpendingLimitStatus, as
// the SmPolicyDecision fragments to apply.
std::vector<json> matching_policy_actions(const json& policy_counter_actions, const json& status) {
    std::vector<json> matches;
    const auto infos = status.find("statusInfos");
    if (!policy_counter_actions.is_array() || infos == status.end() || !infos->is_object()) {
        return matches;
    }
    for (const auto& [counter_id, info] : infos->items()) {
        for (const auto& action : policy_counter_actions) {
            if (info.contains("currentStatus") && action.contains("smPolicyDecision") &&
                action.value("policyCounterId", "") == counter_id &&
                action.value("currentStatus", "") == info.value("currentStatus", "")) {
                matches.push_back(action.at("smPolicyDecision"));
            }
        }
    }
    return matches;
}

// ADR-0833: a status that already applies when the session starts becomes part of its first
// decision. A session rule of the action changes the decision's own rule (the SMF enforces one
// session rule, and the default QoS stays in it); everything else is merged as it is.
void apply_policy_action(json& decision, json action) {
    if (const auto rules = action.find("sessRules");
        rules != action.end() && rules->is_object() && !rules->empty() &&
        decision.contains("sessRules") && !decision["sessRules"].empty()) {
        auto change = rules->begin().value();
        change.erase("sessRuleId");
        decision["sessRules"].begin().value().merge_patch(change);
        action.erase("sessRules");
    }
    decision.merge_patch(action);
}

// ADR-0286: push a policy change to the SMF that owns this SM policy association.
//
// The action table is operator data (config/pcf.json's `policy_counter_actions`), not code, for
// the reason this file's header already gives: TS 29.594 leaves `currentStatus` a free-form string
// and never enumerates it, so any status->policy rule written in C++ here would be invented. An
// operator (later, a GUI editing the same JSON) owns the mapping; PCF owns the mechanics.
//
// Silent no-op when nothing matches -- a status change with no configured action is a normal
// operational state, not an error.
void notify_smf_of_policy_change(sbi_core::http2::Client& client,
                                 pcf::SmPolicyStore& sm_policies,
                                 const nlohmann::json& policy_counter_actions,
                                 const std::string& sm_policy_id,
                                 const nlohmann::json& status,
                                 opentelemetry::metrics::Counter<std::uint64_t>* push_counter) {
    if (!policy_counter_actions.is_array() || policy_counter_actions.empty()) {
        return;
    }
    // The SmPolicyContextData SMF sent at creation carries the notificationUri SMF is listening on.
    const auto policy = sm_policies.get(sm_policy_id);
    if (!policy.has_value() || !policy->contains("context") ||
        !policy->at("context").contains("notificationUri")) {
        spdlog::warn("pcf: SM policy {} has no notificationUri -- its SMF cannot be told about a "
                     "spending-limit status change",
                     sm_policy_id);
        return;
    }
    const auto notification_uri = policy->at("context").at("notificationUri").get<std::string>();

    // TS 29.594's SpendingLimitStatus carries statusInfos as a map keyed by policyCounterId.
    if (!status.contains("statusInfos") || !status.at("statusInfos").is_object()) {
        return;
    }

    for (const auto& [counter_id, info] : status.at("statusInfos").items()) {
        if (!info.contains("currentStatus")) {
            continue;
        }
        const auto current = info.at("currentStatus").get<std::string>();
        for (const auto& action : policy_counter_actions) {
            if (!action.contains("policyCounterId") || !action.contains("currentStatus") ||
                !action.contains("smPolicyDecision")) {
                continue;
            }
            if (action.at("policyCounterId").get<std::string>() != counter_id ||
                action.at("currentStatus").get<std::string>() != current) {
                continue;
            }

            sbi_gen::SmPolicyNotification notification{};
            notification.resourceUri = "/npcf-smpolicycontrol/v1/sm-policies/" + sm_policy_id;
            try {
                notification.smPolicyDecision =
                    action.at("smPolicyDecision").get<sbi_gen::SmPolicyDecision>();
            } catch (const nlohmann::json::exception& e) {
                spdlog::error("pcf: policy_counter_actions entry for counter {} status {} is not a "
                              "valid SmPolicyDecision: {}",
                              counter_id,
                              current,
                              e.what());
                continue;
            }

            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            // TS 29.512 4.2.3.2 / SmPolicyUpdateNotification callback: "{notificationUri}/update"
            // (REVIEW-5ae0ef1 SPEC-05, ADR-0521).
            req.url = notification_uri + "/update";
            req.headers.emplace(sbi_core::headers::kCallback,
                                "Npcf_SMPolicyControl_SmPolicyUpdateNotification");
            req.headers.emplace("content-type", "application/json");
            req.body = nlohmann::json(notification).dump();
            auto resp = client.send(req);
            if (!resp.has_value() || (resp->status != 204 && resp->status != 200)) {
                spdlog::warn("pcf: pushing the policy change for counter {} ({}) to {} failed",
                             counter_id,
                             current,
                             notification_uri);
                continue;
            }
            if (push_counter != nullptr) {
                push_counter->Add(1);
            }
            spdlog::info("pcf: policy counter {} is now {} -- pushed the operator-configured "
                         "SmPolicyDecision to {}",
                         counter_id,
                         current,
                         notification_uri);
        }
    }
}

// ADR-0745 phase 2, TS 23.502 4.16.5.2: PCF-initiated SM Policy Association Modification -- the
// SmPolicyNotification carrying `decision` to the SMF's "{notificationUri}/update" (TS 29.512
// 4.2.4.2). True when the SMF answered 204 or 200.
bool push_sm_policy_update(sbi_core::http2::Client& client,
                           pcf::SmPolicyStore& sm_policies,
                           const std::string& sm_policy_id,
                           const nlohmann::json& decision) {
    const auto policy = sm_policies.get(sm_policy_id);
    if (!policy.has_value() || !policy->contains("context") ||
        !policy->at("context").contains("notificationUri")) {
        spdlog::warn("pcf: SM policy {} has no notificationUri -- the AF session's PCC rules "
                     "cannot reach its SMF",
                     sm_policy_id);
        return false;
    }
    sbi_gen::SmPolicyNotification notification{};
    notification.resourceUri = "/npcf-smpolicycontrol/v1/sm-policies/" + sm_policy_id;
    try {
        notification.smPolicyDecision = decision.get<sbi_gen::SmPolicyDecision>();
    } catch (const nlohmann::json::exception& e) {
        spdlog::error("pcf: the AF session's PCC rules are not a valid SmPolicyDecision: {}",
                      e.what());
        return false;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = policy->at("context").at("notificationUri").get<std::string>() + "/update";
    req.headers.emplace(sbi_core::headers::kCallback,
                        "Npcf_SMPolicyControl_SmPolicyUpdateNotification");
    req.headers.emplace("content-type", "application/json");
    req.body = nlohmann::json(notification).dump();
    const auto resp = client.send(req);
    return resp.has_value() && (resp->status == 204 || resp->status == 200);
}

// ADR-0745 phase 2, ADR-0837: gives the AF session the PCC rules of its media components as they
// are in `asc_req_data`, and takes away the ones it no longer has (TS 23.502 4.16.5.2). Best-effort
// for the AF: its request itself was authorized and bound, so a failure is logged, not a 5xx.
void apply_media_rules(sbi_core::http2::Client& client,
                       pcf::SmPolicyStore& sm_policies,
                       pcf::AppSessionBindings& app_bindings,
                       const pcf::media_policy::Templates& templates,
                       const std::string& app_session_id,
                       const nlohmann::json& asc_req_data,
                       const pcf::influence::Policy* routing = nullptr) {
    auto wanted = pcf::media_policy::decision_for(templates, app_session_id, asc_req_data, routing);
    if (!wanted.has_value()) {
        spdlog::warn("pcf: AF session {}: {}", app_session_id, wanted.error());
        return;
    }
    const auto sm_policy_id = app_bindings.sm_policy_of(app_session_id);
    if (!sm_policy_id.has_value()) {
        return; // its PDU session is gone, and the rules with it
    }
    const auto policy = sm_policies.get(*sm_policy_id);
    const auto update = app_bindings.change_rules(
        app_session_id,
        std::move(*wanted),
        policy.has_value() ? policy->value("policy", nlohmann::json::object())
                           : nlohmann::json::object());
    if (!update.has_value()) {
        return;
    }
    std::size_t removed = 0;
    const auto rules = update->decision.value("pccRules", nlohmann::json::object());
    for (const auto& rule : rules) {
        removed += rule.is_null() ? 1 : 0;
    }
    if (push_sm_policy_update(client, sm_policies, update->sm_policy_id, update->decision)) {
        spdlog::info("pcf: AF session {} -- {} PCC rule(s) set and {} removed at the SMF of SM "
                     "policy {}",
                     app_session_id,
                     rules.size() - removed,
                     removed,
                     update->sm_policy_id);
    } else {
        spdlog::warn("pcf: AF session {} -- the SMF of SM policy {} did not take its PCC rules",
                     app_session_id,
                     update->sm_policy_id);
    }
}

struct PolicyTables {
    pcf::dnn_policy::DnnDecisions dnn_decisions;
    sbi_gen::Ambr session_ambr; // ADR-0947
    pcf::media_policy::Templates media_templates;
    nlohmann::json policy_counter_actions = nlohmann::json::array(); // ADR-0286
};

// Throws std::runtime_error for a bad entry, rather than ignoring it.
PolicyTables read_policy_tables(const nlohmann::json& settings) {
    const auto good = [](auto read) {
        if (!read) {
            throw std::runtime_error(read.error());
        }
        return *std::move(read);
    };
    PolicyTables out{.dnn_decisions = good(pcf::dnn_policy::parse(settings)),
                     .session_ambr = good(pcf::dnn_policy::default_session_ambr(settings)),
                     .media_templates = good(pcf::media_policy::parse(settings)),
                     .policy_counter_actions =
                         settings.value("policy_counter_actions", nlohmann::json::array())};
    spdlog::info("pcf: PCC rules for {} DNN(s), templates for {} kind(s) of media, {} "
                 "policy-counter action(s)",
                 out.dnn_decisions.size(),
                 out.media_templates.size(),
                 out.policy_counter_actions.size());
    return out;
}

// What the service of a session needs: from the MB-SMF, else as authorized before (TS 23.247
// 7.1.1.3, step 22).
json mbs_service_of(const json& context, pcf::MbsAppSessionStore& authorized) {
    if (context.contains("mbsServInfo")) {
        return context;
    }
    return authorized.of_session(context.at("mbsSessionId"), context.value("areaSessPolId", json()))
        .value_or(json::object());
}

} // namespace

int main() {
    const auto config = nf_config::load("pcf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base_url =
        nf_config::require<std::string>(config, "nrf_base_url", "PCF_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "pcf",
        nf_config::require<std::string>(config, "advertised_ipv4", "PCF_ADVERTISED_IPV4"),
        nrf_base_url);
    const auto udr_base_url =
        nf_config::require<std::string>(config, "udr_base_url", "PCF_UDR_BASE_URL");
    const auto chf_base_url =
        nf_config::require<std::string>(config, "chf_base_url", "PCF_CHF_BASE_URL");
    const auto self_base_url =
        nf_config::require<std::string>(config, "self_base_url", "PCF_SELF_BASE_URL");
    // ADR-0498: the BSF the PCF registers PDU session bindings at (Nbsf_Management_Register, TS
    // 29.513 / TS 29.521); absent = no binding registration.
    const std::string bsf_base_url = config.value("bsf_base_url", std::string{});
    // ADR-0551: V2X/A2X UE policy provisioning (P1, P2, P5). The UDM answers the v2x-data /
    // a2x-data eligibility queries (Nudm_SDM, TS 29.503); the AMF carries the N2 PC5 policy to the
    // NG-RAN (Namf_Communication_N1N2MessageTransfer, TS 29.525 4.2.2.3). Either absent = no V2X
    // provisioning (logged once below).
    const std::string amf_base_url = config.value("amf_base_url", std::string{});
    const std::string udm_base_url = config.value("udm_base_url", std::string{});
    auto pc5_config = pcf::v2x::parse_pc5_config(config);
    // ADR-0745: PCC rules per DNN (e.g. the voice media rule of an IMS PDU session). A bad entry
    // stops the PCF here rather than being ignored at the first Create.
    // ADR-1029: the tables are taken while the PCF runs, for the sessions that come or change
    // after.
    std::atomic<std::shared_ptr<const PolicyTables>> policy_tables;
    const auto take_policy_tables = [&policy_tables](const nlohmann::json& settings) {
        policy_tables.store(std::make_shared<const PolicyTables>(read_policy_tables(settings)));
    };
    try {
        take_policy_tables(config);
    } catch (const std::exception& e) {
        spdlog::critical("pcf: {}", e.what());
        return 1;
    }
    const auto live_policy_tables = nf_config::on_change({"dnn_policy_decisions",
                                                          "default_session_ambr",
                                                          "media_component_policies",
                                                          "policy_counter_actions"},
                                                         take_policy_tables);
    // ADR-1095: the qualities of multicast and broadcast sessions.
    std::optional<pcf::MbsDecisions> mbs_decisions;
    try {
        mbs_decisions.emplace(config);
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("pcf: ") + e.what());
    }
    const auto live_mbs_decisions = nf_config::on_change(
        {"mbs_qualities", "mbs_session_max_mbit_per_s"},
        [&mbs_decisions](const nlohmann::json& settings) { mbs_decisions->take(settings); });
    // ADR-0883: which DNNs an AF may steer traffic of, and where to.
    auto influence_policies = pcf::influence::parse(config);
    if (!influence_policies) {
        spdlog::critical("pcf: {}", influence_policies.error());
        return 1;
    }
    const int influence_resync_seconds = config.value("traffic_influence_resync_seconds", 300);
    if (influence_resync_seconds < 1) {
        nf_config::fatal("pcf: traffic_influence_resync_seconds must be at least 1");
    }
    // ADR-0885: what follows from the NWDAF's analytics.
    auto analytics_actions = pcf::analytics::parse(config);
    if (!analytics_actions) {
        spdlog::critical("pcf: {}", analytics_actions.error());
        return 1;
    }
    const auto nwdaf_base_url =
        nf_config::optional<std::string>(config, "nwdaf_base_url", "PCF_NWDAF_BASE_URL")
            .value_or("");
    const int analytics_resync_seconds = config.value("analytics_resync_seconds", 60);
    if (analytics_resync_seconds < 1) {
        nf_config::fatal("pcf: analytics_resync_seconds must be at least 1");
    }
    // ADR-0555 (P4): the PLMN the V2XP / A2XP section is sent for when the association request
    // carries no servingPlmn (TS 29.525: optional). Absent and no servingPlmn = no N1 delivery.
    std::optional<pcf::updp::Plmn> ue_policy_plmn;
    if (const auto it = config.find("ue_policy_plmn"); it != config.end() && it->is_object()) {
        ue_policy_plmn =
            pcf::updp::Plmn{it->value("mcc", std::string{}), it->value("mnc", std::string{})};
    }

    sbi_core::init_logging("pcf");
    sbi_core::init_tracing("pcf");
    sbi_core::init_metrics(metrics_bind_address);

    const std::string pcf_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("pcf: starting, nfInstanceId={}", pcf_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // ADR-1111: what this function knows is there after a restart.
    nf_config::NfState state(
        nf_config::state_valkey(config, "PCF", "pcf"),
        nf_config::optional<std::string>(config, "state_name", "PCF_STATE_NAME").value_or("pcf"));
    pcf::AmPolicyStore am_policies{state.map("am-policies"), state.first_id()};
    pcf::SmPolicyStore sm_policies{state.map("sm-policies"), state.first_id()};

    // ADR-0286: the operator-owned status->policy mapping, and PCF's own client for pushing it.
    sbi_core::http2::TlsConfig sm_notify_tls{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client sm_policy_notify_client(std::move(sm_notify_tls));
    // N43 (ADR-0917).
    pcf::AccessPolicySettings access_settings;
    try {
        access_settings = pcf::parse_access_policies(config);
    } catch (const std::exception& e) {
        nf_config::fatal("pcf: " + std::string(e.what()));
    }
    pcf::AccessPolicies access_policies(std::move(access_settings),
                                        self_base_url + std::string(pcf::updp::kNotifyRoot) +
                                            "/am-policies",
                                        state.map("access-policies"));
    pcf::Notifier notifier([&sm_policy_notify_client](const sbi_core::http2::ClientRequest& req) {
        const auto resp = sm_policy_notify_client.send(req);
        if (resp.has_value() && resp->status != 204 && resp->status != 200) {
            spdlog::warn("pcf: {} answered {}: {}", req.url, resp->status, resp->body);
        }
        return resp.has_value() && resp->status < 500;
    });
    pcf::AccessTime access_time{state.map("access-time")}; // ADR-0921
    // TS 29.507 4.2.4.2: a new policy for the AMF.
    const auto tell_amf = [&notifier, self_base_url](const std::string& notification_uri,
                                                     const std::string& association_id,
                                                     json update) {
        sbi_core::http2::ClientRequest request;
        request.method = "POST";
        request.url = notification_uri + "/update";
        request.headers.emplace("content-type", "application/json");
        request.headers.emplace(sbi_core::headers::kCallback,
                                "Npcf_AMPolicyControl_policyUpdateNotification");
        update["resourceUri"] =
            self_base_url + std::string(kAmApiRoot) + "/policies/" + association_id;
        request.body = update.dump();
        notifier.post(std::move(request));
    };
    const auto give_time = [&am_policies,
                            tell_amf](const std::optional<pcf::AccessTime::Update>& update) {
        if (!update.has_value()) {
            return;
        }
        if (auto association = am_policies.get(update->association_id)) {
            (*association)["asTimeDisParam"] = update->param;
            if (update->param.is_null()) {
                association->erase("asTimeDisParam");
            }
            am_policies.put(update->association_id, std::move(*association));
        }
        tell_amf(update->notification_uri,
                 update->association_id,
                 json{{"asTimeDisParam", update->param}});
    };
    json own_address{
        {"pcfIpEndPoints",
         json::array({{{"ipv4Address", profile_ipv4}, {"transport", "TCP"}, {"port", port}}})}};
    if (const auto name = sbi_core::nrf::own_fqdn(); !name.empty()) {
        own_address["pcfFqdn"] = name;
    }
    pcf::SpendingLimitTrackingStore spending_limit_tracking{state.map("spending-limit-tracking")};
    pcf::AppSessionStore app_sessions{state.map("app-sessions"), state.first_id()};
    pcf::AppSessionBindings app_bindings{state.map("app-bindings"),
                                         state.map("app-rules")}; // ADR-0526
    pcf::UePolicyStore ue_policies{state.map("ue-policies"), state.first_id()};
    pcf::PcEventExposureStore pc_event_subs{state.map("pc-event-subs"), state.first_id()};
    pcf::AppAmContextStore app_am_contexts{state.map("app-am-contexts"), state.first_id()};
    pcf::MbsAppSessionStore mbs_app_sessions{state.map("mbs-app-sessions"), state.first_id()};
    pcf::MbsPolicyStore mbs_policies{state.map("mbs-policies"), state.first_id()};
    pcf::PdtqPolicyStore pdtq_policies{state.map("pdtq-policies"), state.first_id()};
    pcf::BdtPolicyStore bdt_policies{state.map("bdt-policies"), state.first_id()};

    // ADR-0072 (gap-closure: real N28 end-to-end) -- PCF's own client identity + token source for
    // calling UDR and CHF, same separate-http2::Client-per-target-NF pattern this project already
    // established (nfs/udm/src/main.cpp's own udr_client, nfs/ausf/src/main.cpp's own udm_client).
    sbi_core::http2::TlsConfig udr_client_tls{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client udr_client(std::move(udr_client_tls));
    sbi_core::OAuth2Client udr_oauth(
        udr_client, nrf_base_url + "/oauth2/token", pcf_instance_id, "nudr-dr", "UDR");

    sbi_core::http2::TlsConfig chf_client_tls{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client chf_client(std::move(chf_client_tls));
    sbi_core::http2::Client nwdaf_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    sbi_core::OAuth2Client nwdaf_oauth(nwdaf_client,
                                       nrf_base_url + "/oauth2/token",
                                       pcf_instance_id,
                                       "nnwdaf-eventssubscription",
                                       "NWDAF");
    sbi_core::OAuth2Client chf_oauth(chf_client,
                                     nrf_base_url + "/oauth2/token",
                                     pcf_instance_id,
                                     "nchf-spendinglimitcontrol",
                                     "CHF");

    // ADR-0498: PDU session bindings at the BSF -- registered on SM policy creation (the SUPI, UE
    // IPv4 address, DNN, S-NSSAI and this PCF's address), deregistered on deletion, so that a
    // TSCTSF / NEF / AF-side NF can find the PCF serving a UE (TS 23.503 6.1.1.2, TS 29.521).
    sbi_core::http2::Client bsf_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    sbi_core::OAuth2Client bsf_oauth(
        bsf_client, nrf_base_url + "/oauth2/token", pcf_instance_id, "nbsf-management", "BSF");
    sbi_core::http2::Client bsf_ue_client(bsf_client.tls()); // ADR-0921
    sbi_core::OAuth2Client bsf_ue_oauth(
        bsf_ue_client, nrf_base_url + "/oauth2/token", pcf_instance_id, "nbsf-management", "BSF");
    // ADR-0551 (P5): outbound UDM / AMF calls for V2X/A2X provisioning, run on one bounded worker
    // so a slow UDM or AMF never holds an SBI server thread.
    sbi_core::http2::Client v2x_udm_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    sbi_core::OAuth2Client v2x_udm_oauth(
        v2x_udm_client, nrf_base_url + "/oauth2/token", pcf_instance_id, "nudm-sdm", "UDM");
    sbi_core::http2::Client v2x_amf_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    sbi_core::OAuth2Client v2x_amf_oauth(
        v2x_amf_client, nrf_base_url + "/oauth2/token", pcf_instance_id, "namf-comm", "AMF");
    if (!pc5_config.has_value()) {
        spdlog::error("pcf: v2x_pc5_qos_flows rejected ({}); no N2 PC5 policy will be sent",
                      pc5_config.error());
    }
    pcf::ServingAmf serving_amf(nrf_base_url, amf_base_url, [&v2x_amf_client](const auto& request) {
        return v2x_amf_client.send(request);
    });
    const auto amf_at = [&serving_amf](const std::string& id) { return serving_amf.at(id); };
    pcf::v2x::ProvisionDeps v2x_deps{
        .udm_client = v2x_udm_client,
        .udm_oauth = v2x_udm_oauth,
        .amf_client = v2x_amf_client,
        .amf_oauth = v2x_amf_oauth,
        .udm_base_url = udm_base_url,
        .amf_at = amf_at,
        .pc5 = pc5_config.value_or(pcf::v2x::Pc5Config{}),
    };
    const bool v2x_enabled = !udm_base_url.empty() && !amf_base_url.empty();
    if (!v2x_enabled) {
        spdlog::info("pcf: udm_base_url or amf_base_url not set; V2X/A2X provisioning is off");
    }
    // ADR-0555 (P3, P4): V2XP / A2XP UE policy delivery over N1 -- the UDR service parameters,
    // the UDR change subscription and the AMF N1MessageNotify (UPDP) subscription per association.
    pcf::updp::DeliveryStore updp_store;
    // N24 (ADR-0918): the PCFs of the partner networks.
    sbi_core::roaming::Settings networks;
    try {
        networks = sbi_core::roaming::parse_settings(config, "pcf_api_root");
    } catch (const std::exception& e) {
        nf_config::fatal("pcf: " + std::string(e.what()));
    }
    const auto inter_plmn_fqdn = config.value("inter_plmn_fqdn", std::string{});
    const auto api_root_outside = inter_plmn_fqdn.empty()
                                      ? self_base_url
                                      : "https://" + inter_plmn_fqdn + ":" + std::to_string(port);
    sbi_core::http2::Client partner_http(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/pcf/cert.pem",
        .key_path = CERTS_DIR "/pcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    sbi_core::roaming::PartnerClient partner_pcfs(
        networks,
        {.token_endpoint = nrf_base_url + "/oauth2/token",
         .nf_instance_id = pcf_instance_id,
         .nf_type = kNfType,
         .target_nf_type = kNfType,
         .scope = "npcf-ue-policy-control"},
        [&partner_http](const auto& request) { return partner_http.send(request); });
    // A UE policy notification to an AMF or, through the SEPP, to the PCF of another network.
    const auto notify_ue_policy = [&sm_policy_notify_client, &networks](const std::string& url,
                                                                        const json& body,
                                                                        bool other_network) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = url;
        req.headers.emplace(sbi_core::headers::kCallback, "Npcf_UEPolicyControl_UpdateNotify");
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        if (other_network) {
            networks.through_sepp(req);
        }
        const auto resp = sm_policy_notify_client.send(req);
        const bool taken = resp.has_value() && (resp->status == 200 || resp->status == 204);
        if (!taken) {
            spdlog::warn("pcf: a UE policy notification to {} failed: {}",
                         url,
                         resp.has_value() ? "status " + std::to_string(resp->status)
                                          : resp.error());
        }
        return taken;
    };
    pcf::updp::DeliveryDeps updp_deps{
        .udr_client = udr_client,
        .udr_oauth = udr_oauth,
        .amf_client = v2x_amf_client,
        .amf_oauth = v2x_amf_oauth,
        .udr_base_url = udr_base_url,
        .amf_at = amf_at,
        .self_base_url = self_base_url,
        .nf_instance_id = pcf_instance_id,
        .tell_visited =
            [&notify_ue_policy](const std::string& url, const json& body) {
                return notify_ue_policy(url, body, true);
            },
    };
    std::optional<pcf::updp::VisitorPolicies> visitors; // outlives the worker, which uses it
    sbi_core::BoundedWorker v2x_worker(1024);
    visitors.emplace(
        networks,
        [&partner_pcfs](const auto& home, auto request) {
            return partner_pcfs.send(home, std::move(request));
        },
        updp_deps,
        updp_store,
        v2x_worker,
        [&notify_ue_policy](const std::string& url, const json& body) {
            notify_ue_policy(url, body, false);
        },
        api_root_outside);
    // ADR-0563 (P7): TS 23.502 §4.2.4.3 -- after a UE Policy delivery failure the PCF adds the
    // "Connectivity state changes" trigger (CON_STATE_CH) to the UE policy association with the
    // PCF-initiated modification of §4.16.12.2: Npcf_UEPolicyControl_UpdateNotify, POST
    // "{notificationUri}/update" with a PolicyUpdate (TS 29.525 §4.2.4.2). Runs on the V2X worker.
    // Nothing is sent when the trigger is already provisioned. Disclosed simplification: the
    // read-modify-write of the stored association is not atomic against a concurrent Update.
    const auto notify_delivery_failure = [&ue_policies,
                                          &sm_policy_notify_client,
                                          &networks,
                                          &updp_store](const std::string& pol_asso_id) {
        using Trigger = sbi_gen::RequestTrigger_Npcf_UEPolicyControl;
        auto stored = ue_policies.get(pol_asso_id);
        if (!stored.has_value()) {
            return;
        }
        auto association = stored->get<sbi_gen::PolicyAssociation_Npcf_UEPolicyControl>();
        auto triggers = association.triggers.value_or(std::vector<Trigger>{});
        if (std::any_of(triggers.begin(), triggers.end(), [](const Trigger& t) {
                return t.value == Trigger::CON_STATE_CH;
            })) {
            return;
        }
        triggers.push_back(Trigger{Trigger::CON_STATE_CH});
        association.triggers = triggers;
        ue_policies.put(pol_asso_id, json(association));
        if (!association.request.has_value()) {
            return;
        }
        sbi_gen::PolicyUpdate_Npcf_UEPolicyControl update{};
        update.resourceUri = std::string(kUePolicyApiRoot) + "/policies/" + pol_asso_id;
        update.triggers = triggers;
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = association.request->notificationUri + "/update";
        req.headers.emplace(sbi_core::headers::kCallback, "Npcf_UEPolicyControl_UpdateNotify");
        req.headers.emplace("content-type", "application/json");
        req.body = json(update).dump();
        if (const auto a = updp_store.get(pol_asso_id); a.has_value() && !a->visited_uri.empty()) {
            networks.through_sepp(req);
        }
        auto resp = sm_policy_notify_client.send(req);
        if (resp.has_value() && (resp->status == 307 || resp->status == 308)) {
            // §4.2.4.2 (307/308 per the TS 29.525 YAML callback responses): resend the failed
            // notification to the Location URI; later ones still go to the notificationUri of the
            // association.
            const auto loc = resp->headers.find("location");
            if (loc != resp->headers.end() && !loc->second.empty()) {
                req.url = loc->second;
                resp = sm_policy_notify_client.send(req);
            }
        } else if (resp.has_value() && resp->status == 404) {
            // §4.2.4.2: "should resend the failed policy update notification request to that
            // URI". No alternate AMF address is kept (altNotif* deferred), so the same URI, once.
            resp = sm_policy_notify_client.send(req);
        }
        if (resp.has_value() && (resp->status == 204 || resp->status == 200)) {
            spdlog::info("pcf: CON_STATE_CH provisioned on UE policy association {}", pol_asso_id);
        } else {
            spdlog::warn(
                "pcf: UpdateNotify (CON_STATE_CH) for {} to {} failed", pol_asso_id, req.url);
        }
    };
    // Deliver the V2XP / A2XP of an association; a UE that cannot be reached now (P7) makes the
    // PCF ask the AMF for its connectivity state changes.
    const auto deliver_updp =
        [&updp_deps, &updp_store, &notify_delivery_failure](const std::string& pol_asso_id) {
            if (pcf::updp::deliver(updp_deps, updp_store, pol_asso_id) ==
                pcf::updp::DeliveryResult::kNotDelivered) {
                notify_delivery_failure(pol_asso_id);
            }
        };
    // Queue the P5 provisioning for one UE; v2x / a2x say which of the two to determine. When the
    // UDM authorizes it, P3 + P4 follow for the association: subscribe once, then deliver.
    const auto schedule_v2x = [&](const std::string& pol_asso_id,
                                  const std::string& supi,
                                  const std::string& supp_feat,
                                  bool v2x,
                                  bool a2x) {
        if (!v2x_enabled || (!v2x && !a2x)) {
            return;
        }
        const bool queued = v2x_worker.try_post([&v2x_deps,
                                                 &updp_deps,
                                                 &updp_store,
                                                 &deliver_updp,
                                                 pol_asso_id,
                                                 supi,
                                                 supp_feat,
                                                 v2x,
                                                 a2x] {
            using pcf::v2x::ProvisionResult;
            bool v2x_ok = false;
            bool a2x_ok = false;
            if (v2x) {
                const auto here = updp_store.get(pol_asso_id);
                const auto r =
                    here.has_value() && !here->visited_uri.empty()
                        ? pcf::v2x::check_v2x(v2x_deps, supi)
                        : pcf::v2x::provision_v2x(
                              v2x_deps, supi, supp_feat, here.has_value() ? here->serving_amf : "");
                v2x_ok = r == ProvisionResult::kSent || r == ProvisionResult::kNothingToSend;
            }
            if (a2x) {
                const auto r = pcf::v2x::check_a2x(v2x_deps, supi);
                a2x_ok = r == ProvisionResult::kSent || r == ProvisionResult::kNothingToSend;
            }
            auto a = updp_store.get(pol_asso_id);
            if (!a.has_value() || (!v2x_ok && !a2x_ok)) {
                return; // association gone, or neither authorized (fail closed)
            }
            a->v2x = v2x_ok;
            a->a2x = a2x_ok;
            updp_store.put(pol_asso_id, *a);
            if (a->udr_subscription.empty() || a->amf_subscription.empty()) {
                pcf::updp::subscribe(updp_deps, updp_store, pol_asso_id);
            }
            deliver_updp(pol_asso_id);
        });
        if (!queued) {
            spdlog::warn("pcf: V2X provisioning queue full; UE {} not provisioned", supi);
        }
    };
    const int bsf_retry_seconds = config.value("bsf_retry_seconds", 5);
    if (bsf_retry_seconds < 1) {
        nf_config::fatal("pcf: bsf_retry_seconds must be at least 1");
    }
    pcf::BsfBindings bsf_bindings(
        bsf_base_url,
        std::chrono::seconds(bsf_retry_seconds),
        [&bsf_client, &bsf_oauth](sbi_core::http2::ClientRequest req) {
            if (auto token = bsf_oauth.get_bearer_token()) {
                req.headers.emplace("authorization", "Bearer " + *token);
            }
            return bsf_client.send(req);
        },
        "pcfBindings",
        state.map("bsf-bindings"));
    // ADR-0921: this PCF as the PCF for the UE, TS 23.502 4.15.9.4 step 7.
    pcf::BsfBindings ue_bindings(
        bsf_base_url,
        std::chrono::seconds(bsf_retry_seconds),
        [&bsf_ue_client, &bsf_ue_oauth](sbi_core::http2::ClientRequest req) {
            if (auto token = bsf_ue_oauth.get_bearer_token()) {
                req.headers.emplace("authorization", "Bearer " + *token);
            }
            return bsf_ue_client.send(req);
        },
        "pcf-ue-bindings",
        state.map("bsf-ue-bindings"));
    const auto register_binding = [&](const std::string& sm_policy_id,
                                      const sbi_gen::SmPolicyContextData& ctx) {
        if (bsf_base_url.empty() || (!ctx.ipv4Address && !ctx.ipv6AddressPrefix)) {
            return; // no BSF, or a session without an IP address
        }
        json binding{{"supi", ctx.supi},
                     {"dnn", ctx.dnn},
                     {"snssai", json(ctx.sliceInfo)},
                     {"pcfId", pcf_instance_id}};
        binding.update(own_address);
        if (ctx.ipv4Address) {
            binding["ipv4Addr"] = *ctx.ipv4Address;
        }
        if (ctx.ipv6AddressPrefix) {
            binding["ipv6Prefix"] = *ctx.ipv6AddressPrefix;
        }
        if (ctx.gpsi) {
            binding["gpsi"] = *ctx.gpsi;
        }
        bsf_bindings.add(sm_policy_id, std::move(binding));
    };

    // ADR-0883: AF influence on traffic routing.
    pcf::influence::Service influence(
        std::move(*influence_policies),
        {.udr_base_url = udr_base_url,
         .notification_uri = self_base_url + kInfluenceNotifyPath,
         .resync = std::chrono::seconds(influence_resync_seconds)},
        sm_policies,
        app_bindings,
        [&udr_client, &udr_oauth](sbi_core::http2::ClientRequest req) {
            if (auto token = udr_oauth.get_bearer_token()) {
                req.headers.emplace("authorization", "Bearer " + *token);
            }
            return udr_client.send(req);
        },
        [&sm_policy_notify_client, &sm_policies](const std::string& sm_policy_id,
                                                 const json& update) {
            return push_sm_policy_update(
                sm_policy_notify_client, sm_policies, sm_policy_id, update);
        });

    auto meter = sbi_core::get_meter("pcf");
    auto analytics_counter = meter->CreateUInt64Counter(
        "pcf_analytics_reports_total",
        "Subscribers on a DNN that an analytics action newly applies to");

    // ADR-0885: limits that follow from network analytics.
    pcf::analytics::Service analytics(
        std::move(*analytics_actions),
        {.nwdaf_base_url = nwdaf_base_url,
         .notification_uri = self_base_url + kAnalyticsNotifyPath,
         .resync = std::chrono::seconds(analytics_resync_seconds),
         .on_limit = [&analytics_counter] { analytics_counter->Add(1); }},
        [&nwdaf_client, &nwdaf_oauth](sbi_core::http2::ClientRequest req) {
            if (auto token = nwdaf_oauth.get_bearer_token()) {
                req.headers.emplace("authorization", "Bearer " + *token);
            }
            return nwdaf_client.send(req);
        },
        [&sm_policies](const std::string& supi, const std::string& dnn) {
            return sm_policies.ids_of(supi, dnn);
        },
        [&sm_policies, &spending_limit_tracking, &policy_tables](
            const std::string& sm_policy_id) -> std::optional<json> {
            // Its own rules, or what a spending limit made of them (ADR-0833).
            const auto control = sm_policies.get(sm_policy_id);
            if (!control.has_value()) {
                return std::nullopt;
            }
            const auto spending = spending_limit_tracking.get(sm_policy_id);
            if (!spending.has_value()) {
                return control->value("policy", json::object()).value("sessRules", json::object());
            }
            json decision{{"sessRules", spending->own_sess_rules}};
            for (const auto& action : matching_policy_actions(
                     policy_tables.load()->policy_counter_actions, spending->last_status)) {
                apply_policy_action(decision, action);
            }
            return decision.at("sessRules");
        },
        [&sm_policy_notify_client, &sm_policies](const std::string& sm_policy_id,
                                                 const json& sess_rules) {
            return push_sm_policy_update(
                sm_policy_notify_client, sm_policies, sm_policy_id, {{"sessRules", sess_rules}});
        });

    // ADR-1029: both rules follow the settings, for the sessions there are too.
    const auto live_influence = nf_config::on_change(
        {"traffic_influence_policies"}, [&influence](const nlohmann::json& settings) {
            auto policies = pcf::influence::parse(settings);
            if (!policies) {
                throw std::runtime_error(policies.error());
            }
            influence.take(std::move(*policies));
        });
    const auto live_analytics =
        nf_config::on_change({"analytics_actions"}, [&analytics](const nlohmann::json& settings) {
            auto actions = pcf::analytics::parse(settings);
            if (!actions) {
                throw std::runtime_error(actions.error());
            }
            analytics.take(std::move(*actions));
        });

    auto am_create_counter = meter->CreateUInt64Counter(
        "pcf_am_policy_create_total", "Total CreateIndividualAMPolicyAssociation calls");
    auto am_update_counter = meter->CreateUInt64Counter(
        "pcf_am_policy_update_total",
        "Total ReportObservedEventTriggersForIndividualAMPolicyAssociation calls");
    auto am_delete_counter = meter->CreateUInt64Counter(
        "pcf_am_policy_delete_total", "Total DeleteIndividualAMPolicyAssociation calls");
    auto sm_create_counter =
        meter->CreateUInt64Counter("pcf_sm_policy_create_total", "Total CreateSMPolicy calls");
    auto sm_update_counter =
        meter->CreateUInt64Counter("pcf_sm_policy_update_total", "Total UpdateSMPolicy calls");
    auto sm_delete_counter =
        meter->CreateUInt64Counter("pcf_sm_policy_delete_total", "Total DeleteSMPolicy calls");
    auto spending_limit_subscribe_counter = meter->CreateUInt64Counter(
        "pcf_spending_limit_subscribe_total",
        "Total real Nchf_SpendingLimitControl subscriptions opened by this PCF");
    // ADR-0286: the N28 chain's observable proof -- a spending-limit change that reached an SMF.
    auto policy_update_push_counter = meter->CreateUInt64Counter(
        "pcf_sm_policy_updates_pushed_total",
        "SmPolicyDecisions pushed to an SMF after a spending-limit status change (N28/Sy)");
    auto spending_limit_notify_counter = meter->CreateUInt64Counter(
        "pcf_spending_limit_notify_total",
        "Total real Nchf_SpendingLimitControl statusNotification callbacks received");
    auto policy_auth_create_counter =
        meter->CreateUInt64Counter("pcf_policy_auth_create_total", "Total PostAppSessions calls");
    auto policy_auth_update_counter =
        meter->CreateUInt64Counter("pcf_policy_auth_update_total", "Total ModAppSession calls");
    auto policy_auth_delete_counter =
        meter->CreateUInt64Counter("pcf_policy_auth_delete_total", "Total DeleteAppSession calls");
    auto ue_policy_create_counter = meter->CreateUInt64Counter(
        "pcf_ue_policy_create_total", "Total CreateIndividualUEPolicyAssociation calls");
    auto ue_policy_update_counter = meter->CreateUInt64Counter(
        "pcf_ue_policy_update_total",
        "Total ReportObservedEventTriggersForIndividualUEPolicyAssociation calls");
    auto ue_policy_delete_counter = meter->CreateUInt64Counter(
        "pcf_ue_policy_delete_total", "Total DeleteIndividualUEPolicyAssociation calls");
    auto ee_create_counter = meter->CreateUInt64Counter("pcf_ee_create_subscription_total",
                                                        "Total PostPcEventExposureSubsc calls");
    auto ee_update_counter = meter->CreateUInt64Counter("pcf_ee_update_subscription_total",
                                                        "Total PutPcEventExposureSubsc calls");
    auto ee_delete_counter = meter->CreateUInt64Counter("pcf_ee_delete_subscription_total",
                                                        "Total DeletePcEventExposureSubsc calls");
    auto am_auth_create_counter =
        meter->CreateUInt64Counter("pcf_am_auth_create_total", "Total PostAppAmContexts calls");
    auto am_auth_update_counter =
        meter->CreateUInt64Counter("pcf_am_auth_update_total", "Total ModAppAmContext calls");
    auto am_auth_delete_counter =
        meter->CreateUInt64Counter("pcf_am_auth_delete_total", "Total DeleteAppAmContext calls");
    auto am_auth_evsubsc_put_counter = meter->CreateUInt64Counter(
        "pcf_am_auth_evsubsc_put_total", "Total updateAmEventsSubsc calls");
    auto am_auth_evsubsc_delete_counter = meter->CreateUInt64Counter(
        "pcf_am_auth_evsubsc_delete_total", "Total DeleteAmEventsSubsc calls");
    auto mbs_auth_create_counter = meter->CreateUInt64Counter(
        "pcf_mbs_auth_create_total", "Total CreateMBSAppSessionCtxt calls");
    auto mbs_auth_update_counter = meter->CreateUInt64Counter(
        "pcf_mbs_auth_update_total", "Total ModifyMBSAppSessionCtxt calls");
    auto mbs_auth_delete_counter = meter->CreateUInt64Counter(
        "pcf_mbs_auth_delete_total", "Total DeleteMBSAppSessionCtxt calls");
    auto mbs_policy_create_counter =
        meter->CreateUInt64Counter("pcf_mbs_policy_create_total", "Total CreateMBSPolicy calls");
    auto mbs_policy_update_counter =
        meter->CreateUInt64Counter("pcf_mbs_policy_update_total", "Total UpdateIndMBSPolicy calls");
    auto mbs_policy_delete_counter =
        meter->CreateUInt64Counter("pcf_mbs_policy_delete_total", "Total DeleteIndMBSPolicy calls");
    auto pdtq_create_counter =
        meter->CreateUInt64Counter("pcf_pdtq_create_total", "Total CreatePDTQPolicy calls");
    auto pdtq_update_counter =
        meter->CreateUInt64Counter("pcf_pdtq_update_total", "Total ModifyIndPDTQPolicy calls");
    auto pdtq_delete_counter =
        meter->CreateUInt64Counter("pcf_pdtq_delete_total", "Total DeleteIndPDTQPolicy calls");
    auto bdt_create_counter =
        meter->CreateUInt64Counter("pcf_bdt_create_total", "Total CreateBDTPolicy calls");
    auto bdt_update_counter =
        meter->CreateUInt64Counter("pcf_bdt_update_total", "Total UpdateBDTPolicy calls");
    auto bdt_delete_counter =
        meter->CreateUInt64Counter("pcf_bdt_delete_total", "Total DeleteBDTPolicy calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service (the
    // npcf-* apiName of the route) unless `oauth2_required` is false; the CHF's spending-limit
    // notification route is exempt (below).
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "PCF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = pcf_instance_id,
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

    // --- Npcf_AMPolicyControl ---

    server.add_route(
        "POST", std::string(kAmApiRoot) + "/policies", [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::PolicyAssociationRequest_Npcf_AMPolicyControl>(req, err);
            if (!body.has_value()) {
                return err;
            }

            sbi_gen::PolicyAssociation_Npcf_AMPolicyControl association{};
            association.request = *body;
            association.ueAmbr = body->ueAmbr.value_or(default_ue_ambr());
            const bool sessions = pcf::has_feature(body->suppFeat, pcf::kAmInfluence);
            const bool time = pcf::has_feature(body->suppFeat, pcf::kAccessStratumTime);
            association.suppFeat = time ? (sessions ? "1200" : "1000") : (sessions ? "200" : "0");
            association.rfsp = body->rfsp; // TS 29.507 4.2.2.2 b)
            json j = association;
            const auto id = am_policies.create(j);
            if (sessions) {
                access_policies.add(id, body->notificationUri, body->rfsp);
                access_policies.ask_for_sessions(id, j);
                am_policies.put(id, j);
            }
            if (time) {
                const auto given = access_time.associated(id, body->supi, body->notificationUri);
                if (!given.param.is_null()) {
                    j["asTimeDisParam"] = given.param;
                    am_policies.put(id, j);
                }
                if (given.first && !bsf_base_url.empty()) {
                    json binding{{"supi", body->supi},
                                 {"pcfId", pcf_instance_id},
                                 {"pcfForUeIpEndPoints", own_address.at("pcfIpEndPoints")}};
                    if (own_address.contains("pcfFqdn")) {
                        binding["pcfForUeFqdn"] = own_address.at("pcfFqdn");
                    }
                    ue_bindings.add_later(body->supi, std::move(binding));
                }
            }
            am_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kAmApiRoot) + "/policies/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAmApiRoot) + "/policies/{polAssoId}",
                     [&am_policies](const sbi_core::http2::Request& req) {
                         const auto pol_asso_id = req.path_params.at("polAssoId");
                         auto association = am_policies.get(pol_asso_id);
                         if (!association.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No AM policy association " + pol_asso_id,
                                 "POLICY_ASSOCIATION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, association->dump());
                     });

    server.add_route(
        "DELETE",
        std::string(kAmApiRoot) + "/policies/{polAssoId}",
        [&](const sbi_core::http2::Request& req) {
            const auto pol_asso_id = req.path_params.at("polAssoId");
            if (!am_policies.remove(pol_asso_id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No AM policy association " + pol_asso_id,
                                                         "POLICY_ASSOCIATION_NOT_FOUND");
            }
            access_policies.remove(pol_asso_id);
            const auto ended = access_time.ended(pol_asso_id);
            if (ended.last) {
                ue_bindings.remove(ended.supi);
            }
            for (const auto& [context_id, termination_uri] : ended.contexts) {
                app_am_contexts.remove(context_id);
                sbi_core::http2::ClientRequest notice; // TS 29.534 4.2.7.3
                notice.method = "POST";
                notice.url = termination_uri;
                notice.headers.emplace("content-type", "application/json");
                notice.headers.emplace(sbi_core::headers::kCallback,
                                       "Npcf_AMPolicyAuthorization_terminationRequest");
                notice.body =
                    json{{"appAmContextId", context_id}, {"termCause", "UE_DEREGISTERED"}}.dump();
                notifier.post(std::move(notice));
            }
            am_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kAmApiRoot) + "/policies/{polAssoId}/update",
        [&am_policies, &access_policies, &access_time, &am_update_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::PolicyAssociationUpdateRequest_Npcf_AMPolicyControl>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto pol_asso_id = req.path_params.at("polAssoId");
            auto stored = am_policies.get(pol_asso_id);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No AM policy association " + pol_asso_id,
                                                         "POLICY_ASSOCIATION_NOT_FOUND");
            }
            auto association = stored->get<sbi_gen::PolicyAssociation_Npcf_AMPolicyControl>();
            if (body->ueAmbr.has_value()) {
                association.ueAmbr = body->ueAmbr;
            }
            if (body->servAreaRes.has_value()) {
                association.servAreaRes = body->servAreaRes;
            }
            if (body->notificationUri.has_value()) { // the UE has another AMF
                if (association.request.has_value()) {
                    association.request->notificationUri = *body->notificationUri;
                }
                access_policies.set_notification_uri(pol_asso_id, *body->notificationUri);
                access_time.set_notification_uri(pol_asso_id, *body->notificationUri);
            }
            am_policies.put(pol_asso_id, json(association));

            sbi_gen::PolicyUpdate_Npcf_AMPolicyControl update{};
            update.resourceUri = std::string(kAmApiRoot) + "/policies/" + pol_asso_id;
            // The ones that the PCF wants reported, not the ones that this request reports.
            update.triggers = association.triggers;
            update.servAreaRes = association.servAreaRes;
            update.ueAmbr = association.ueAmbr;
            am_update_counter->Add(1);
            json j = update;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // N43 (ADR-0917), TS 29.514 4.2.5.22: the PCF of a session tells the PCF of its UE.
    server.add_route(
        "POST",
        std::string(pcf::updp::kNotifyRoot) + "/am-policies/{polAssoId}/pdu-session",
        [&access_policies, &am_policies, tell_amf](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::PduSessionEventNotification>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto id = req.path_params.at("polAssoId");
            std::optional<pcf::AccessPolicies::Change> change;
            if (!access_policies.session_event(id, json::parse(req.body), change)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No AM policy association " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            if (change.has_value()) {
                if (auto association = am_policies.get(id)) {
                    (*association)["rfsp"] = change->rfsp;
                    am_policies.put(id, std::move(*association));
                }
                tell_amf(change->notification_uri, id, json{{"rfsp", change->rfsp}});
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // --- Npcf_SMPolicyControl ---

    server.add_route(
        "POST",
        std::string(kSmApiRoot) + "/sm-policies",
        [&sm_policies,
         &sm_create_counter,
         &udr_client,
         &udr_oauth,
         &udr_base_url,
         &chf_client,
         &chf_oauth,
         &chf_base_url,
         &self_base_url,
         &spending_limit_tracking,
         &policy_tables,
         &spending_limit_subscribe_counter,
         &register_binding,
         &influence,
         &analytics,
         &notifier,
         &own_address](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SmPolicyContextData>(req, err);
            if (!body.has_value()) {
                return err;
            }

            auto decision = build_default_decision(*body, policy_tables.load()->session_ambr);
            pcf::dnn_policy::apply(policy_tables.load()->dnn_decisions, body->dnn, decision);
            sbi_gen::SmPolicyControl control{};
            control.context = *body;
            control.policy = decision;
            json with_influence = control;
            const auto id = influence.create_sm_policy(with_influence);
            decision = with_influence.at("policy").get<sbi_gen::SmPolicyDecision>();
            control.policy = decision;
            sm_create_counter->Add(1);
            register_binding(id, *body);
            if (auto told = pcf::session_notification(json(*body), true, own_address)) {
                notifier.post(std::move(*told));
            }

            // ADR-0072 (gap-closure: real N28 end-to-end). Real, fail-open best-effort: fetches
            // this subscriber's real SmPolicyDnnData from UDR for the request's own S-NSSAI+DNN,
            // and if `subscSpendingLimits` is real+true there, opens a real CHF
            // Nchf_SpendingLimitControl subscription for whichever policyCounterIds are already
            // named in `spendLimInfo`'s own keys (this project's own disclosed choice for "which
            // counters" -- see fetch_sm_policy_dnn_data's own comment; 3GPP leaves the initial
            // counter-selection mechanism unspecified). Neither UDR nor CHF being reachable, nor
            // spending limits simply not being configured for this subscriber, fails the SM Policy
            // request itself -- this is real, additional enforcement, not a mandatory dependency.
            auto dnn_data = fetch_sm_policy_dnn_data(
                udr_client, udr_oauth, udr_base_url, body->supi, body->sliceInfo, body->dnn);
            if (dnn_data.has_value() && dnn_data->value("subscSpendingLimits", false)) {
                std::vector<std::string> policy_counter_ids;
                if (auto spend_it = dnn_data->find("spendLimInfo"); spend_it != dnn_data->end()) {
                    for (const auto& [counter_id, _] : spend_it->items()) {
                        policy_counter_ids.push_back(counter_id);
                    }
                }
                if (!policy_counter_ids.empty()) {
                    const std::string notif_uri = self_base_url + kSmApiRoot + "/sm-policies/" +
                                                  id + "/spending-limit-notify";
                    auto subscribed = subscribe_spending_limit(chf_client,
                                                               chf_oauth,
                                                               chf_base_url,
                                                               body->supi,
                                                               policy_counter_ids,
                                                               notif_uri);
                    if (subscribed.has_value()) {
                        pcf::SpendingLimitTrackingStore::Entry entry{};
                        entry.chf_subscription_id = subscribed->first;
                        entry.supi = body->supi;
                        entry.last_status = subscribed->second;
                        entry.own_sess_rules = json(decision).value("sessRules", json::object());
                        spending_limit_tracking.put(id, entry);
                        spending_limit_subscribe_counter->Add(1);
                        const auto actions = matching_policy_actions(
                            policy_tables.load()->policy_counter_actions, subscribed->second);
                        if (!actions.empty()) {
                            json changed = decision;
                            for (const auto& action : actions) {
                                apply_policy_action(changed, action);
                            }
                            try {
                                decision = changed.get<sbi_gen::SmPolicyDecision>();
                                control.policy = decision;
                                sm_policies.put(id, json(control));
                            } catch (const json::exception& e) {
                                spdlog::error("pcf: the policy_counter_actions for SM policy {} "
                                              "do not give a valid SmPolicyDecision: {}",
                                              id,
                                              e.what());
                            }
                        }
                        spdlog::info("pcf: opened real CHF spending-limit subscription {} for SM "
                                     "policy {} ({} policy counters)",
                                     subscribed->first,
                                     id,
                                     policy_counter_ids.size());
                    }
                }
            }

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kSmApiRoot) + "/sm-policies/" + id);
            json j = decision;
            if (const auto rules = j.find("sessRules"); rules != j.end()) {
                *rules = analytics.apply(body->supi, body->dnn, *rules);
            }
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kSmApiRoot) + "/sm-policies/{smPolicyId}",
                     [&sm_policies](const sbi_core::http2::Request& req) {
                         const auto sm_policy_id = req.path_params.at("smPolicyId");
                         auto control = sm_policies.get(sm_policy_id);
                         if (!control.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No SM policy " + sm_policy_id,
                                 "POLICY_ASSOCIATION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, control->dump());
                     });

    server.add_route(
        "POST",
        std::string(kSmApiRoot) + "/sm-policies/{smPolicyId}/update",
        [&sm_policies, &sm_update_counter, &policy_tables, &analytics](
            const sbi_core::http2::Request& req) {
            // SmPolicyUpdateContextData is an opaque fallback in the generated DTOs
            // (an `allOf` shape tools/sbi-codegen doesn't model -- see
            // nfs/pcf/src/stores.hpp's header), parsed here as raw JSON rather than a
            // typed struct.
            json body;
            try {
                body = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            const auto sm_policy_id = req.path_params.at("smPolicyId");
            auto stored = sm_policies.get(sm_policy_id);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No SM policy " + sm_policy_id,
                                                         "POLICY_ASSOCIATION_NOT_FOUND");
            }
            auto control = stored->get<sbi_gen::SmPolicyControl>();
            // This build's decisioning is entirely a function of the ORIGINAL context
            // (see build_default_decision) -- there is no real trigger-driven
            // re-evaluation, so an UpdateSMPolicy call re-derives the same decision
            // from the stored context rather than reading the report itself.
            // Disclosed, not silently assumed: matches the file header's stated
            // simplification.
            control.policy =
                build_default_decision(control.context, policy_tables.load()->session_ambr);
            pcf::dnn_policy::apply(
                policy_tables.load()->dnn_decisions, control.context.dnn, control.policy);
            sm_policies.put(sm_policy_id, json(control));
            sm_update_counter->Add(1);
            json j = control.policy;
            if (const auto rules = j.find("sessRules"); rules != j.end()) {
                *rules = analytics.apply(control.context.supi, control.context.dnn, *rules);
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "POST",
        std::string(kSmApiRoot) + "/sm-policies/{smPolicyId}/delete",
        [&sm_policies,
         &sm_delete_counter,
         &chf_client,
         &chf_oauth,
         &chf_base_url,
         &spending_limit_tracking,
         &bsf_bindings,
         &app_sessions,
         &app_bindings,
         &sm_policy_notify_client,
         &notifier,
         &own_address,
         self_base_url](const sbi_core::http2::Request& req) {
            // SmPolicyDeleteData has no mandatory fields (TS29512) -- accept whatever
            // body is sent without requiring it to parse as a specific typed DTO.
            const auto sm_policy_id = req.path_params.at("smPolicyId");
            const auto ended = sm_policies.get(sm_policy_id);
            if (!sm_policies.remove(sm_policy_id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No SM policy " + sm_policy_id,
                                                         "POLICY_ASSOCIATION_NOT_FOUND");
            }
            sm_delete_counter->Add(1);
            bsf_bindings.remove(sm_policy_id);
            if (ended.has_value()) {
                if (auto told =
                        pcf::session_notification(ended->at("context"), false, own_address)) {
                    notifier.post(std::move(*told));
                }
            }
            // ADR-0526, TS 29.514 4.2.5.3: the PDU session is gone, so every AF
            // session bound to it is no longer valid -- the PCF requests its
            // termination at "{notifUri}/terminate" (terminationRequest callback),
            // termCause PDU_SESSION_TERMINATION. The app session itself stays until
            // the AF deletes it (4.2.4.2). Notifications carry no OAuth2 token.
            for (const auto& app_id : app_bindings.unbind_sm_policy(sm_policy_id)) {
                const auto app = app_sessions.get(app_id);
                const auto notif = app.has_value() && app->contains("ascReqData")
                                       ? app->at("ascReqData").value("notifUri", std::string{})
                                       : std::string{};
                if (notif.empty()) {
                    continue;
                }
                sbi_gen::TerminationInfo_Npcf_PolicyAuthorization info{};
                info.termCause.value = "PDU_SESSION_TERMINATION";
                info.resUri =
                    self_base_url + std::string(kPolicyAuthApiRoot) + "/app-sessions/" + app_id;
                sbi_core::http2::ClientRequest term;
                term.method = "POST";
                term.url = notif + "/terminate";
                term.headers.emplace(sbi_core::headers::kCallback,
                                     "Npcf_PolicyAuthorization_terminationRequest");
                term.headers.emplace("content-type", "application/json");
                term.body = json(info).dump();
                const auto r = sm_policy_notify_client.send(term);
                spdlog::info("pcf: SM policy {} deleted -- termination request for "
                             "app session {} to {} ({})",
                             sm_policy_id,
                             app_id,
                             term.url,
                             r.has_value() ? std::to_string(r->status) : r.error());
            }
            // ADR-0072: real, best-effort CHF unsubscribe if this SM policy ever
            // opened a real spending-limit subscription -- no-op (not an error) if it
            // never did.
            if (auto tracked = spending_limit_tracking.remove(sm_policy_id); tracked.has_value()) {
                unsubscribe_spending_limit(
                    chf_client, chf_oauth, chf_base_url, tracked->chf_subscription_id);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0072 (gap-closure: real N28 end-to-end). PCF's own real statusNotification callback
    // target -- the path this project chose for the notifUri it supplies at subscribe time (see
    // subscribe_spending_limit's own call site). CHF POSTs a real SpendingLimitStatus here
    // whenever a tracked policy counter's status changes. Real, disclosed scope: this build
    // stores the pushed status (so a later GetSMPolicy/inspection could see it) but does NOT
    // re-run any PCC-rule/session-rule decisioning in response -- 3GPP itself leaves the mapping
    // from a free-form policyCounterId status string to a concrete policy action operator-defined
    // (see docs/DECISIONS.md ADR-0072), so automating that mapping here would mean inventing
    // business logic no spec or user decision has actually specified.
    // Real spec: the callback's own URL is constructed as `{notifUri}/notify`
    // (TS29594_Nchf_SpendingLimitControl.yaml's own callback key literally is
    // `'{$request.body#/notifUri}/notify'`) -- CHF always appends "/notify" to whatever notifUri
    // was supplied, so this project's own chosen notifUri value (see subscribe_spending_limit's
    // own call site) must be registered here WITH that same suffix for CHF's real POST to land.
    server.add_route(
        "POST",
        std::string(kSmApiRoot) + "/sm-policies/{smPolicyId}/spending-limit-notify/notify",
        [&spending_limit_tracking,
         &spending_limit_notify_counter,
         &sm_policy_notify_client,
         &sm_policies,
         &policy_tables,
         &analytics,
         &policy_update_push_counter](const sbi_core::http2::Request& req) {
            // Real spec: this callback's own security scheme is the subscriber's choice (TS29594
            // `security: [{}, oAuth2ClientCredentials: [nchf-spendinglimitcontrol]]`) -- no bearer
            // check here, matching every other real callback endpoint already deferred/undefended
            // the same way elsewhere in this project (e.g. CHF's own not-yet-implemented
            // chargingNotification receiver).
            json status;
            try {
                status = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            const auto sm_policy_id = req.path_params.at("smPolicyId");
            const auto before = spending_limit_tracking.get(sm_policy_id);
            if (!spending_limit_tracking.update_status(sm_policy_id, status)) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No tracked spending-limit subscription for SM policy " + sm_policy_id,
                    "SUBSCRIPTION_NOT_FOUND");
            }
            spending_limit_notify_counter->Add(1);
            spdlog::info("pcf: received real spending-limit statusNotification for SM policy {}",
                         sm_policy_id);

            // ADR-0286 (the user's standing N28/Sy directive): carry the status change through to
            // SMF, which is what makes this chain end-to-end rather than PCF<->CHF only.
            //
            // The mapping from a policy counter's status to a policy change is OPERATOR-DEFINED --
            // this file's own header already records why inventing one here would be fabrication
            // (TS 29.594 makes PolicyCounterInfo.currentStatus a free-form string the spec never
            // enumerates). So the mapping is DATA: `policy_counter_actions` in config/pcf.json,
            // read at startup, each entry naming a policyCounterId, a currentStatus, and the
            // SmPolicyDecision fragment to push when they match. That is this project's own P7
            // ("product/tariff/policy is data, never code") applied to the one place it was still
            // being deferred for lack of a rule to encode.
            notify_smf_of_policy_change(sm_policy_notify_client,
                                        sm_policies,
                                        policy_tables.load()->policy_counter_actions,
                                        sm_policy_id,
                                        status,
                                        policy_update_push_counter.get());

            // ADR-0833: back to a status without an action -- the session gets its own rules back.
            if (before.has_value() && !before->own_sess_rules.empty() &&
                !matching_policy_actions(policy_tables.load()->policy_counter_actions,
                                         before->last_status)
                     .empty() &&
                matching_policy_actions(policy_tables.load()->policy_counter_actions, status)
                    .empty()) {
                const bool pushed =
                    push_sm_policy_update(sm_policy_notify_client,
                                          sm_policies,
                                          sm_policy_id,
                                          json{{"sessRules", before->own_sess_rules}});
                spdlog::log(pushed ? spdlog::level::info : spdlog::level::warn,
                            "pcf: no policy-counter action applies to SM policy {} any more -- its "
                            "own session rules {} the SMF",
                            sm_policy_id,
                            pushed ? "went back to" : "did not reach");
            }
            if (const auto control = sm_policies.get(sm_policy_id); control.has_value()) {
                const auto& context = control->at("context");
                analytics.policy_changed(
                    sm_policy_id, context.value("supi", ""), context.value("dnn", ""));
            }

            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // ADR-0833, TS 29.594 subscriptionTermination: the CHF ended the subscription (the subscriber
    // was removed there). The session keeps its policy; there is nothing left to unsubscribe.
    server.add_route(
        "POST",
        std::string(kSmApiRoot) + "/sm-policies/{smPolicyId}/spending-limit-notify/terminate",
        [&spending_limit_tracking](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            if (!sbi_core::http2::parse_json_body<sbi_gen::SubscriptionTerminationInfo>(req, err)
                     .has_value()) {
                return err;
            }
            const auto sm_policy_id = req.path_params.at("smPolicyId");
            if (!spending_limit_tracking.remove(sm_policy_id).has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No tracked spending-limit subscription for SM policy " + sm_policy_id,
                    "SUBSCRIPTION_NOT_FOUND");
            }
            spdlog::info("pcf: the CHF ended the spending-limit subscription of SM policy {}",
                         sm_policy_id);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // ADR-0883, TS 29.519 6.3.3: the UDR tells about new, changed and deleted influence data.
    server.add_route(
        "POST",
        kInfluenceNotifyPath,
        [&influence](const sbi_core::http2::Request& req) {
            const auto body = json::parse(req.body, nullptr, false);
            if (!body.is_array() || body.empty()) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         "body is not an array of "
                                                         "TrafficInfluDataNotif",
                                                         "INVALID_MSG_FORMAT");
            }
            if (!influence.on_notification(body)) {
                spdlog::info("pcf: influence data for a subscription this PCF does not have");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // ADR-0885, TS 29.520 4.2.2.4: the NWDAF reports analytics this PCF subscribed to.
    server.add_route(
        "POST",
        kAnalyticsNotifyPath,
        [&analytics](const sbi_core::http2::Request& req) {
            const auto body = json::parse(req.body, nullptr, false);
            bool known = false;
            try {
                if (body.is_discarded() || body.empty()) {
                    throw std::runtime_error("no NnwdafEventsSubscriptionNotification");
                }
                known = analytics.on_notification(body);
            } catch (const std::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Bad Request", e.what(), "INVALID_MSG_FORMAT");
            }
            if (!known) {
                spdlog::info("pcf: analytics for a subscription this PCF does not have");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // --- Npcf_PolicyAuthorization (ADR-0080, gap-closure task #103) ---

    server.add_route(
        "POST",
        std::string(kPolicyAuthApiRoot) + "/app-sessions",
        [&app_sessions,
         &influence,
         &policy_auth_create_counter,
         &sm_policies,
         &app_bindings,
         &policy_tables,
         &sm_policy_notify_client](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AppSessionContext>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!body->ascReqData.has_value()) {
                // TS 29.500 Table 5.2.7.2-1 NOTE 1: invalidParams names the IE (ADR-0626).
                return sbi_core::http2::problem_response(
                    400,
                    "Missing mandatory IE",
                    "AppSessionContext requires ascReqData",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_body_ie(json::json_pointer("/ascReqData"), "missing")});
            }

            // ADR-0526, TS 29.514 4.2.2.2 / TS 29.513: session binding to the PDU session's SM
            // policy -- UE IPv4 or IPv6 address, plus dnn and sliceInfo when given. Failure: 500
            // PDU_SESSION_NOT_AVAILABLE. Binding on ueMac is not implemented (no Ethernet PDU
            // sessions), so such a request fails binding too.
            const json asc = *body->ascReqData;
            std::optional<std::string> bound_sm_policy;
            if (const auto ip = asc.value("ueIpv4", asc.value("ueIpv6", std::string{}));
                !ip.empty()) {
                bound_sm_policy = sm_policies.find_binding(
                    ip,
                    asc.contains("dnn")
                        ? std::optional<std::string>(asc.at("dnn").get<std::string>())
                        : std::nullopt,
                    asc.contains("sliceInfo") ? std::optional<json>(asc.at("sliceInfo"))
                                              : std::nullopt);
            }
            if (!bound_sm_policy.has_value()) {
                return sbi_core::http2::problem_response(
                    500,
                    "Internal Server Error",
                    "No PDU session matches the UE address, DNN and slice of this request",
                    "PDU_SESSION_NOT_AVAILABLE"); // TS 29.514 table 5.7.3-1
            }

            // ADR-0883, TS 29.514 table 5.7.3-1: a routing requirement the operator does not allow.
            const auto allowed = influence.policy_of(*bound_sm_policy);
            const auto* routing = allowed.has_value() ? &*allowed : nullptr;
            if (const auto why = pcf::influence::refusal(routing, asc)) {
                return sbi_core::http2::problem_response(
                    403, "Forbidden", *why, "REQUESTED_SERVICE_NOT_AUTHORIZED");
            }

            sbi_gen::AppSessionContext ctx{};
            ctx.ascReqData = body->ascReqData;
            // No ServAuthInfo failure code set = the real "authorized" outcome -- see this file's
            // own header comment for why that's not a fabricated approval, just correctly absent.
            ctx.ascRespData = sbi_gen::AppSessionContextRespData{};
            json j = ctx;
            const auto id = app_sessions.create(j);
            app_bindings.bind(id, *bound_sm_policy);
            policy_auth_create_counter->Add(1);

            // ADR-0745 phase 2: the media components' PCC rules go to the PDU session's SMF
            // (TS 23.502 4.16.5.2), which starts the PDU session modification (4.3.3.2 step 1b).
            apply_media_rules(sm_policy_notify_client,
                              sm_policies,
                              app_bindings,
                              policy_tables.load()->media_templates,
                              id,
                              asc,
                              routing);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kPolicyAuthApiRoot) + "/app-sessions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kPolicyAuthApiRoot) + "/app-sessions/{appSessionId}",
                     [&app_sessions](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("appSessionId");
                         auto ctx = app_sessions.get(id);
                         if (!ctx.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No app session " + id,
                                 "APPLICATION_SESSION_CONTEXT_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, ctx->dump());
                     });

    server.add_route(
        "PATCH",
        std::string(kPolicyAuthApiRoot) + "/app-sessions/{appSessionId}",
        [&app_sessions,
         &influence,
         &policy_auth_update_counter,
         &sm_policies,
         &app_bindings,
         &policy_tables,
         &sm_policy_notify_client](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("appSessionId");
            auto ctx = app_sessions.get(id);
            if (!ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No app session " + id,
                                                         "APPLICATION_SESSION_CONTEXT_NOT_FOUND");
            }
            // application/merge-patch+json (RFC 7396) per the real spec -- NOT RFC 6902 JSON
            // Patch (which NRF's own UpdateNFInstance uses); confirmed by reading
            // TS29514_Npcf_PolicyAuthorization.yaml's own ModAppSession requestBody content-type
            // directly, not assumed to match NRF's own convention.
            json patch_doc;
            try {
                patch_doc = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            // The body is AppSessionContextUpdateDataPatch, i.e. {"ascReqData": <update>}; the
            // update merges into the stored ascReqData (before ADR-0498's review it merged the
            // whole body, nesting ascReqData.ascReqData and changing nothing).
            if (!patch_doc.is_object() ||
                (patch_doc.contains("ascReqData") && !patch_doc.at("ascReqData").is_object())) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "body is not an AppSessionContextUpdateDataPatch",
                    "UNSPECIFIED_MSG_FAILURE");
            }
            if (const auto upd = patch_doc.find("ascReqData"); upd != patch_doc.end()) {
                if (ctx->contains("ascReqData")) {
                    (*ctx)["ascReqData"].merge_patch(*upd);
                } else {
                    (*ctx)["ascReqData"] = *upd;
                }
            }
            const auto sm_policy_id = app_bindings.sm_policy_of(id);
            const auto allowed =
                sm_policy_id.has_value() ? influence.policy_of(*sm_policy_id) : std::nullopt;
            const auto* routing = allowed.has_value() ? &*allowed : nullptr;
            if (const auto why =
                    pcf::influence::refusal(routing, ctx->value("ascReqData", json::object()));
                why.has_value() && sm_policy_id.has_value()) {
                return sbi_core::http2::problem_response(
                    403, "Forbidden", *why, "REQUESTED_SERVICE_NOT_AUTHORIZED");
            }
            app_sessions.put(id, *ctx);
            policy_auth_update_counter->Add(1);
            // ADR-0837: new, changed and removed media components change the call's QoS flows.
            if (ctx->contains("ascReqData")) {
                apply_media_rules(sm_policy_notify_client,
                                  sm_policies,
                                  app_bindings,
                                  policy_tables.load()->media_templates,
                                  id,
                                  ctx->at("ascReqData"),
                                  routing);
            }
            return sbi_core::http2::Response::json(200, ctx->dump());
        });

    server.add_route("POST",
                     std::string(kPolicyAuthApiRoot) + "/app-sessions/{appSessionId}/delete",
                     [&app_sessions,
                      &policy_auth_delete_counter,
                      &sm_policies,
                      &app_bindings,
                      &policy_tables,
                      &sm_policy_notify_client](const sbi_core::http2::Request& req) {
                         // EventsSubscReqData (the optional real request body here) has no
                         // mandatory fields -- accepted without requiring a specific typed parse,
                         // same convention as DeleteSMPolicy above.
                         const auto id = req.path_params.at("appSessionId");
                         if (!app_sessions.remove(id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No app session " + id,
                                 "APPLICATION_SESSION_CONTEXT_NOT_FOUND");
                         }
                         // ADR-0837, TS 29.514 4.2.4.2: the AF session's PCC rules go too.
                         apply_media_rules(sm_policy_notify_client,
                                           sm_policies,
                                           app_bindings,
                                           policy_tables.load()->media_templates,
                                           id,
                                           json::object());
                         app_bindings.unbind_app(id);
                         policy_auth_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route(
        "PUT",
        std::string(kPolicyAuthApiRoot) + "/app-sessions/{appSessionId}/events-subscription",
        [&app_sessions](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("appSessionId");
            auto ctx = app_sessions.get(id);
            if (!ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No app session " + id,
                                                         "APPLICATION_SESSION_CONTEXT_NOT_FOUND");
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::EventsSubscReqData_Npcf_PolicyAuthorization>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const bool is_new = !(*ctx)["ascReqData"].contains("evSubsc") ||
                                (*ctx)["ascReqData"]["evSubsc"].is_null();
            json j = *body;
            (*ctx)["ascReqData"]["evSubsc"] = j;
            app_sessions.put(id, *ctx);

            sbi_core::http2::Response resp;
            resp.status = is_new ? 201 : 200;
            resp.headers.emplace("content-type", "application/json");
            if (is_new) {
                resp.headers.emplace("location",
                                     std::string(kPolicyAuthApiRoot) + "/app-sessions/" + id +
                                         "/events-subscription");
            }
            // EventsSubscPutData is an opaque anyOf shape tools/sbi-codegen couldn't resolve into
            // a typed struct (see TS26510_CommonData_grp.hpp's own "OPAQUE FALLBACK" comment) --
            // returning the real stored EventsSubscReqData representation instead: real,
            // schema-compatible content, not a fabricated shape.
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kPolicyAuthApiRoot) + "/app-sessions/{appSessionId}/events-subscription",
        [&app_sessions](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("appSessionId");
            auto ctx = app_sessions.get(id);
            if (!ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No app session " + id,
                                                         "APPLICATION_SESSION_CONTEXT_NOT_FOUND");
            }
            (*ctx)["ascReqData"].erase("evSubsc");
            app_sessions.put(id, *ctx);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route("POST",
                     std::string(kPolicyAuthApiRoot) + "/app-sessions/pcscf-restoration",
                     [](const sbi_core::http2::Request& req) {
                         // Real, disclosed simplification: this lab has no real per-UE App Session
                         // Context inventory keyed by UE identity to actually terminate on P-CSCF
                         // restoration (TS 29.514's own real trigger for this operation) --
                         // acknowledges (204) without any App Session Contexts actually existing to
                         // search/terminate, same class of simplification as every other "no real
                         // trigger source in this lab yet" gap already disclosed in this file's own
                         // header.
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // A UE policy delivery service message of the UE, from the AMF or from the PCF of the network
    // that it visits (N24). What is wrong with it, if anything.
    const auto on_ue_message =
        [&updp_store, &updp_deps, &v2x_worker, &notify_delivery_failure](
            const std::string& pol_asso_id,
            const pcf::updp::Bytes& nas_bytes) -> std::optional<std::string> {
        if (nas_bytes.size() >= 2 && nas_bytes[1] == pcf::updp::kUePolicyProvisioningRequest) {
            const auto a = updp_store.get(pol_asso_id);
            if (!a.has_value()) {
                spdlog::warn("pcf: UE policy request for unknown association {}", pol_asso_id);
            } else {
                auto preq = pcf::updp::parse_provisioning_request(nas_bytes);
                const bool queued = v2x_worker.try_post([&updp_deps,
                                                         &updp_store,
                                                         &notify_delivery_failure,
                                                         pol_asso_id,
                                                         association = *a,
                                                         pti = nas_bytes[0],
                                                         preq = std::move(preq)] {
                    if (!preq.has_value()) {
                        // TS 24.587 §5.3.2.4: #96 invalid mandatory information.
                        spdlog::warn(
                            "pcf: UE policy request of {}: {}", association.supi, preq.error());
                        pcf::updp::send_provisioning_reject(
                            updp_deps,
                            association,
                            pti,
                            pcf::updp::kUpdsInvalidMandatoryInformation);
                        return;
                    }
                    if (pcf::updp::answer_provisioning_request(
                            updp_deps, updp_store, pol_asso_id, *preq) ==
                        pcf::updp::DeliveryResult::kNotDelivered) {
                        notify_delivery_failure(pol_asso_id);
                    }
                });
                if (!queued) {
                    // The UE retransmits on T5040 expiry (TS 24.587 §5.3.2.6).
                    spdlog::warn("pcf: V2X queue full; UE policy request of {} dropped",
                                 pol_asso_id);
                }
            }
            return std::nullopt;
        }
        const auto msg = pcf::updp::parse_ue_policy_message(nas_bytes);
        if (!msg.has_value()) {
            return msg.error();
        }
        if (!updp_store.answer(pol_asso_id, *msg)) {
            spdlog::warn("pcf: UE policy answer type {} PTI {} for {} matches no pending command",
                         msg->type,
                         msg->pti,
                         pol_asso_id);
        } else if (msg->type == pcf::updp::kManageUePolicyComplete) {
            spdlog::info("pcf: UE accepted the V2XP/A2XP policy of {}", pol_asso_id);
        } else {
            spdlog::warn("pcf: UE rejected the V2XP/A2XP policy of {} (message type {})",
                         pol_asso_id,
                         msg->type);
        }
        return std::nullopt;
    };
    const auto on_delivery_failure = [&updp_store, &v2x_worker, &notify_delivery_failure](
                                         const std::string& pol_asso_id) {
        updp_store.release_pti(pol_asso_id);
        updp_store.set_delivery_failure(pol_asso_id, true);
        if (!v2x_worker.try_post([&notify_delivery_failure, pol_asso_id] {
                notify_delivery_failure(pol_asso_id);
            })) {
            spdlog::warn("pcf: V2X queue full; CON_STATE_CH for {} not provisioned", pol_asso_id);
        }
    };

    // --- Npcf_UEPolicyControl (ADR-0204, gap-closure task #163) ---

    server.add_route(
        "POST",
        std::string(kUePolicyApiRoot) + "/policies",
        [&ue_policies,
         &ue_policy_create_counter,
         &schedule_v2x,
         &updp_store,
         &networks,
         &visitors,
         &ue_policy_plmn,
         api_root_outside](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::PolicyAssociationRequest_Npcf_UEPolicyControl>(req, err);
            if (!body.has_value()) {
                return err;
            }

            sbi_gen::PolicyAssociation_Npcf_UEPolicyControl association{};
            association.request = *body;
            // TS 29.571 SupportedFeatures negotiation: only features both sides support.
            association.suppFeat =
                pcf::v2x::intersect_features(body->suppFeat, pcf::v2x::pcf_supported_features());
            json j = association;
            const auto id = ue_policies.create(j);
            ue_policy_create_counter->Add(1);
            const auto created = [&id](const json& body) {
                auto resp = sbi_core::http2::Response::json(201, body.dump());
                resp.headers.emplace("location", std::string(kUePolicyApiRoot) + "/policies/" + id);
                return resp;
            };
            const auto network = networks.sent_by_network(req);
            if (const auto* home = pcf::updp::home_of(networks, body->supi);
                home != nullptr && network.empty()) {
                // A visitor: its policies are those of its home network (TS 29.525 4.2.2.1).
                updp_store.put(id,
                               pcf::updp::Association{
                                   .supi = body->supi,
                                   .plmn = {home->plmn_id.at("mcc"), home->plmn_id.at("mnc")},
                                   .visitor = true});
                if (const auto at_home = visitors->create(id, json::parse(req.body), *home)) {
                    for (const char* key : {"triggers", "pras"}) {
                        if (at_home->contains(key)) {
                            j[key] = at_home->at(key);
                        }
                    }
                    ue_policies.put(id, j);
                }
                return created(j);
            }
            // ADR-0551 P1: a UE that reports PC5 / A2X capability on a V2X / A2X association gets
            // its eligibility checked at the UDM, then (P5) the N2 PC5 policy.
            // ADR-0555: the PLMN the V2XP / A2XP section is for -- the serving PLMN, else config.
            std::optional<pcf::updp::Plmn> plmn = ue_policy_plmn;
            if (body->servingPlmn.has_value()) {
                plmn = pcf::updp::Plmn{body->servingPlmn->mcc, body->servingPlmn->mnc};
            }
            if (plmn.has_value()) {
                pcf::updp::Association own{.supi = body->supi, .plmn = *plmn};
                if (network.empty()) {
                    own.serving_amf = body->servingNfId.value_or("");
                }
                if (!network.empty()) {
                    // From the PCF of another network, for our subscriber there. A PCF has
                    // policies of its own network only (TS 29.525 4.2.2.2.1.0).
                    const auto& here = networks.home_plmns.front();
                    own.plmn = {here.at("mcc"), here.at("mnc")};
                    own.visited_uri = body->notificationUri;
                    own.visited_network = network;
                    own.resource_uri =
                        api_root_outside + std::string(kUePolicyApiRoot) + "/policies/" + id;
                }
                updp_store.put(id, std::move(own));
            }
            schedule_v2x(id,
                         body->supi,
                         association.suppFeat,
                         pcf::v2x::has_feature(association.suppFeat, pcf::v2x::kFeatureV2x) &&
                             body->pc5Capab.has_value(),
                         pcf::v2x::has_feature(association.suppFeat, pcf::v2x::kFeatureA2x) &&
                             body->a2xCapab.has_value() && !body->a2xCapab->empty());
            return created(j);
        });

    server.add_route("GET",
                     std::string(kUePolicyApiRoot) + "/policies/{polAssoId}",
                     [&ue_policies](const sbi_core::http2::Request& req) {
                         const auto pol_asso_id = req.path_params.at("polAssoId");
                         auto association = ue_policies.get(pol_asso_id);
                         if (!association.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No UE policy association " + pol_asso_id,
                                 "POLICY_ASSOCIATION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, association->dump());
                     });

    server.add_route(
        "DELETE",
        std::string(kUePolicyApiRoot) + "/policies/{polAssoId}",
        [&ue_policies, &ue_policy_delete_counter, &updp_store, &updp_deps, &visitors, &v2x_worker](
            const sbi_core::http2::Request& req) {
            const auto pol_asso_id = req.path_params.at("polAssoId");
            if (!ue_policies.remove(pol_asso_id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No UE policy association " + pol_asso_id,
                                                         "POLICY_ASSOCIATION_NOT_FOUND");
            }
            visitors->remove(pol_asso_id);
            // ADR-0555: drop the UDR and AMF subscriptions of the association, off-thread.
            if (auto a = updp_store.take(pol_asso_id);
                a.has_value() && (!a->udr_subscription.empty() || !a->amf_subscription.empty())) {
                if (!v2x_worker.try_post(
                        [&updp_deps, a = *a] { pcf::updp::unsubscribe(updp_deps, a); })) {
                    spdlog::warn("pcf: V2X queue full; subscriptions of {} not deleted",
                                 pol_asso_id);
                }
            }
            ue_policy_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kUePolicyApiRoot) + "/policies/{polAssoId}/update",
        [&ue_policies,
         &ue_policy_update_counter,
         &schedule_v2x,
         &updp_store,
         &v2x_worker,
         &visitors,
         &networks,
         &on_ue_message,
         &on_delivery_failure,
         &deliver_updp](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::PolicyAssociationUpdateRequest_Npcf_UEPolicyControl>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto pol_asso_id = req.path_params.at("polAssoId");
            auto stored = ue_policies.get(pol_asso_id);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No UE policy association " + pol_asso_id,
                                                         "POLICY_ASSOCIATION_NOT_FOUND");
            }
            const auto uri = std::string(kUePolicyApiRoot) + "/policies/" + pol_asso_id;
            if (visitors->knows(pol_asso_id)) { // N24
                json answer{{"resourceUri", uri}};
                const auto at_home = visitors->update(pol_asso_id, json::parse(req.body));
                for (const char* key : {"triggers", "pras"}) {
                    if (at_home.has_value() && at_home->contains(key)) {
                        answer[key] = at_home->at(key);
                    }
                }
                ue_policy_update_counter->Add(1);
                return sbi_core::http2::Response::json(200, answer.dump());
            }
            if (!networks.sent_by_network(req).empty()) {
                // The PCF of the visited network passes on what the UE said, or that it could not
                // be reached (TS 29.525 4.2.3.1, items 4, 12 and 16).
                for (const auto& message : {body->uePolDelResult, body->uePolReq}) {
                    if (!message.has_value()) {
                        continue;
                    }
                    const auto nas = pcf::updp::base64_decode(json(*message).get<std::string>());
                    if (const auto wrong = nas.has_value()
                                               ? on_ue_message(pol_asso_id, *nas)
                                               : std::optional<std::string>("not base64");
                        wrong.has_value()) {
                        return sbi_core::http2::problem_response(
                            400, "Bad Request", *wrong, "INVALID_MSG_FORMAT");
                    }
                }
                if (body->uePolTransFailNotif.has_value()) {
                    on_delivery_failure(pol_asso_id);
                }
            }
            auto association = stored->get<sbi_gen::PolicyAssociation_Npcf_UEPolicyControl>();
            // ADR-0551 P2: a changed pc5Capab / a2xCapab (TS 29.525 4.2.3.1), or PLMN_CH when
            // "PlmnChange" was negotiated (4.2.3.2 NOTE 1), makes the PCF re-determine the policy.
            bool v2x_again = false;
            bool a2x_again = false;
            if (association.request.has_value()) {
                auto& stored_req = *association.request;
                if (body->pc5Capab.has_value() &&
                    json(*body->pc5Capab) != json(stored_req.pc5Capab)) {
                    stored_req.pc5Capab = body->pc5Capab;
                    v2x_again = true;
                }
                if (body->a2xCapab.has_value() &&
                    json(*body->a2xCapab) != json(stored_req.a2xCapab)) {
                    stored_req.a2xCapab = body->a2xCapab;
                    a2x_again = true;
                }
                const bool plmn_changed =
                    pcf::v2x::has_feature(association.suppFeat, pcf::v2x::kFeaturePlmnChange) &&
                    body->triggers.has_value() &&
                    std::any_of(body->triggers->begin(), body->triggers->end(), [](const auto& t) {
                        return t.value == sbi_gen::RequestTrigger_Npcf_UEPolicyControl::PLMN_CH;
                    });
                if (plmn_changed) {
                    v2x_again = true;
                    a2x_again = true;
                }
                v2x_again = v2x_again &&
                            pcf::v2x::has_feature(association.suppFeat, pcf::v2x::kFeatureV2x) &&
                            stored_req.pc5Capab.has_value();
                a2x_again = a2x_again &&
                            pcf::v2x::has_feature(association.suppFeat, pcf::v2x::kFeatureA2x) &&
                            stored_req.a2xCapab.has_value() && !stored_req.a2xCapab->empty();
            }
            ue_policies.put(pol_asso_id, json(association));
            // ADR-0563 (P7): TS 23.502 §4.2.4.3 -- the AMF reports CON_STATE_CH with the UE
            // CONNECTED after a delivery failure: the PCF re-initiates the delivery (new PTI).
            const bool con_state_reported =
                body->triggers.has_value() &&
                std::any_of(body->triggers->begin(), body->triggers->end(), [](const auto& t) {
                    return t.value == sbi_gen::RequestTrigger_Npcf_UEPolicyControl::CON_STATE_CH;
                });
            bool no_triggers = false;
            if (con_state_reported && body->connectState.has_value() &&
                body->connectState->value == sbi_gen::CmState::CONNECTED) {
                const auto a = updp_store.get(pol_asso_id);
                if (a.has_value() && a->delivery_failure_pending) {
                    updp_store.set_delivery_failure(pol_asso_id, false);
                    // ADR-0998: heard once is enough; a new failure asks for it again.
                    using Trigger = sbi_gen::RequestTrigger_Npcf_UEPolicyControl;
                    auto triggers = association.triggers.value_or(std::vector<Trigger>{});
                    std::erase_if(triggers, [](const Trigger& t) {
                        return t.value == Trigger::CON_STATE_CH;
                    });
                    no_triggers = triggers.empty();
                    association.triggers =
                        triggers.empty() ? std::nullopt : std::optional(triggers);
                    ue_policies.put(pol_asso_id, json(association));
                    if (!v2x_worker.try_post(
                            [&deliver_updp, pol_asso_id] { deliver_updp(pol_asso_id); })) {
                        updp_store.set_delivery_failure(pol_asso_id, true);
                        spdlog::warn("pcf: V2X queue full; {} not re-delivered", pol_asso_id);
                    }
                }
            }
            if (association.request.has_value()) {
                schedule_v2x(pol_asso_id,
                             association.request->supi,
                             association.suppFeat,
                             v2x_again,
                             a2x_again);
            }

            // Disclosed simplification (ADR-0204): no real UE Route Selection Policy (URSP) or
            // access-network-discovery-and-selection-policy (ANDSP) generation logic exists in
            // this build -- the updated policies reported back are always empty (`uePolicy`
            // absent), same "acknowledge the real report, no real policy content to hand back"
            // class of item deferred for future implementation already established for
            // Nudm_NIDDAU/Nudm_SSAU (ADR-0202).
            sbi_gen::PolicyUpdate_Npcf_UEPolicyControl update{};
            update.resourceUri = std::string(kUePolicyApiRoot) + "/policies/" + pol_asso_id;
            // The ones that the PCF wants reported, not the ones that this request reports
            // (5.6.2.4, 5.6.2.5).
            update.triggers = association.triggers;
            ue_policy_update_counter->Add(1);
            json j = update;
            if (no_triggers) {
                j["triggers"] = nullptr; // none any more (`nullable`)
            }
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // N24 (ADR-0918): a visitor's home PCF gives a UE policy or other triggers, or ends the
    // association (TS 29.525 4.2.4). Without a token, as every callback.
    for (const bool ends : {false, true}) {
        server.add_route(
            "POST",
            std::string(pcf::updp::kNotifyRoot) + "/home/{polAssoId}" +
                (ends ? "/terminate" : "/update"),
            [&visitors, &networks, &ue_policies, ends](const sbi_core::http2::Request& req) {
                sbi_core::http2::Response err;
                if (ends ? !sbi_core::http2::parse_json_body<
                                sbi_gen::TerminationNotification_Npcf_UEPolicyControl>(req, err)
                                .has_value()
                         : !sbi_core::http2::parse_json_body<
                                sbi_gen::PolicyUpdate_Npcf_UEPolicyControl>(req, err)
                                .has_value()) {
                    return err;
                }
                const auto& id = req.path_params.at("polAssoId");
                if (!visitors->from_home(
                        id, networks.sent_by_network(req), json::parse(req.body), ends)) {
                    return sbi_core::http2::problem_response(404,
                                                             "Not Found",
                                                             "No UE policy association " + id,
                                                             "POLICY_ASSOCIATION_NOT_FOUND");
                }
                if (ends) {
                    ue_policies.remove(id);
                }
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            },
            sbi_core::http2::RouteAuth::None);
    }

    // ADR-0555 (P3): UDR application data change notification (TS 29.519
    // ApplicationDataChangeNotif array). A change of a UE's service parameters re-delivers the
    // V2XP / A2XP policy on each of its associations that already passed the UDM check.
    server.add_route(
        "POST",
        pcf::updp::udr_notify_path(),
        [&updp_store, &v2x_worker, &deliver_updp](const sbi_core::http2::Request& req) {
            json body;
            try {
                body = json::parse(req.body);
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            if (!body.is_array()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Malformed notification",
                    "ApplicationDataChangeNotif array expected",
                    "INVALID_MSG_FORMAT");
            }
            std::set<std::string> ids;
            for (const auto& notif : body) {
                const auto sp = notif.find("serParamData");
                if (sp == notif.end() || !sp->is_object()) {
                    continue;
                }
                const auto supi = sp->value("supi", std::string{});
                for (const auto& id : updp_store.by_supi(supi)) {
                    if (auto a = updp_store.get(id); a.has_value() && (a->v2x || a->a2x) &&
                                                     notif.value("notifId", "") == a->notif_id) {
                        ids.insert(id);
                    }
                }
            }
            for (const auto& id : ids) {
                if (!v2x_worker.try_post([&deliver_updp, id] { deliver_updp(id); })) {
                    spdlog::warn("pcf: V2X queue full; association {} not re-delivered", id);
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // ADR-0563 (P7): AMF N1N2MessageTransfer failure notification (TS 29.518, callback
    // n1n2FailureTxfNotifURI): the UE was not reached for an asynchronous UE policy delivery. The
    // PCF frees the PTI, marks the association and, on the V2X worker, provisions CON_STATE_CH
    // (TS 23.502 §4.2.4.3). Callback routes carry no NRF token (TS 33.501 13.4.1.0, ADR-0499).
    server.add_route(
        "POST",
        std::string(pcf::updp::kNotifyRoot) + "/n1n2-failure/{polAssoId}",
        [&updp_store, &visitors, &on_delivery_failure](const sbi_core::http2::Request& req) {
            const auto pol_asso_id = req.path_params.at("polAssoId");
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::N1N2MsgTxfrFailureNotification>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (updp_store.get(pol_asso_id).has_value()) {
                spdlog::info("pcf: N1N2 transfer failure for {} (cause {})",
                             pol_asso_id,
                             json(body->cause).dump());
                if (visitors->knows(pol_asso_id)) {
                    visitors->not_delivered(pol_asso_id, json(body->cause).get<std::string>());
                } else {
                    on_delivery_failure(pol_asso_id);
                }
            } else {
                // TS 29.518 YAML lists 404 on the n1n2FailureTxfNotifURI callback. TS 29.518
                // defines no cause for it, so none is set (ADR-0587).
                spdlog::warn("pcf: N1N2 failure for unknown association {}", pol_asso_id);
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No UE policy association " + pol_asso_id, std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0555 (P4): AMF N1MessageNotify for N1 message class UPDP (TS 29.518): the UE's MANAGE
    // UE POLICY COMPLETE or COMMAND REJECT (TS 24.501 D.5.2, D.5.3) for the association's PTI.
    // ADR-0563 (P6a): a UE POLICY PROVISIONING REQUEST (TS 24.587 §5.3.2) is answered on the V2X
    // worker with a COMMAND or a PROVISIONING REJECT; the notification itself is answered 204.
    server.add_route(
        "POST",
        std::string(pcf::updp::kNotifyRoot) + "/n1-msg/{polAssoId}",
        [&visitors, &on_ue_message](const sbi_core::http2::Request& req) {
            const auto pol_asso_id = req.path_params.at("polAssoId");
            const auto ct = req.headers.find("content-type");
            if (ct == req.headers.end() || !sbi_core::multipart::is_multipart_related(ct->second)) {
                return sbi_core::http2::problem_response(
                    400,
                    "Malformed notification",
                    "multipart/related N1MessageNotification expected",
                    "INVALID_MSG_FORMAT");
            }
            const auto parts = sbi_core::multipart::parse(ct->second, req.body);
            if (!parts.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Malformed notification", parts.error(), "INVALID_MSG_FORMAT");
            }
            const auto nas = std::find_if(parts->begin(), parts->end(), [](const auto& p) {
                return p.content_type == "application/vnd.3gpp.5gnas";
            });
            if (nas == parts->end()) {
                return sbi_core::http2::problem_response(
                    400, "Malformed notification", "no 5GS NAS part", "INVALID_MSG_FORMAT");
            }
            const pcf::updp::Bytes nas_bytes(nas->body.begin(), nas->body.end());
            if (visitors->knows(pol_asso_id)) {
                visitors->from_ue(pol_asso_id, nas_bytes);
            } else if (const auto wrong = on_ue_message(pol_asso_id, nas_bytes);
                       wrong.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Malformed notification", *wrong, "INVALID_MSG_FORMAT");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    // --- Npcf_EventExposure (ADR-0204, gap-closure task #163) ---

    server.add_route(
        "POST",
        std::string(kEventExposureApiRoot) + "/subscriptions",
        [&pc_event_subs, &ee_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::PcEventExposureSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id = pc_event_subs.create(j);
            ee_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kEventExposureApiRoot) + "/subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kEventExposureApiRoot) + "/subscriptions/{subscriptionId}",
                     [&pc_event_subs](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subscriptionId");
                         auto subscription = pc_event_subs.get(sub_id);
                         if (!subscription.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No policy control events subscription " + sub_id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, subscription->dump());
                     });

    server.add_route(
        "PUT",
        std::string(kEventExposureApiRoot) + "/subscriptions/{subscriptionId}",
        [&pc_event_subs, &ee_update_counter](const sbi_core::http2::Request& req) {
            const auto sub_id = req.path_params.at("subscriptionId");
            if (!pc_event_subs.get(sub_id).has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No policy control events subscription " +
                                                             sub_id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::PcEventExposureSubsc>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            pc_event_subs.put(sub_id, j);
            ee_update_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kEventExposureApiRoot) + "/subscriptions/{subscriptionId}",
                     [&pc_event_subs, &ee_delete_counter](const sbi_core::http2::Request& req) {
                         const auto sub_id = req.path_params.at("subscriptionId");
                         if (!pc_event_subs.remove(sub_id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No policy control events subscription " + sub_id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         ee_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Npcf_AMPolicyAuthorization (ADR-0205, gap-closure task #163, second PCF slice) ---

    server.add_route(
        "POST",
        std::string(kAmPolicyAuthApiRoot) + "/app-am-contexts",
        [&app_am_contexts, &access_time, give_time, &am_auth_create_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AppAmContextData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            // TS 29.534 4.2.2.2. DISCLOSED: only a request for the time is bound to the AM policy
            // association; the others are stored.
            if (j.contains("asTimeDisParam") && !access_time.has_association(body->supi)) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "No AM policy association of " +
                                                             body->supi + " can have the time",
                                                         "POLICY_ASSOCIATION_NOT_AVAILABLE");
            }
            const auto id = app_am_contexts.create(j);
            give_time(access_time.set(
                id, body->supi, body->termNotifUri, j.value("asTimeDisParam", json())));
            am_auth_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kAmPolicyAuthApiRoot) + "/app-am-contexts/" + id);
            // AppAmContextRespData is an opaque anyOf shape tools/sbi-codegen couldn't resolve
            // into a typed struct (see TS26510_CommonData_grp.hpp's own "OPAQUE FALLBACK"
            // comment) -- returning the real stored AppAmContextData representation instead: real
            // schema-compatible content, not a fabricated shape. Disclosed: no real event-matching
            // logic exists in this build, so the response never embeds an AmEventsNotification.
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kAmPolicyAuthApiRoot) + "/app-am-contexts/{appAmContextId}",
                     [&app_am_contexts](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("appAmContextId");
                         auto ctx = app_am_contexts.get(id);
                         if (!ctx.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No application AM context " + id,
                                 "APPLICATION_AM_CONTEXT_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, ctx->dump());
                     });

    server.add_route(
        "PATCH",
        std::string(kAmPolicyAuthApiRoot) + "/app-am-contexts/{appAmContextId}",
        [&app_am_contexts, &access_time, give_time, &am_auth_update_counter](
            const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("appAmContextId");
            auto stored = app_am_contexts.get(id);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No application AM context " + id,
                                                         "APPLICATION_AM_CONTEXT_NOT_FOUND");
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AppAmContextUpdateData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            auto context = stored->get<sbi_gen::AppAmContextData>();
            if (body->termNotifUri.has_value()) {
                context.termNotifUri = *body->termNotifUri;
            }
            if (body->expiry.has_value()) {
                context.expiry = body->expiry;
            }
            if (body->highThruInd.has_value()) {
                context.highThruInd = body->highThruInd;
            }
            if (body->covReq.has_value()) {
                context.covReq = body->covReq;
            }
            if (body->sliceReplReq.has_value()) {
                context.sliceReplReq = body->sliceReplReq;
            }
            json j = context;
            // REVIEW-5ae0ef1 SPEC-11: evSubsc (AmEventsSubscDataRm) is applied as the
            // application/merge-patch+json body says (RFC 7396): null removes the events
            // subscription, an object merges into it -- read from the raw body, since the DTO
            // cannot tell null from absent. The result must still be an AmEventsSubscData.
            const json raw = json::parse(req.body);
            if (raw.contains("asTimeDisParam")) { // AsTimeDistributionParam with its nulls
                json changes{{"asTimeDisParam", raw.at("asTimeDisParam")}};
                j.merge_patch(changes);
            }
            if (raw.contains("evSubsc")) {
                if (raw.at("evSubsc").is_null()) {
                    j.erase("evSubsc");
                } else {
                    json ev = j.value("evSubsc", json::object());
                    ev.merge_patch(raw.at("evSubsc"));
                    try {
                        (void)ev.get<sbi_gen::AmEventsSubscData>();
                    } catch (const json::exception& e) {
                        // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0626): name the merged member.
                        // eventNotifUri is AmEventsSubscData's one required member and is read
                        // first, so its absence is named; any other failure names evSubsc.
                        const bool notif_uri_absent = !ev.contains("eventNotifUri");
                        return sbi_core::http2::problem_response(
                            400,
                            "evSubsc does not yield an AmEventsSubscData",
                            e.what(),
                            sbi_core::http2::dto_error_cause(e),
                            {notif_uri_absent
                                 ? sbi_core::invalid_body_ie(
                                       json::json_pointer("/evSubsc/eventNotifUri"), "missing")
                                 : sbi_core::invalid_body_ie(json::json_pointer("/evSubsc"))});
                    }
                    j["evSubsc"] = std::move(ev);
                }
            }
            if (!app_am_contexts.put(id, j)) { // ended meanwhile
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No application AM context " + id,
                                                         "APPLICATION_AM_CONTEXT_NOT_FOUND");
            }
            give_time(access_time.set(
                id, context.supi, context.termNotifUri, j.value("asTimeDisParam", json())));
            am_auth_update_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("DELETE",
                     std::string(kAmPolicyAuthApiRoot) + "/app-am-contexts/{appAmContextId}",
                     [&app_am_contexts, &access_time, give_time, &am_auth_delete_counter](
                         const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("appAmContextId");
                         if (!app_am_contexts.remove(id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No application AM context " + id,
                                 "APPLICATION_AM_CONTEXT_NOT_FOUND");
                         }
                         give_time(access_time.remove(id));
                         am_auth_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route(
        "PUT",
        std::string(kAmPolicyAuthApiRoot) + "/app-am-contexts/{appAmContextId}/events-subscription",
        [&app_am_contexts, &am_auth_evsubsc_put_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("appAmContextId");
            auto ctx = app_am_contexts.get(id);
            if (!ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No application AM context " + id,
                                                         "APPLICATION_AM_CONTEXT_NOT_FOUND");
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AmEventsSubscData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const bool is_new = !ctx->contains("evSubsc") || (*ctx)["evSubsc"].is_null();
            json j = *body;
            (*ctx)["evSubsc"] = j;
            app_am_contexts.put(id, *ctx);
            am_auth_evsubsc_put_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = is_new ? 201 : 200;
            resp.headers.emplace("content-type", "application/json");
            if (is_new) {
                resp.headers.emplace("location",
                                     std::string(kAmPolicyAuthApiRoot) + "/app-am-contexts/" + id +
                                         "/events-subscription");
            }
            // AmEventsSubscRespData is the same opaque anyOf shape as AppAmContextRespData above
            // -- returning the real stored AmEventsSubscData representation instead.
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kAmPolicyAuthApiRoot) + "/app-am-contexts/{appAmContextId}/events-subscription",
        [&app_am_contexts, &am_auth_evsubsc_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("appAmContextId");
            auto ctx = app_am_contexts.get(id);
            if (!ctx.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No application AM context " + id,
                                                         "APPLICATION_AM_CONTEXT_NOT_FOUND");
            }
            ctx->erase("evSubsc");
            app_am_contexts.put(id, *ctx);
            am_auth_evsubsc_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Npcf_MBSPolicyAuthorization (ADR-0205, gap-closure task #163, second PCF slice) ---

    server.add_route(
        "POST",
        std::string(kMbsPolicyAuthApiRoot) + "/contexts",
        [&mbs_app_sessions, &mbs_decisions, &mbs_auth_create_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::MbsAppSessionCtxt>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            if (const auto decision = mbs_decisions->decide(j); !decision.has_value()) {
                return decision.error();
            }
            const auto id = mbs_app_sessions.create(j);
            mbs_auth_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kMbsPolicyAuthApiRoot) + "/contexts/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kMbsPolicyAuthApiRoot) + "/contexts/{contextId}",
                     [&mbs_app_sessions](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("contextId");
                         auto ctx = mbs_app_sessions.get(id);
                         if (!ctx.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No MBS application session context " + id,
                                 "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, ctx->dump());
                     });

    server.add_route(
        "PATCH",
        std::string(kMbsPolicyAuthApiRoot) + "/contexts/{contextId}",
        [&mbs_app_sessions, &mbs_decisions, &mbs_auth_update_counter](
            const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("contextId");
            auto stored = mbs_app_sessions.get(id);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No MBS application session context " + id,
                                                         "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND");
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::MbsAppSessionCtxtPatch>(req, err);
            if (!body.has_value()) {
                return err;
            }
            auto context = stored->get<sbi_gen::MbsAppSessionCtxt>();
            if (body->mbsServInfo.has_value()) {
                context.mbsServInfo = body->mbsServInfo;
            }
            if (body->mbsServInfo.has_value()) {
                if (const auto decision = mbs_decisions->decide(json(*body));
                    !decision.has_value()) {
                    return decision.error();
                }
                context.contactPcfInd = true; // the MB-SMF has to ask for the new policy
            }
            json j = context;
            mbs_app_sessions.put(id, j);
            mbs_auth_update_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "DELETE",
        std::string(kMbsPolicyAuthApiRoot) + "/contexts/{contextId}",
        [&mbs_app_sessions, &mbs_auth_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("contextId");
            if (!mbs_app_sessions.remove(id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No MBS application session context " + id,
                                                         "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND");
            }
            mbs_auth_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Npcf_MBSPolicyControl (ADR-0205, gap-closure task #163, second PCF slice) ---

    server.add_route(
        "POST",
        std::string(kMbsPolicyControlApiRoot) + "/mbs-policies",
        [&mbs_policies, &mbs_app_sessions, &mbs_decisions, &mbs_policy_create_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::MbsPolicyCtxtData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            sbi_gen::MbsPolicyData policy{};
            policy.mbsPolicyCtxtData = *body;
            json j = policy;
            const auto decision =
                mbs_decisions->decide(mbs_service_of(j.at("mbsPolicyCtxtData"), mbs_app_sessions));
            if (!decision.has_value()) {
                return decision.error();
            }
            if (!decision->is_null()) {
                j["mbsPolicies"] = *decision;
            }
            const auto id = mbs_policies.create(j);
            mbs_policy_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kMbsPolicyControlApiRoot) + "/mbs-policies/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kMbsPolicyControlApiRoot) + "/mbs-policies/{mbsPolicyId}",
        [&mbs_policies](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("mbsPolicyId");
            auto policy = mbs_policies.get(id);
            if (!policy.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No MBS policy " + id, "MBS_POLICY_ASSOCIATION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, policy->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kMbsPolicyControlApiRoot) + "/mbs-policies/{mbsPolicyId}",
        [&mbs_policies, &mbs_policy_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("mbsPolicyId");
            if (!mbs_policies.remove(id)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No MBS policy " + id, "MBS_POLICY_ASSOCIATION_NOT_FOUND");
            }
            mbs_policy_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kMbsPolicyControlApiRoot) + "/mbs-policies/{mbsPolicyId}/update",
        [&mbs_policies, &mbs_app_sessions, &mbs_decisions, &mbs_policy_update_counter](
            const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("mbsPolicyId");
            auto stored = mbs_policies.get(id);
            if (!stored.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No MBS policy " + id, "MBS_POLICY_ASSOCIATION_NOT_FOUND");
            }
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::MbsPolicyCtxtDataUpdate>(req, err);
            if (!body.has_value()) {
                return err;
            }
            auto policy = stored->get<sbi_gen::MbsPolicyData>();
            if (body->mbsServInfo.has_value()) {
                policy.mbsPolicyCtxtData.mbsServInfo = body->mbsServInfo;
            }
            // DISCLOSED: `mbsErrorReport` is taken and not acted on, and no trigger is ever set.
            json j = policy;
            const auto decision =
                mbs_decisions->decide(mbs_service_of(j.at("mbsPolicyCtxtData"), mbs_app_sessions));
            if (!decision.has_value()) {
                return decision.error();
            }
            if (!decision->is_null()) {
                j["mbsPolicies"] = *decision;
            }
            mbs_policies.put(id, j);
            mbs_policy_update_counter->Add(1);
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // --- Npcf_PDTQPolicyControl (ADR-0206, gap-closure task #163, third and final PCF slice) ---

    server.add_route(
        "POST",
        std::string(kPdtqPolicyControlApiRoot) + "/pdtq-policies",
        [&pdtq_policies, &pdtq_create_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::PdtqPolicyData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            const auto id = pdtq_policies.create(j);
            pdtq_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kPdtqPolicyControlApiRoot) + "/pdtq-policies/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kPdtqPolicyControlApiRoot) + "/pdtq-policies/{pdtqPolicyId}",
                     [&pdtq_policies](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("pdtqPolicyId");
                         auto policy = pdtq_policies.get(id);
                         if (!policy.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No PDTQ policy " + id, "PDTQ_POLICY_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, policy->dump());
                     });

    server.add_route("PATCH",
                     std::string(kPdtqPolicyControlApiRoot) + "/pdtq-policies/{pdtqPolicyId}",
                     [&pdtq_policies, &pdtq_update_counter](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("pdtqPolicyId");
                         auto stored = pdtq_policies.get(id);
                         if (!stored.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No PDTQ policy " + id, "PDTQ_POLICY_NOT_FOUND");
                         }
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::PdtqPolicyPatchData>(
                             req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         auto policy = stored->get<sbi_gen::PdtqPolicyData>();
                         if (body->notifUri.has_value()) {
                             policy.notifUri = body->notifUri;
                         }
                         if (body->selPdtqPolicyId.has_value()) {
                             policy.selPdtqPolicyId = body->selPdtqPolicyId;
                         }
                         if (body->warnNotifReq.has_value()) {
                             policy.warnNotifReq = body->warnNotifReq;
                         }
                         json j = policy;
                         pdtq_policies.put(id, j);
                         pdtq_update_counter->Add(1);
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    server.add_route("DELETE",
                     std::string(kPdtqPolicyControlApiRoot) + "/pdtq-policies/{pdtqPolicyId}",
                     [&pdtq_policies, &pdtq_delete_counter](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("pdtqPolicyId");
                         if (!pdtq_policies.remove(id)) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No PDTQ policy " + id, "PDTQ_POLICY_NOT_FOUND");
                         }
                         pdtq_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Npcf_BDTPolicyControl (ADR-0206, gap-closure task #163, third and final PCF slice) ---

    // ADR-1015: the time windows, those that are booked (in the UDR), and what the CHF hears.
    const auto background_settings =
        pcf::parse_background_data(nf_config::require<json>(config, "background_data"));
    if (!background_settings) {
        nf_config::fatal("pcf: background_data: " + background_settings.error());
    }
    const auto charging_facts =
        sbi_core::make_charging_facts(config,
                                      "pcf",
                                      pcf_instance_id,
                                      nrf_base_url,
                                      sbi_core::http2::TlsConfig{
                                          .cert_path = CERTS_DIR "/pcf/cert.pem",
                                          .key_path = CERTS_DIR "/pcf/key.pem",
                                          .ca_path = CERTS_DIR "/ca/ca.crt",
                                      });
    const auto ask_udr = [&](const std::string& method,
                             const std::string& collection,
                             const std::string& reference,
                             const json& body) -> std::optional<sbi_core::http2::ClientResponse> {
        const auto token = udr_oauth.get_bearer_token();
        if (!token.has_value()) {
            spdlog::warn("pcf: no token for the UDR's background data: {}", token.error());
            return std::nullopt;
        }
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = udr_base_url + kUdrApiRoot + collection;
        if (!reference.empty()) {
            req.url += "/" + sbi_core::uri::encode_path_segment(reference);
        }
        req.headers.emplace("authorization", "Bearer " + *token);
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        auto resp = udr_client.send(req);
        return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
    };
    constexpr const char* kBooked = "/policy-data/bdt-data";
    const auto list_of = [&](const char* collection) -> std::optional<std::vector<json>> {
        const auto resp = ask_udr("GET", collection, "", nullptr);
        const auto all = json::parse(resp ? resp->body : "", nullptr, false);
        return resp && resp->status == 200 && all.is_array()
                   ? std::optional(all.get<std::vector<json>>())
                   : std::nullopt;
    };
    pcf::BackgroundData background_data(
        *background_settings,
        {.all = [&] { return list_of(kBooked); },
         .put =
             [&](const std::string& reference, const json& data) {
                 const auto resp = ask_udr("PUT", kBooked, reference, data);
                 return resp && resp->status == 201;
             },
         .remove =
             [&](const std::string& reference) {
                 const auto resp = ask_udr("DELETE", kBooked, reference, nullptr);
                 return resp && (resp->status == 204 || resp->status == 404);
             },
         .applied = [&] { return list_of("/application-data/bdtPolicyData"); }},
        charging_facts == nullptr
            ? pcf::BackgroundData::Open{}
            : [&](const std::string& whose, std::optional<pcf::SystemTime> until) {
                  charging_facts->tell(whose, "window", until.has_value(), until);
              });
    // TS 29.554 table 5.7.3-1 has no cause for these.
    const auto no_policy = [](const pcf::BackgroundData::Failure& failure) {
        using Wrong = pcf::BackgroundData::Wrong;
        switch (failure.wrong) {
            case Wrong::NoUdr:
                return sbi_core::http2::problem_response(
                    500, "Internal Server Error", failure.why, "SYSTEM_FAILURE");
            case Wrong::Request:
                return sbi_core::http2::problem_response(
                    400, "Bad Request", failure.why, "MANDATORY_IE_INCORRECT");
            case Wrong::NotOffered:
                return sbi_core::http2::problem_response(
                    400, "Bad Request", failure.why, "UNSPECIFIED_MSG_FAILURE");
            case Wrong::NoRoom:
                break;
        }
        return sbi_core::http2::problem_response(403, "Forbidden", failure.why, std::nullopt);
    };

    server.add_route(
        "POST",
        std::string(kBdtPolicyControlApiRoot) + "/bdtpolicies",
        [&bdt_policies, &bdt_create_counter, &background_data, &no_policy](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::BdtReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            sbi_gen::BdtPolicy policy{};
            policy.bdtReqData = *body;
            // Without windows in the configuration there is no `bdtPolData`: nothing is offered.
            if (background_data.offers()) {
                const auto decided = background_data.decide(policy, sbi_core::generate_uuid_v4());
                if (!decided) {
                    return no_policy(decided.error());
                }
            }
            json j = policy;
            const auto id = bdt_policies.create(j);
            bdt_create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kBdtPolicyControlApiRoot) + "/bdtpolicies/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kBdtPolicyControlApiRoot) + "/bdtpolicies/{bdtPolicyId}",
                     [&bdt_policies](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("bdtPolicyId");
                         auto policy = bdt_policies.get(id);
                         if (!policy.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No BDT policy " + id, "BDT_POLICY_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, policy->dump());
                     });

    server.add_route("PATCH",
                     std::string(kBdtPolicyControlApiRoot) + "/bdtpolicies/{bdtPolicyId}",
                     [&bdt_policies, &bdt_update_counter, &background_data, &no_policy](
                         const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("bdtPolicyId");
                         auto stored = bdt_policies.get(id);
                         if (!stored.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No BDT policy " + id, "BDT_POLICY_NOT_FOUND");
                         }
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::PatchBdtPolicy>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         auto policy = stored->get<sbi_gen::BdtPolicy>();
                         if (body->bdtReqData.has_value() && policy.bdtReqData.has_value()) {
                             if (body->bdtReqData->warnNotifReq.has_value()) {
                                 policy.bdtReqData->warnNotifReq = body->bdtReqData->warnNotifReq;
                             }
                             if (body->bdtReqData->energyInd.has_value()) {
                                 policy.bdtReqData->energyInd = body->bdtReqData->energyInd;
                             }
                             if (body->bdtReqData->notifUri.has_value()) {
                                 policy.bdtReqData->notifUri = body->bdtReqData->notifUri;
                             }
                         }
                         if (body->bdtPolData.has_value()) {
                             const auto chosen =
                                 background_data.select(policy, body->bdtPolData->selTransPolicyId);
                             if (!chosen) {
                                 return no_policy(chosen.error());
                             }
                         }
                         json j = policy;
                         bdt_policies.put(id, j);
                         bdt_update_counter->Add(1);
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    server.add_route("DELETE",
                     std::string(kBdtPolicyControlApiRoot) + "/bdtpolicies/{bdtPolicyId}",
                     [&bdt_policies, &bdt_delete_counter](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("bdtPolicyId");
                         if (!bdt_policies.remove(id)) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No BDT policy " + id, "BDT_POLICY_NOT_FOUND");
                         }
                         bdt_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle,
                               pcf_instance_id,
                               nrf_base_url,
                               profile_ipv4,
                               port,
                               inter_plmn_fqdn,
                               v2x_enabled);

    // N24 (ADR-0918): another network may use the UE policies of its own associations, no more.
    server.set_interceptor([&networks, &updp_store](
                               const auto& req, const std::string& route, const auto& next) {
        const auto network = networks.sent_by_network(req);
        const auto policies = std::string(kUePolicyApiRoot) + "/policies";
        if (network.empty() || route.starts_with(std::string(pcf::updp::kNotifyRoot) + "/home/")) {
            return next(req);
        }
        const auto plmn_id = sbi_core::roaming::plmn_of_network_id(network);
        if (!plmn_id.has_value() || networks.partner(*plmn_id) == nullptr ||
            !route.starts_with(policies)) {
            return sbi_core::http2::problem_response(
                403, "Forbidden", "not for network " + network, std::nullopt);
        }
        if (const auto id = req.path_params.find("polAssoId"); id != req.path_params.end()) {
            const auto association = updp_store.get(id->second);
            if (!association.has_value() || association->visited_network != network) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No UE policy association " + id->second,
                                                         "POLICY_ASSOCIATION_NOT_FOUND");
            }
        }
        return next(req);
    });

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("pcf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("pcf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
