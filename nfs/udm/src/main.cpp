// nfs/udm: UDM (Unified Data Management), Nudm_UECM + Nudm_SDM + (this turn) Nudm_UEAU surfaces.
// Source: specs/5G_APIs-REL-19/TS29503_Nudm_UECM.yaml, TS29503_Nudm_SDM.yaml,
// TS29503_Nudm_UEAU.yaml (commit bca84b60a37773133bcae97e5c6c0d10a93b47b6). Phase 2's fourth NF
// (PROMPT.md/CLAUDE.md order: NRF -> AMF -> SMF -> UDM -> UDR -> AUSF -> PCF); Nudm_UEAU was
// deliberately deferred out of UDM's own turn (see ADR-0023's rejected alternative) until AUSF's
// turn actually needed it -- this is that turn, extending an already-committed NF rather than a
// second full NF in one turn, matching the precedent ADR-0023 set for this.
//
// In scope, agreed with the user before implementation:
// Nudm_UECM -- 3GppRegistration, Update3GppRegistration, Get3GppRegistration, deregAMF (the AMF
// 3GPP-access registration group), GetSmfRegistration, Registration, RetrieveSmfRegistration,
// UpdateSmfRegistration, SmfDeregistration (the SMF registration group).
// Nudm_SDM -- GetAmData, GetSmfSelData, GetSmData, Subscribe, Unsubscribe.
// Nudm_UEAU -- GenerateAuthData (5G-AKA and EAP-AKA' authentication vector generation, real
// Milenage + TS 33.501 Annex A key derivation via libs/aka-crypto, see ADR-0026), ConfirmAuth,
// DeleteAuth, and (gap-closure, docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0091)
// GenerateProseAV -- real TS 33.503 5G ProSe authentication vector generation, structurally the
// same EAP-AKA' Milenage path as GenerateAuthData's own EAP-AKA' branch (real, deliberate code
// reuse, not a parallel implementation).
//
// STALE-COMMENT CORRECTION (ADR-0251). This header used to read "Deliberately deferred, not
// dropped: Nudm_EE, Nudm_MT, Nudm_NIDDAU, Nudm_PP, Nudm_RSDS, Nudm_SSAU, Nudm_UEID ...; SDM's
// remaining ~25 GET operations (... GetSupiOrGpsi, Sor/Upu Ack ...)". Every one of those was
// subsequently implemented -- and this file's own sections below already document them, so the
// comment contradicted the code beneath it. Closed by ADR-0082 (Nudm_EE), ADR-0230/0232/0233
// (SDM groups C1/C2 + Modify), ADR-0234 (SOR/UPU acks), ADR-0235 (shared-data family), ADR-0236
// (GetSupiOrGpsi/GetMultipleIdentifiers, at the real YAML paths /{ueId}/id-translation-result and
// /multiple-identifiers -- NOT paths guessed from the operation names), and ADR-0237 (Nudm_PP's
// 11 ops). Nudm_MT/Nudm_NIDDAU/Nudm_RSDS/Nudm_SSAU/Nudm_UEID are documented as real below.
//
// Genuinely still deferred, verified against the YAML rather than carried over on faith: UECM's
// non-3GPP-AMF, SMSF (3GPP and non-3GPP), IP-SM-GW and NWDAF registration groups; UEAU's
// GetRgAuthData, GenerateAv (EPS/IMS/HSS) and GenerateGbaAv -- out of this build's Tier-1 5G-AKA
// scope (5G-RG, EPS/IMS-AKA interworking and GBA are separate concerns).
//
// UPDATE (ADR-0069, gap-closure Tier 1b): GetAmData/GetSmfSelData/GetSmData now make real
// Nudr_DataRepository GET calls against UDR's own real provisioned-data group (added the same
// turn, see nfs/udr/src/main.cpp), replacing the permanently-empty stub this comment used to
// describe. A SUPI genuinely not seeded in UDR now correctly 404s instead of always returning a
// schema-valid empty body. Real, disclosed narrowing: UDR's provisioned-data group is itself
// GET-only per spec (no create/update operation exists at all) and seeded with fixed test data at
// UDR startup, same real-data-source reasoning as this file's own Nudm_UEAU
// AuthenticationSubscriptionStore already used -- so this is real cross-NF wiring against real
// persisted data, not yet a live OSS/BSS provisioning path. UECM's registration operations remain
// real bookkeeping (an AMF or SMF really did register), unaffected by this change.
//
// UPDATE (ADR-0202, gap-closure task #161): 5 more Nudm_* services, previously deliberately
// deferred above, are now real Tier-A closures:
// - Nudm_MT (api root /nudm-mt/v1): QueryUeInfo and ProvideLocationInfo, both real-existence-
//   checked via the same fetch_from_udr helper GetAmData etc. already use (a real UDR am-data
//   probe as the existence signal -- no dedicated new store needed), then an honestly-empty
//   UeInfo_Nudm_MT{}/LocationInfoResult{} 200 -- no real VoPS/5G-SRVCC/location data exists in
//   this build to populate either from.
// - Nudm_NIDDAU (api root /nudm-niddau/v1): AuthorizeNiddData, real structural validation of
//   AuthorizationInfo's required snssai/dnn/mtcProviderInformation/authUpdateCallbackUri, then a
//   real, disclosed 501 -- no real MTC-provider/NIDD authorization policy data exists anywhere in
//   this build to authorize against.
// - Nudm_RSDS (api root /nudm-rsds/v1): ReportSMDeliveryStatus, real structural validation of
//   SmDeliveryStatus's required gpsi/smStatusReport, then a real 204 ack -- disclosed: no real SMS
//   routing/retry logic exists to act on the report.
// - Nudm_SSAU (api root /nudm-ssau/v1): ServiceSpecificAuthorization real structural validation
//   then a real, disclosed 501 (no real service-specific authorization policy data exists for
//   AF_GUIDANCE_FOR_URSP/AF_REQUESTED_QOS/AF_PROVISION_N3GPP_DEV_ID_INFO); real name collision
//   found and fixed as part of wiring this in -- TS29503_Nudm_SSAU.yaml's own
//   ServiceSpecificAuthorizationInfo collided with TS29505_Subscription_Data.yaml's
//   already-existing, unrelated same-named UDR schema, disambiguated by the codegen to
//   ServiceSpecificAuthorizationInfo_Nudm_SSAU / ServiceSpecificAuthorizationInfo_Subscription_Data
//   respectively -- nfs/udr/src/main.cpp's own pre-existing reference to the bare name updated to
//   the new disambiguated one, a real, necessary fix, not a functional change to UDR's own
//   behavior. ServiceSpecificAuthorizationRemoval real structural validation of the required
//   authId, then a real 404 -- since ServiceSpecificAuthorization itself never issues a real
//   authId (it always 501s), no removal target can ever exist to match one.
// - Nudm_UEID (api root /nudm-ueid/v1): Deconceal -- NOT a stub. Reuses this file's own existing,
//   udm::SuciOpener (the same TS 33.501 Annex C ECIES Profile A/B SUCI
//   de-concealment already exercised internally by GenerateAuthData/GenerateProseAV above,
//   ADR-0037/Tier 1c) to implement a real, working Deconceal operation -- real 200 with the
//   genuine deconcealed SUPI on success, real 400 on a malformed/unsupported/MAC-verification-
//   failed SUCI (same real error shape GenerateAuthData's own SUCI path already uses). Same
//   disclosed scope narrowing as the existing helper: only the IMSI-type (supiType "0") SUCI form
//   is supported, not the NAI/GCI/GLI form.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/datetime.hpp"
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
#include "sbi_core/problem_details.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/store_quota.hpp"
#include "sbi_core/subscription_expiry.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <optional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <stop_token>
#include <string_view>
#include <thread>
#include <variant>

#include "TS26510_CommonData_grp.hpp"
#include "TS29503_Nudm_MT.hpp"
#include "TS29503_Nudm_RSDS.hpp"
#include "TS29503_Nudm_SSAU.hpp"
#include "TS29503_Nudm_UEAU_grp.hpp"
#include "TS29503_Nudm_UEID.hpp"
#include "af_identifiers.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"
#include "aka_crypto/milenage.hpp"
#include "deregistration_notice.hpp"
#include "li_poi.hpp"
#include "map_client.hpp"
#include "map_server.hpp"
#include "session_events.hpp"
#include "sms_way.hpp"
#include "stores.hpp"
#include "suci.hpp"
#include "tbcd_core/tbcd.hpp"
#include "udr_auth_source.hpp"

// docs/DECISIONS.md ADR-0077 -- no hardcoded deployment literal in source.
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"

namespace {

// ADR-0570: the sbi_core server percent-decodes path parameters (ADR-0549), so a value taken
// from this UDM's request path or query is re-encoded before it goes into a UDR URI. Without it
// an encoded '/' in a ueId would become a real '/' one hop later and address another UDR
// resource.
std::string seg(std::string_view value) {
    return sbi_core::uri::encode_path_segment(value);
}

// A SUPI (TS 23.003 2.2A: imsi-, nai-, gci-, gli-) as opposed to a GPSI (msisdn-, extid-).
bool is_supi_shaped(std::string_view ue_id) {
    return ue_id.starts_with("imsi-") || ue_id.starts_with("nai-") || ue_id.starts_with("gci-") ||
           ue_id.starts_with("gli-");
}

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/udm/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/udm/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "UDM";
constexpr const char* kUecmApiRoot = "/nudm-uecm/v1";
constexpr const char* kSdmApiRoot = "/nudm-sdm/v2";
constexpr const char* kUeauApiRoot = "/nudm-ueau/v1";
// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #105, ADR-0082).
constexpr const char* kEeApiRoot = "/nudm-ee/v1";
constexpr const char* kPpApiRoot = "/nudm-pp/v1";
constexpr const char* kUdrApiRoot = "/nudr-dr/v2";
// TS29503_Nudm_MT/NIDDAU/RSDS/SSAU/UEID.yaml own real api roots (ADR-0202), confirmed via each
// YAML's own `servers:` block.
constexpr const char* kMtApiRoot = "/nudm-mt/v1";
constexpr const char* kNiddauApiRoot = "/nudm-niddau/v1";
constexpr const char* kRsdsApiRoot = "/nudm-rsds/v1";
constexpr const char* kSsauApiRoot = "/nudm-ssau/v1";
constexpr const char* kUeidApiRoot = "/nudm-ueid/v1";
// This project's own real lab PLMN, mcc=999/mnc=70 (ADR-0016), in the real VarPlmnId string
// format (mcc+mnc concatenated, TS29505_Subscription_Data.yaml). Used as the real UDR
// servingPlmnId path segment when the caller's own `plmn-id` query parameter is absent (that
// query param is genuinely OPTIONAL per TS29503_Nudm_SDM.yaml -- not required, checked not
// assumed) -- a real, disclosed single-PLMN-lab simplification, not a fabricated value.
constexpr const char* kDefaultServingPlmnId = "99970";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Real `plmn-id` query param handling (TS29503_Nudm_SDM.yaml: optional, `content:
// application/json` PlmnIdNid) -- ADR-0069, gap-closure Tier 1b. Builds the real UDR VarPlmnId
// path segment (mcc+mnc concatenated) from a parsed PlmnIdNid if the caller supplied one, else
// falls back to kDefaultServingPlmnId.
std::string resolve_serving_plmn_id(const sbi_core::http2::Request& req) {
    auto it = req.query_params.find("plmn-id");
    if (it == req.query_params.end()) {
        return kDefaultServingPlmnId;
    }
    try {
        const auto plmn = nlohmann::json::parse(it->second).get<sbi_gen::PlmnIdNid>();
        return plmn.mcc + plmn.mnc;
    } catch (const nlohmann::json::exception&) {
        return kDefaultServingPlmnId; // malformed plmn-id -- real, disclosed fallback, not a 400
    }
}

// ADR-0908: a SUPI in NAI format this core can carry: other NFs put it into URIs and queries as it
// is, so one with a delimiter is refused here, where every SUPI passes first.
bool is_usable_nai(std::string_view supi) {
    return supi.size() <= 253 && supi.starts_with("nai-") && std::ranges::count(supi, '@') == 1 &&
           std::ranges::all_of(supi, [](char c) {
               return std::isalnum(static_cast<unsigned char>(c)) != 0 ||
                      std::string_view("@.-_+=!~").contains(c);
           });
}

// TS 23.003 2.2B: an anonymous SUPI has the username "anonymous" or none.
bool is_anonymous_nai(std::string_view supi) {
    return supi.starts_with("nai-anonymous@") || supi.starts_with("nai-@");
}

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/amf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019). The thread is a
// std::jthread that main() stops and joins before it returns, as the UDR's (ADR-0757): detached, it
// could still be inside OpenSSL while the exit handlers freed OpenSSL's locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& udm_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/udm/cert.pem",
        .key_path = CERTS_DIR "/udm/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", udm_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", udm_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    // Every service with routes here (the NRF grants a token only for a service in the list), with
    // info.version of its YAML (ADR-0883): the TSCTSF and an SCP find the UDM by it (ADR-0902).
    using Service = std::array<const char*, 3>;
    for (const auto& [name, version, full] : {Service{"nudm-uecm", "v1", "1.4.1"},
                                              Service{"nudm-sdm", "v2", "2.4.1"},
                                              Service{"nudm-ueau", "v1", "1.4.0"},
                                              Service{"nudm-ee", "v1", "1.4.0"},
                                              Service{"nudm-pp", "v1", "1.4.1"},
                                              Service{"nudm-mt", "v1", "1.3.0"},
                                              Service{"nudm-niddau", "v1", "1.3.0"},
                                              Service{"nudm-rsds", "v1", "1.3.0"},
                                              Service{"nudm-ssau", "v1", "1.2.0"},
                                              Service{"nudm-ueid", "v1", "1.1.0"}}) {
        profile["nfServices"].push_back(
            sbi_core::nrf::service_entry(name, version, full, profile_ipv4, port));
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + udm_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();

        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("udm: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("udm: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = udm_instance_id,
                                   .profile = profile,
                                   .log_name = "udm",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// ADR-0293 (P4.5 stage 5b completion): UDM's MAP client had existed since ADR-0061 and NOTHING
// EVER CALLED IT -- `grep map_client nfs/udm/src/main.cpp` returned nothing. The HLR-side
// capability was real and unreachable, which by this project's own standard ("a server with no
// consumer is not done") meant MAP was not done.
//
// The trigger, stated precisely because it is a LOCAL choice and not a spec mandate: TS 29.002's
// own sequence has the HLR send insertSubscriberData to a VLR in response to that VLR's MAP
// updateLocation. This project has no MAP LISTENER, so no updateLocation can arrive -- building one
// is a separate increment (it needs the server side of the same stack CHF's CAP listener already
// proves is possible). What this project does have is the 5G analogue of the same event: an AMF
// registering a UE with UDM over Nudm_UECM. So that is the trigger, and a real deployment doing
// 2G/3G interworking would replace it with the updateLocation path rather than add to it.
//
// Runs on a detached thread on purpose: send_insert_subscriber_data opens an SCTP association and
// waits for a MAP response. Blocking the UECM 201 on a legacy peer's round trip would make 5G
// registration latency hostage to an SS7 node.
// ADR-0296: the deregistration counterpart. Same detached-thread, log-don't-propagate discipline
// as the push below, and for the same reason: a legacy VLR being slow or down must not make a 5G
// deregistration fail or hang.
void cancel_location_at_vlr(const std::string& vlr_address,
                            std::uint16_t vlr_port,
                            const std::string& ue_id,
                            const std::string& dereg_reason) {
    if (vlr_address.empty()) {
        return;
    }
    constexpr std::string_view kImsiPrefix = "imsi-";
    if (ue_id.rfind(kImsiPrefix, 0) != 0) {
        return;
    }
    const std::string digits = ue_id.substr(kImsiPrefix.size());

    std::thread([vlr_address, vlr_port, digits, dereg_reason] {
        map_core::CancelLocationArg arg{};
        arg.imsi = tbcd_core::encode_tbcd(digits);
        // cancellationType is OPTIONAL in the real ASN.1, and it is sent ONLY for the one
        // deregReason whose correspondence is a name identity rather than a judgement call:
        // TS 29.503's `SUBSCRIPTION_WITHDRAWN` and TS 29.002's `subscriptionWithdraw`. No
        // 3GPP specification maps the other six deregReason values onto a cancellationType --
        // that mapping would be interworking policy, and inventing one here would put a wrong
        // fact on the wire silently (telling a VLR "the subscriber moved" when it did not, or
        // the reverse). Omitting the optional field claims nothing and is genuinely valid.
        if (dereg_reason == "SUBSCRIPTION_WITHDRAWN") {
            arg.cancellation_type = map_core::CancellationType::kSubscriptionWithdraw;
        }
        if (udm::send_cancel_location(vlr_address, vlr_port, arg)) {
            spdlog::info("udm: MAP cancelLocation accepted by VLR {}:{} for imsi-{}",
                         vlr_address,
                         vlr_port,
                         digits);
        } else {
            spdlog::warn("udm: MAP cancelLocation to VLR {}:{} failed for imsi-{} -- the 5G "
                         "deregistration itself is unaffected",
                         vlr_address,
                         vlr_port,
                         digits);
        }
    }).detach();
}

void push_subscriber_data_to_vlr(const std::string& vlr_address,
                                 std::uint16_t vlr_port,
                                 const std::string& ue_id) {
    if (vlr_address.empty()) {
        return;
    }
    // ueId arrives as "imsi-<digits>"; MAP carries the IMSI as TBCD (TS 23.003 §2.2).
    constexpr std::string_view kImsiPrefix = "imsi-";
    if (ue_id.rfind(kImsiPrefix, 0) != 0) {
        return; // an SUPI that is not an IMSI has no MAP identity to send
    }
    const std::string digits = ue_id.substr(kImsiPrefix.size());

    std::thread([vlr_address, vlr_port, digits] {
        map_core::InsertSubscriberDataArg arg{};
        arg.imsi = tbcd_core::encode_tbcd(digits);
        if (udm::send_insert_subscriber_data(vlr_address, vlr_port, arg)) {
            spdlog::info("udm: MAP insertSubscriberData accepted by VLR {}:{} for imsi-{}",
                         vlr_address,
                         vlr_port,
                         digits);
        } else {
            spdlog::warn("udm: MAP insertSubscriberData to VLR {}:{} failed for imsi-{} -- the 5G "
                         "registration itself is unaffected",
                         vlr_address,
                         vlr_port,
                         digits);
        }
    }).detach();
}

// ADR-0383: maps a UDR auth-data failure onto the Nudm_UEAU responses the YAML documents for the
// vector-generation operations (404, 500, 502, 503 are all listed; no cause value is invented).
// ADR-0602: a UDR 503/429 is 502 INBOUND_SERVER_ERROR per TS 29.500 6.4.2.1.
sbi_core::http2::Response auth_data_problem(udm::AuthDataError err, const std::string& supi) {
    switch (err) {
        case udm::AuthDataError::NotFound:
            return sbi_core::http2::problem_response(
                404, "Not Found", "No authentication subscription for " + supi, "USER_NOT_FOUND");
        case udm::AuthDataError::Invalid:
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "Authentication subscription for " + supi +
                                                         " is not usable for AKA",
                                                     "SYSTEM_FAILURE");
        case udm::AuthDataError::UdrOverloaded:
            return sbi_core::http2::problem_response(
                502,
                "Bad Gateway",
                "Authentication data repository (UDR) answered 503 or 429",
                "INBOUND_SERVER_ERROR");
        case udm::AuthDataError::Unavailable:
            break;
    }
    return sbi_core::http2::problem_response(503,
                                             "Service Unavailable",
                                             "Authentication data repository (UDR) unavailable",
                                             std::nullopt);
}

// SQN resynchronisation (TS 33.102 6.3.3, ADR-0037) for whoever forwards the AUTS of a UE: the AUSF
// or the GBA BSF. An answer only when it failed.
template <typename Info>
std::optional<sbi_core::http2::Response> resynchronise(
    udm::UdrAuthSubscriptionSource& auth_subscriptions, const Info& info, const std::string& supi) {
    if (!info.has_value()) {
        return std::nullopt;
    }
    const auto rand = aka_crypto::from_hex<16>(info->rand);
    const auto auts = aka_crypto::from_hex<14>(info->auts);
    if (!rand.has_value() || !auts.has_value()) {
        return sbi_core::http2::problem_response(
            400,
            "Bad Request",
            "resynchronizationInfo.rand/auts are not valid hex",
            "UNSPECIFIED_MSG_FAILURE");
    }
    const auto done = auth_subscriptions.resync_sqn(supi, *rand, *auts);
    if (!done.has_value()) {
        return auth_data_problem(done.error(), supi);
    }
    if (!*done) {
        return sbi_core::http2::problem_response(
            400,
            "Bad Request",
            "resynchronizationInfo.auts failed to verify for " + supi +
                " -- wrong subscriber key material, tampered, or the RAND doesn't match the "
                "AuthenticationRequest the UE is responding to",
            "UNSPECIFIED_MSG_FAILURE");
    }
    return std::nullopt;
}

// ADR-0535 (REVIEW-5ae0ef1 SUS-02): a create refused because the store is at its configured bound.
// TS 29.503 defines no cause for it (its only creation refusal, CREATION_NOT_ALLOWED, is for 5G VN
// groups), so TS 29.500 Table 5.2.7.2-1's INSUFFICIENT_RESOURCES.
sbi_core::http2::Response store_full(const std::string& what) {
    return sbi_core::http2::problem_response(500,
                                             "Internal Server Error",
                                             what + ": this UDM's store limit is reached",
                                             "INSUFFICIENT_RESOURCES");
}

// ADR-0896: the answer to an AMF whose change of a registration was not made; none when it was.
std::optional<sbi_core::http2::Response> refused_patch(udm::AmfRegistrationStore::Change change,
                                                       const std::string& access,
                                                       const std::string& ue_id) {
    using Change = udm::AmfRegistrationStore::Change;
    switch (change) {
        case Change::Done:
            return std::nullopt;
        case Change::NotRegistered:
            return sbi_core::http2::problem_response(404,
                                                     "Not Found",
                                                     "No AMF " + access +
                                                         "-access registration for ueId " + ue_id,
                                                     "CONTEXT_NOT_FOUND");
        case Change::OtherAmf:
            break;
    }
    return sbi_core::http2::problem_response(
        403, "Forbidden", "Another AMF is registered for ueId " + ue_id, "INVALID_GUAMI");
}

// ADR-0535: TS 29.503 6.1.6.2.3 / 6.4.6.2.6 -- the UDM confirms the expiry a subscribe request
// proposes. Shared with the UDR since ADR-0564.
using sbi_core::confirm_expiry_in;

// The expiry member each subscribe and modify below hands to confirm_expiry_in: `expires` of
// SdmSubscription and SharedDataSubscription (TS29503_Nudm_SDM.yaml), `reportingOptions/expiry` of
// EeSubscription (TS29503_Nudm_EE.yaml).
const json::json_pointer& sdm_expires_at() {
    static const json::json_pointer at("/expires");
    return at;
}
const json::json_pointer& ee_expiry_at() {
    static const json::json_pointer at("/reportingOptions/expiry");
    return at;
}

// TS 29.500 Table 5.2.7.2-1: an optional IE (the expiry) with an incorrect value. NOTE 1
// (ADR-0614): invalidParams names the member `at` that confirm_expiry_in refused, as a JSON
// Pointer. On a modify that is the member of the patched resource; the patch operation that wrote
// it is not known here (the whole patch is applied before the expiry is confirmed), so the reason
// does not name one.
sbi_core::http2::Response expiry_problem(const std::invalid_argument& e,
                                         const json::json_pointer& at) {
    return sbi_core::http2::problem_response(400,
                                             "Bad Request",
                                             e.what(),
                                             "OPTIONAL_IE_INCORRECT",
                                             {sbi_core::invalid_body_ie(at, e.what())});
}

// TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0614): the {supiOrSuci} path variable could not be
// de-concealed. The cause stays MANDATORY_IE_INCORRECT, as before this ADR.
sbi_core::http2::Response suci_not_deconcealed(const std::string& raw_supi_or_suci) {
    return sbi_core::http2::problem_response(
        400,
        "Bad Request",
        "Could not de-conceal SUCI " + raw_supi_or_suci +
            " (malformed, unsupported protection scheme, or MAC verification failed)",
        "MANDATORY_IE_INCORRECT",
        {sbi_core::invalid_path_variable("supiOrSuci", "could not be de-concealed")});
}

// ADR-0876: this UDM's own route for the UDR's onDataChange callback.
constexpr const char* kDataChangeCallback = "/nudm-callback/v1/data-change";

// ADR-0876: one Nudr subscription for the provisioned data of all subscribers (TS29505
// SubscriptionDataSubscriptions without a ueId, on the collection). A new one replaces it at half
// its lifetime; the earlier one is then deleted.
void run_udr_subscription(const std::stop_token& stop,
                          sbi_core::http2::Client& udr_client,
                          sbi_core::OAuth2Client& udr_oauth,
                          const std::string& udr_base_url,
                          const std::string& self_base_url,
                          std::chrono::seconds lifetime) {
    const std::string collection = udr_base_url + kUdrApiRoot + "/subscription-data/subs-to-notify";
    std::string current; // the resource, as the UDR named it
    while (!stop.stop_requested()) {
        const auto token = udr_oauth.get_bearer_token();
        std::string problem = token.has_value() ? "" : token.error();
        if (token.has_value()) {
            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            req.url = collection;
            req.headers.emplace("content-type", "application/json");
            req.headers.emplace("authorization", "Bearer " + *token);
            req.body = json{{"callbackReference", self_base_url + kDataChangeCallback},
                            {"monitoredResourceUris",
                             json::array({udr_base_url + kUdrApiRoot + "/subscription-data"})},
                            {"expiry",
                             sbi_core::format_rfc3339(std::chrono::system_clock::now() + lifetime)}}
                           .dump();
            const auto resp = udr_client.send(req);
            if (resp.has_value() && resp->status == 201) {
                const auto location = resp->headers.find("location");
                const auto path = location == resp->headers.end() ? "" : location->second;
                if (!current.empty()) {
                    sbi_core::http2::ClientRequest gone;
                    gone.method = "DELETE";
                    gone.url = collection + current.substr(current.rfind('/'));
                    gone.headers.emplace("authorization", "Bearer " + *token);
                    (void)udr_client.send(gone); // it also ends by itself, at its expiry
                }
                current = path;
                spdlog::info("udm: the UDR tells this UDM about changed subscriber data");
                if (!sbi_core::nrf::sleep_unless_stopped(stop, lifetime / 2)) {
                    return;
                }
                continue;
            }
            problem = resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error();
        }
        spdlog::warn("udm: no data change subscription at the UDR yet ({}), retrying", problem);
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(2))) {
            return;
        }
    }
}

// ADR-0901, ADR-1064: ends the subscriptions of an ee-subscription at the SMFs and the AMFs.
void end_at_nfs(sbi_core::http2::Client& client, const std::vector<std::string>& subscriptions) {
    for (const auto& url : subscriptions) {
        sbi_core::http2::ClientRequest req;
        req.method = "DELETE";
        req.url = url;
        if (const auto resp = client.send(req);
            !resp || (resp->status >= 300 && resp->status != 404)) {
            spdlog::warn("udm: event subscription {} not ended", url);
        }
    }
}

} // namespace

int main() {
    const auto config = nf_config::load("udm", CONFIG_DIR);
    // ADR-1017: opens the SUCIs of the phones with the home network's private keys.
    const udm::SuciOpener sidf(config.value("suci", nlohmann::json::object()), CERTS_DIR);
    const udm::AfIdentifiers af_identifiers(
        config.value("af_identifiers", nlohmann::json::object()),
        CERTS_DIR); // ADR-1063
    // ADR-0293: the legacy VLR/MSC peer UDM pushes subscriber data to over MAP. Absent = disabled,
    // which is the default: a 5G-only deployment has no VLR.
    const auto vlr_peer_address =
        nf_config::require<std::string>(config, "vlr_peer_address", "UDM_VLR_PEER_ADDRESS");
    const auto vlr_peer_port =
        nf_config::require<std::uint16_t>(config, "vlr_peer_port", "UDM_VLR_PEER_PORT");
    if (!vlr_peer_address.empty()) {
        spdlog::info("udm: MAP insertSubscriberData enabled towards VLR {}:{}",
                     vlr_peer_address,
                     vlr_peer_port);
    }
    // ADR-0299: UDM's MAP SERVER (HLR role) -- 0 means disabled, which is the default. A 5G-only
    // deployment has no VLR sending updateLocation, exactly as it has none to receive
    // insertSubscriberData.
    const auto map_server_port =
        nf_config::require<std::uint16_t>(config, "map_server_port", "UDM_MAP_SERVER_PORT");
    const auto hlr_number_digits =
        nf_config::require<std::string>(config, "hlr_number", "UDM_HLR_NUMBER");
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base_url =
        nf_config::require<std::string>(config, "nrf_base_url", "UDM_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "udm",
        nf_config::require<std::string>(config, "advertised_ipv4", "UDM_ADVERTISED_IPV4"),
        nrf_base_url);
    const auto udr_base_url =
        nf_config::require<std::string>(config, "udr_base_url", "UDM_UDR_BASE_URL");
    // ADR-0876: where the UDR sends its data change notifications.
    const auto self_base_url =
        nf_config::require<std::string>(config, "self_base_url", "UDM_SELF_BASE_URL");
    // ADR-0535 (REVIEW-5ae0ef1 SUS-02): bounds on every in-memory store, and the longest
    // subscription lifetime this UDM confirms -- operator configuration, not code.
    const sbi_core::StoreLimits store_limits{
        .max_entries =
            nf_config::require<std::size_t>(config, "store_max_entries", "UDM_STORE_MAX_ENTRIES"),
        .max_per_consumer = nf_config::require<std::size_t>(
            config, "store_max_entries_per_consumer", "UDM_STORE_MAX_ENTRIES_PER_CONSUMER"),
    };
    const std::chrono::seconds subscription_max_lifetime{nf_config::require<std::int64_t>(
        config, "subscription_max_lifetime_seconds", "UDM_SUBSCRIPTION_MAX_LIFETIME_SECONDS")};
    const std::chrono::seconds store_sweep_interval{nf_config::require<std::int64_t>(
        config, "store_sweep_interval_seconds", "UDM_STORE_SWEEP_INTERVAL_SECONDS")};
    if (subscription_max_lifetime.count() <= 0 || store_sweep_interval.count() <= 0) {
        nf_config::fatal("udm: subscription_max_lifetime_seconds and store_sweep_interval_seconds "
                         "must be positive");
    }

    sbi_core::init_logging("udm");
    sbi_core::init_tracing("udm");
    sbi_core::init_metrics(metrics_bind_address);

    const std::string udm_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("udm: starting, nfInstanceId={}", udm_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/udm/cert.pem",
        .key_path = CERTS_DIR "/udm/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // ADR-1111: what this function knows is there after a restart.
    nf_config::NfState state(
        nf_config::state_valkey(config, "UDM", "udm"),
        nf_config::optional<std::string>(config, "state_name", "UDM_STATE_NAME").value_or("udm"));
    udm::AmfRegistrationStore amf_registrations{store_limits, state.map("amf-registrations")};
    // ADR-0896: tells an AMF that it no longer serves a UE.
    const auto notice_settings =
        udm::parse_deregistration_notice(config.value("amf_deregistration_notice", json::object()));
    if (!notice_settings.has_value()) {
        nf_config::fatal("udm: amf_deregistration_notice: " + notice_settings.error());
    }
    udm::DeregistrationNotice deregistration_notice(*notice_settings,
                                                    sbi_core::http2::TlsConfig{
                                                        .cert_path = CERTS_DIR "/udm/cert.pem",
                                                        .key_path = CERTS_DIR "/udm/key.pem",
                                                        .ca_path = CERTS_DIR "/ca/ca.crt",
                                                    });
    // ADR-0497: this UDM's home PLMNs, for the ROAMING_STATUS report (roaming = serving PLMN not
    // among them).
    const json home_plmns = config.value("home_plmns", json::array());

    // LI IRI-POI (ADR-0475), disabled unless config/udm.json's li_poi.enabled is true. Declared
    // early (before the route handlers below, which capture it by reference) but constructed
    // later in this function, once fetch_from_udr exists -- route handlers never run until
    // server.start() at the very end, long after this unique_ptr is actually populated. nullptr
    // keeps the UDM's behaviour unchanged, same convention as every other POI in this project.
    std::unique_ptr<udm::UdmLiPoi> li_poi;

    // Started after the store it serves from, torn down before it (declaration order), so no
    // association can be answering out of a store that is already gone.
    std::optional<udm::MapServer> map_server;
    if (map_server_port != 0) {
        map_server.emplace(
            map_server_port, tbcd_core::encode_tbcd(hlr_number_digits), amf_registrations);
        spdlog::info("udm: MAP server (HLR role) listening on sctp://0.0.0.0:{}, hlrNumber={}",
                     map_server_port,
                     hlr_number_digits);
    }
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0215).
    udm::RoamingInfoUpdateStore roaming_info_updates{store_limits,
                                                     state.map("roaming-info-updates")};
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0216).
    udm::AmfNon3GppRegistrationStore amf_non3gpp_registrations{
        store_limits, state.map("amf-non3gpp-registrations")};
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0217).
    udm::SmsfRegistrationStore smsf_3gpp_registrations{store_limits,
                                                       state.map("smsf-3gpp-registrations")};
    udm::SmsfRegistrationStore smsf_non3gpp_registrations{store_limits,
                                                          state.map("smsf-non3gpp-registrations")};
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0218).
    udm::IpSmGwRegistrationStore ip_sm_gw_registrations{store_limits,
                                                        state.map("ip-sm-gw-registrations")};
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0219).
    udm::NwdafRegistrationStore nwdaf_registrations{store_limits, state.map("nwdaf-registrations")};
    udm::SmfRegistrationStore smf_registrations{store_limits, state.map("smf-registrations")};
    udm::SdmSubscriptionStore sdm_subscriptions{
        store_limits, state.map("sdm-subscriptions"), state.first_id()};
    udm::SharedDataSubscriptionStore shared_data_subscriptions{
        store_limits, state.map("shared-data-subscriptions"), state.first_id()};
    udm::AuthEventStore auth_events{store_limits, state.map("auth-events"), state.first_id()};
    udm::EeSubscriptionStore ee_subscriptions{
        store_limits, state.map("ee-subscriptions"), state.first_id()};
    udm::PpDataStore pp_data{store_limits, state.map("pp-data")};
    // ADR-0535: drops subscriptions once their confirmed expiry has passed (TS 29.503 5.5.2.2.2:
    // the subscription then "becomes invalid"). Declared after the stores, so it stops first.
    std::jthread expiry_sweeper(
        [&sdm_subscriptions, &shared_data_subscriptions, &ee_subscriptions, store_sweep_interval](
            const std::stop_token& stop) {
            std::mutex mutex;
            std::condition_variable_any wake;
            std::unique_lock lock(mutex);
            while (!wake.wait_for(lock, stop, store_sweep_interval, [] { return false; }) &&
                   !stop.stop_requested()) {
                const auto now = udm::Clock::now();
                const auto removed = sdm_subscriptions.remove_expired(now) +
                                     shared_data_subscriptions.remove_expired(now) +
                                     ee_subscriptions.remove_expired(now);
                if (removed > 0) {
                    spdlog::info("udm: removed {} expired subscription(s)", removed);
                }
            }
        });

    // UDM's own client identity + token source for calling UDR (ADR-0069, gap-closure Tier 1b) --
    // same separate-http2::Client-per-target-NF pattern nfs/ausf/src/main.cpp's own udm_client
    // already established for its AUSF->UDM call.
    sbi_core::http2::TlsConfig udr_client_tls{
        .cert_path = CERTS_DIR "/udm/cert.pem",
        .key_path = CERTS_DIR "/udm/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client udr_client(std::move(udr_client_tls));
    sbi_core::OAuth2Client udr_oauth(
        udr_client, nrf_base_url + "/oauth2/token", udm_instance_id, "nudr-dr", "UDR");
    // ADR-0383: authentication data (K/OPc/SQN/AMF/method) is read from and the SQN written back
    // to the UDR over Nudr -- no in-process copy. The TS 35.207 test subscribers that used to be
    // seeded here are seeded in the UDR now (nfs/udr/src/main.cpp).
    const auto sim_key_file = config.value("sim_key_file", std::string{});
    udm::UdrAuthSubscriptionSource auth_subscriptions(
        udr_client,
        udr_oauth,
        udr_base_url,
        sim_key_file.empty() ? std::nullopt
                             : std::optional(aka_crypto::KeyRing::from_file(
                                   (std::filesystem::path(CERTS_DIR) / sim_key_file).string())));

    // ADR-0842: GPSI -> SUPI through the UDR's Identity Data, which TS 29.505 keys by SUPI or GPSI
    // (/subscription-data/{ueId}/identity-data, IdentityData.supiList; ADR-0498). Used by SDM
    // id-translation-result, by UECM SendRoutingInfoForSM (an SMS-GMSC asks with the recipient's
    // GPSI, TS 23.540 5.1.2 step 3) and by an EE subscription for an SMS event made with a GPSI
    // (TS 23.540 5.1.5 step 11). A SUPI is returned as it is. nullopt: the UDR knows no SUPI for
    // it. `udr_failed`, when given, tells that apart from a UDR that did not answer.
    auto resolve_supi = [&udr_client, &udr_oauth, &udr_base_url, &af_identifiers](
                            const std::string& ue_id,
                            bool* udr_failed = nullptr) -> std::optional<std::string> {
        if (is_supi_shaped(ue_id)) {
            return ue_id;
        }
        if (auto supi = af_identifiers.open(ue_id)) {
            return supi;
        }
        auto token = udr_oauth.get_bearer_token();
        sbi_core::http2::ClientRequest q;
        q.method = "GET";
        q.url = udr_base_url + kUdrApiRoot + "/subscription-data/" + seg(ue_id) + "/identity-data";
        if (token) {
            q.headers.emplace("authorization", "Bearer " + *token);
        }
        const auto r = udr_client.send(q);
        if (!r || r->status != 200) {
            if (udr_failed != nullptr) {
                *udr_failed = !r || r->status != 404;
            }
            return std::nullopt;
        }
        const auto ident = json::parse(r->body, nullptr, false);
        if (!ident.is_object() || !ident.contains("supiList") || !ident.at("supiList").is_array() ||
            ident.at("supiList").empty() || !ident.at("supiList").at(0).is_string()) {
            return std::nullopt;
        }
        return ident.at("supiList").at(0).get<std::string>();
    };
    const auto udr_unavailable = [] {
        return sbi_core::http2::problem_response(
            500, "Internal Server Error", "The UDR did not say who this is", "SYSTEM_FAILURE");
    };
    // ADR-0901: the SMFs that report the status of PDU sessions.
    const auto smf_base_urls = config.value("smf_base_urls", std::vector<std::string>{});
    // ADR-1064: the AMFs that report where a phone is. All of them are asked: the phone may move
    // from one to the other, and register later.
    const auto amf_base_urls = config.value("amf_base_urls", std::vector<std::string>{});

    // ADR-0842: Nudm_EE notifications (TS 29.503 eventOccurrenceNotification: a POST of an array
    // of MonitoringReport to the subscription's callbackReference) for UE_REACHABILITY_FOR_SMS
    // and UE_MEMORY_AVAILABLE_FOR_SMS (TS 23.540 5.1.8 steps 2-4). They go out on their own worker
    // so an SMSF's registration answer never waits on the SMS-GMSC. A callback carries no OAuth2
    // token (TS 29.500 6.7.3); the UDM's mTLS identity is its client certificate.
    sbi_core::http2::TlsConfig notify_client_tls{
        .cert_path = CERTS_DIR "/udm/cert.pem",
        .key_path = CERTS_DIR "/udm/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client notify_client(std::move(notify_client_tls));
    // Destroyed (stopped and joined) before notify_client, which it uses.
    boost::asio::thread_pool notify_pool(1);
    auto notify_sms_event =
        [&ee_subscriptions, &notify_client, &notify_pool](const std::string& supi,
                                                          const std::string& event_type,
                                                          const std::string& access_type) {
            for (const auto& [id, entry] : ee_subscriptions.take_for_event(supi, event_type)) {
                const auto callback = entry.data.value("callbackReference", "");
                if (callback.empty()) {
                    continue;
                }
                json reports = json::array();
                for (const auto& [ref, cfg] : entry.data.at("monitoringConfigurations").items()) {
                    if (!cfg.is_object() || cfg.value("eventType", "") != event_type) {
                        continue;
                    }
                    std::int64_t reference_id = 0;
                    try {
                        reference_id = std::stoll(ref);
                    } catch (const std::exception&) {
                        continue; // ReferenceId is a Uint64: a non-numeric key has none
                    }
                    json report{
                        {"referenceId", reference_id},
                        {"eventType", event_type},
                        {"timeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())}};
                    if (event_type == "UE_REACHABILITY_FOR_SMS") {
                        report["reachabilityForSmsReport"] = json{{"smsfAccessType", access_type}};
                    }
                    if (!entry.resolved_supi.empty()) {
                        report["gpsi"] = entry.ue_identity; // subscribed by GPSI
                    }
                    reports.push_back(std::move(report));
                }
                if (reports.empty()) {
                    continue;
                }
                boost::asio::post(
                    notify_pool, [&notify_client, callback, id, event_type, body = reports.dump()] {
                        sbi_core::http2::ClientRequest q;
                        q.method = "POST";
                        q.url = callback;
                        q.headers.emplace("content-type", "application/json");
                        q.body = body;
                        const auto r = notify_client.send(q);
                        if (!r || r->status / 100 != 2) {
                            spdlog::warn("udm: {} notification for {} to {} failed ({})",
                                         event_type,
                                         id,
                                         callback,
                                         r ? std::to_string(r->status) : std::string("no answer"));
                            return;
                        }
                        spdlog::info("udm: notified {} for {} to {}", event_type, id, callback);
                    });
            }
        };

    auto meter = sbi_core::get_meter("udm");
    auto amf_reg_counter =
        meter->CreateUInt64Counter("udm_amf_registration_total", "Total 3GppRegistration calls");
    auto amf_dereg_counter =
        meter->CreateUInt64Counter("udm_amf_deregistration_total", "Total deregAMF calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0215).
    auto pei_update_counter =
        meter->CreateUInt64Counter("udm_pei_update_total", "Total PeiUpdate calls");
    auto roaming_info_update_counter = meter->CreateUInt64Counter(
        "udm_roaming_info_update_total", "Total UpdateRoamingInformation calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0216).
    auto amf_non3gpp_reg_counter = meter->CreateUInt64Counter("udm_amf_non3gpp_registration_total",
                                                              "Total Non3GppRegistration calls");
    auto amf_non3gpp_patch_counter = meter->CreateUInt64Counter(
        "udm_amf_non3gpp_patch_total", "Total UpdateNon3GppRegistration calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0217).
    auto smsf_3gpp_reg_counter = meter->CreateUInt64Counter("udm_smsf_3gpp_registration_total",
                                                            "Total 3GppSmsfRegistration calls");
    auto smsf_3gpp_dereg_counter = meter->CreateUInt64Counter("udm_smsf_3gpp_deregistration_total",
                                                              "Total 3GppSmsfDeregistration calls");
    auto smsf_3gpp_patch_counter = meter->CreateUInt64Counter(
        "udm_smsf_3gpp_patch_total", "Total UpdateSmsf3GppRegistration calls");
    auto smsf_non3gpp_reg_counter = meter->CreateUInt64Counter(
        "udm_smsf_non3gpp_registration_total", "Total Non3GppSmsfRegistration calls");
    auto smsf_non3gpp_dereg_counter = meter->CreateUInt64Counter(
        "udm_smsf_non3gpp_deregistration_total", "Total Non3GppSmsfDeregistration calls");
    auto smsf_non3gpp_patch_counter = meter->CreateUInt64Counter(
        "udm_smsf_non3gpp_patch_total", "Total UpdateSmsfNon3GppRegistration calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0218).
    auto ip_sm_gw_reg_counter = meter->CreateUInt64Counter("udm_ip_sm_gw_registration_total",
                                                           "Total IpSmGwRegistration calls");
    auto ip_sm_gw_dereg_counter = meter->CreateUInt64Counter("udm_ip_sm_gw_deregistration_total",
                                                             "Total IpSmGwDeregistration calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0219).
    auto nwdaf_reg_counter =
        meter->CreateUInt64Counter("udm_nwdaf_registration_total", "Total NwdafRegistration calls");
    auto nwdaf_dereg_counter = meter->CreateUInt64Counter("udm_nwdaf_deregistration_total",
                                                          "Total NwdafDeregistration calls");
    auto nwdaf_patch_counter =
        meter->CreateUInt64Counter("udm_nwdaf_patch_total", "Total UpdateNwdafRegistration calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0221).
    auto send_routing_info_sm_counter = meter->CreateUInt64Counter("udm_send_routing_info_sm_total",
                                                                   "Total SendRoutingInfoSm calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0227).
    auto restore_pcscf_counter = meter->CreateUInt64Counter(
        "udm_restore_pcscf_total", "Total Trigger P-CSCF Restoration calls");
    auto get_location_info_counter =
        meter->CreateUInt64Counter("udm_get_location_info_total", "Total GetLocationInfo calls");
    auto auth_trigger_counter =
        meter->CreateUInt64Counter("udm_auth_trigger_total", "Total authTrigger calls");
    auto smf_reg_counter =
        meter->CreateUInt64Counter("udm_smf_registration_total", "Total SMF Registration calls");
    auto smf_dereg_counter =
        meter->CreateUInt64Counter("udm_smf_deregistration_total", "Total SmfDeregistration calls");
    // UPDATE (ADR-0228, gap-closure Nudm_SDM group A+B): extended to cover all 16 real
    // individual-resource GET ops this counter now backs, not just the original 3.
    auto sdm_get_counter = meter->CreateUInt64Counter(
        "udm_sdm_data_get_total",
        "Total Nudm_SDM individual-resource GET calls (GetAmData/GetSmfSelData/GetSmData/"
        "GetSmsData/GetSmsMngtData/GetTraceConfigData/GetLcsBcaData/GetLcsPrivacyData/"
        "GetLcsMoData/GetLcsSubscriptionData/GetV2xData/GetProseData/GetMbsData/GetUcData/"
        "GetA2xData/GetRangingSlPrivacyData)");
    auto sdm_subscribe_counter =
        meter->CreateUInt64Counter("udm_sdm_subscribe_total", "Total SDM Subscribe calls");
    auto sdm_subscription_modify_counter =
        meter->CreateUInt64Counter("udm_sdm_subscription_modify_total", "Total SDM Modify calls");
    auto sdm_ack_counter = meter->CreateUInt64Counter(
        "udm_sdm_ack_total", "Total SorAckInfo/UpuAck/S-NSSAIs Ack/CAG Ack calls");
    auto shared_data_get_counter = meter->CreateUInt64Counter(
        "udm_shared_data_get_total", "Total GetSharedData/GetIndividualSharedData calls");
    auto group_identifiers_get_counter = meter->CreateUInt64Counter(
        "udm_group_identifiers_get_total", "Total GetGroupIdentifiers calls");
    auto shared_data_subscribe_counter = meter->CreateUInt64Counter(
        "udm_shared_data_subscribe_total", "Total SubscribeToSharedData calls");
    auto shared_data_modify_counter = meter->CreateUInt64Counter(
        "udm_shared_data_modify_total", "Total ModifySharedDataSubs calls");
    auto id_translation_counter = meter->CreateUInt64Counter(
        "udm_id_translation_total", "Total GetSupiOrGpsi/GetMultipleIdentifiers calls");
    auto generate_auth_data_counter =
        meter->CreateUInt64Counter("udm_generate_auth_data_total", "Total GenerateAuthData calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0091): real, previously-deferred
    // GenerateProseAV.
    auto generate_prose_av_counter =
        meter->CreateUInt64Counter("udm_generate_prose_av_total", "Total GenerateProseAV calls");
    auto confirm_auth_counter =
        meter->CreateUInt64Counter("udm_confirm_auth_total", "Total ConfirmAuth calls");
    auto delete_auth_counter =
        meter->CreateUInt64Counter("udm_delete_auth_total", "Total DeleteAuth calls");
    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0214).
    auto get_rg_auth_data_counter =
        meter->CreateUInt64Counter("udm_get_rg_auth_data_total", "Total GetRgAuthData calls");
    auto generate_av_counter =
        meter->CreateUInt64Counter("udm_generate_av_total", "Total GenerateAv calls");
    auto generate_gba_av_counter =
        meter->CreateUInt64Counter("udm_generate_gba_av_total", "Total GenerateGbaAv calls");
    auto ee_subscribe_counter =
        meter->CreateUInt64Counter("udm_ee_subscribe_total", "Total CreateEeSubscription calls");
    auto ee_update_counter =
        meter->CreateUInt64Counter("udm_ee_update_total", "Total UpdateEeSubscription calls");
    auto ee_delete_counter =
        meter->CreateUInt64Counter("udm_ee_delete_total", "Total DeleteEeSubscription calls");
    auto pp_get_counter =
        meter->CreateUInt64Counter("udm_pp_data_get_total", "Total Get PP Data calls");
    auto pp_update_counter =
        meter->CreateUInt64Counter("udm_pp_data_update_total", "Total PP Data Update calls");
    auto pp_data_entry_counter = meter->CreateUInt64Counter(
        "udm_pp_data_entry_total", "Total Create/Delete/Get PP Data Entry calls");
    auto pp_5g_vn_group_counter = meter->CreateUInt64Counter(
        "udm_pp_5g_vn_group_total", "Total Create/Delete/Modify/Get 5G VN Group calls");
    auto pp_5g_mbs_group_counter = meter->CreateUInt64Counter(
        "udm_pp_5g_mbs_group_total", "Total Create/Delete/Modify/Get 5G MBS Group calls");
    // ADR-0202: Nudm_MT/NIDDAU/RSDS/SSAU/UEID counters.
    auto mt_query_ue_info_counter =
        meter->CreateUInt64Counter("udm_mt_query_ue_info_total", "Total QueryUeInfo calls");
    auto mt_provide_loc_info_counter = meter->CreateUInt64Counter(
        "udm_mt_provide_location_info_total", "Total Nudm_MT ProvideLocationInfo calls");
    auto niddau_authorize_counter =
        meter->CreateUInt64Counter("udm_niddau_authorize_total", "Total AuthorizeNiddData calls");
    auto rsds_report_counter =
        meter->CreateUInt64Counter("udm_rsds_report_total", "Total ReportSMDeliveryStatus calls");
    auto ssau_authorize_counter = meter->CreateUInt64Counter(
        "udm_ssau_authorize_total", "Total ServiceSpecificAuthorization calls");
    auto ssau_remove_counter = meter->CreateUInt64Counter(
        "udm_ssau_remove_total", "Total ServiceSpecificAuthorizationRemoval calls");
    auto ueid_deconceal_counter =
        meter->CreateUInt64Counter("udm_ueid_deconceal_total", "Total Nudm_UEID Deconceal calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service (the
    // nudm-* apiName of the route) unless `oauth2_required` is false -- the UDM serves no
    // notification route.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "UDM_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = udm_instance_id,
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

    // --- Nudm_UECM: AMF 3GPP-access registration group ---

    server.add_route("PUT",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-3gpp-access",
                     [&amf_registrations,
                      &amf_reg_counter,
                      &vlr_peer_address,
                      &vlr_peer_port,
                      &li_poi,
                      &deregistration_notice](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::Amf3GppAccessRegistration>(
                                 req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto ue_id = req.path_params.at("ueId");
                         json j = *body;
                         std::optional<json> before;
                         if (!amf_registrations.put(ue_id, j, req.token_sub, &before)) {
                             return store_full("AMF 3GPP-access registrations");
                         }
                         const bool is_new = !before.has_value();
                         // TS 23.502 4.2.2.2.2 step 14d.
                         if (const auto reason = udm::replaced_reason(before, j)) {
                             deregistration_notice.send(ue_id, *before, "3GPP_ACCESS", *reason);
                         }
                         // ADR-0293: the UE now has a serving node on record -- push its subscriber
                         // data to the legacy VLR peer, if one is configured. Fire-and-forget; see
                         // the helper's own note.
                         push_subscriber_data_to_vlr(vlr_peer_address, vlr_peer_port, ue_id);
                         amf_reg_counter->Add(1);
                         // ADR-0475 event 1 (TS 33.128 7.2.2.3.2): note_registered first
                         // (li_poi.hpp's own ordering rule), then UDMServingSystemMessage.
                         // roamingIndicator is not in this real registration body -- left absent,
                         // never guessed.
                         if (li_poi) {
                             li_poi->note_registered(ue_id);
                             li_poi->report_serving_system(
                                 udm::LiIdentities{ue_id, body->pei, std::nullopt},
                                 li_core::xiri::UdmServingSystemMethod::Amf3GppAccessRegistration,
                                 std::nullopt,
                                 std::nullopt);
                         }

                         sbi_core::http2::Response resp;
                         resp.status = is_new ? 201 : 200;
                         resp.headers.emplace("content-type", "application/json");
                         if (is_new) {
                             resp.headers.emplace("location",
                                                  std::string(kUecmApiRoot) + "/" + ue_id +
                                                      "/registrations/amf-3gpp-access");
                         }
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route(
        "GET",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-3gpp-access",
        [&amf_registrations, &resolve_supi, udr_unavailable](const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            // ADR-0907: the NSSAAF knows a UE by its GPSI.
            bool udr_failed = false;
            const auto supi = resolve_supi(ue_id, &udr_failed);
            if (udr_failed) {
                return udr_unavailable();
            }
            auto registration = supi.has_value() ? amf_registrations.get(*supi) : std::nullopt;
            if (!registration.has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No AMF 3GPP-access registration for ueId " + ue_id,
                    "CONTEXT_NOT_FOUND");
            }
            if (*supi != ue_id) {
                (*registration)["supi"] = *supi;
            }
            return sbi_core::http2::Response::json(200, registration->dump());
        });

    server.add_route(
        "PATCH",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-3gpp-access",
        [&amf_registrations, &li_poi](const sbi_core::http2::Request& req) {
            // application/merge-patch+json (RFC 7396) -- validate it parses as the documented
            // Amf3GppAccessRegistrationModification shape before applying it, even though
            // .merge_patch() itself would accept any JSON object.
            sbi_core::http2::Response err;
            auto patch_dto =
                sbi_core::http2::parse_json_body<sbi_gen::Amf3GppAccessRegistrationModification>(
                    req, err);
            if (!patch_dto.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            if (const auto refused = refused_patch(
                    amf_registrations.patch_by_amf(ue_id, json::parse(req.body)), "3GPP", ue_id)) {
                return *refused;
            }
            // ADR-0475 event 3 (TS 33.128 7.2.2.3.4, bullet 2): purgeFlag=true on this real
            // Amf3GppAccessRegistrationModification is this build's only conformant trigger for
            // UDMCancelLocationMessage (li_poi.hpp's own disclosed note on bullet 1).
            if (li_poi && patch_dto->purgeFlag.value_or(false)) {
                li_poi->note_deregistered(ue_id);
                li_poi->report_cancel_location(
                    udm::LiIdentities{ue_id, patch_dto->pei, std::nullopt},
                    li_core::xiri::Plmnid{patch_dto->guami.plmnId.mcc, patch_dto->guami.plmnId.mnc},
                    li_core::xiri::UdmCancelLocationMethod::Amf3GppAccessDeregistration);
            }
            sbi_core::http2::Response resp;
            resp.status = 204; // TS 29.503 5.3.2.4.2 step 2a
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-3gpp-access/dereg-amf",
        [&amf_registrations,
         &amf_dereg_counter,
         &vlr_peer_address,
         &vlr_peer_port,
         &li_poi,
         &deregistration_notice](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AmfDeregInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            const auto registration = amf_registrations.purge(ue_id);
            if (!registration.has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No AMF 3GPP-access registration for ueId " + ue_id,
                    "CONTEXT_NOT_FOUND");
            }
            // TS 29.503 5.3.2.9.2: "shall result in sending of
            // Nudm_UECM_DeregistrationNotification to the AMF".
            deregistration_notice.send(
                ue_id, *registration, "3GPP_ACCESS", body->deregReason.value);
            cancel_location_at_vlr(vlr_peer_address, vlr_peer_port, ue_id, body->deregReason.value);
            amf_dereg_counter->Add(1);
            // Keeps the LI POI's registered-target registry accurate -- this real AmfDeregistration
            // resource is not itself one of 7.2.2.3.4's named triggers (li_poi.hpp's own note), so
            // no UDMCancelLocationMessage here, only the registry update.
            if (li_poi) {
                li_poi->note_deregistered(ue_id);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0215): real, previously
    // undisclosed `PeiUpdate` -- real RFC 7396 merge into the already-existing AMF 3GPP-access
    // registration document's own `pei` field (reuses `AmfRegistrationStore::merge_patch`
    // verbatim), not a new resource.
    server.add_route(
        "POST",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-3gpp-access/pei-update",
        [&amf_registrations, &pei_update_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::PeiUpdateInfo_Nudm_UECM>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            const json patch = json{{"pei", body->pei}};
            if (!amf_registrations.merge_patch(ue_id, patch).has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No AMF 3GPP-access registration for ueId " + ue_id,
                    "CONTEXT_NOT_FOUND");
            }
            pei_update_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0215): real, previously
    // undisclosed `UpdateRoamingInformation` -- genuinely distinct real resource from the AMF
    // 3GPP-access registration document itself (own real `RoamingInfoUpdate` schema, own real
    // `201`-with-`Location`-vs-`204` pair), backed by the new `RoamingInfoUpdateStore`.
    server.add_route(
        "POST",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-3gpp-access/roaming-info-update",
        [&roaming_info_updates, &roaming_info_update_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::RoamingInfoUpdate>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            const bool is_new = !roaming_info_updates.get(ue_id).has_value();
            json j = *body;
            if (!roaming_info_updates.put(ue_id, j, req.token_sub)) {
                return store_full("roaming information updates");
            }
            roaming_info_update_counter->Add(1);

            sbi_core::http2::Response resp;
            if (is_new) {
                resp.status = 201;
                resp.headers.emplace("content-type", "application/json");
                resp.headers.emplace("location",
                                     std::string(kUecmApiRoot) + "/" + ue_id +
                                         "/registrations/amf-3gpp-access/roaming-info-update");
                resp.body = j.dump();
            } else {
                resp.status = 204;
            }
            return resp;
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0216): real, previously
    // undisclosed AMF non-3GPP-access registration group (Non3GppRegistration/
    // GetNon3GppRegistration/UpdateNon3GppRegistration) -- genuinely distinct real resource from
    // the AMF 3GPP-access registration group above (own real `AmfNon3GppAccessRegistration`
    // schema), same real PUT+GET+PATCH shape and store design. Real, disclosed: the PATCH's own
    // real spec documents a `200`+`PatchResult` response for a partial-failure execution report --
    // this project's simple `nlohmann::json::merge_patch()` has no partial-apply/rollback
    // semantics to report on, so a fully-applied merge returns the real, also-documented `204`
    // (no content) instead of fabricating an always-empty `PatchResult.report`.
    server.add_route(
        "PUT",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-non-3gpp-access",
        [&amf_non3gpp_registrations, &amf_non3gpp_reg_counter, &li_poi, &deregistration_notice](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AmfNon3GppAccessRegistration>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            json j = *body;
            std::optional<json> before;
            if (!amf_non3gpp_registrations.put(ue_id, j, req.token_sub, &before)) {
                return store_full("AMF non-3GPP-access registrations");
            }
            const bool is_new = !before.has_value();
            if (const auto reason = udm::replaced_reason(before, j)) {
                deregistration_notice.send(ue_id, *before, "NON_3GPP_ACCESS", *reason);
            }
            amf_non3gpp_reg_counter->Add(1);
            // ADR-0475 event 1 (TS 33.128 7.2.2.3.2), non-3GPP-access variant.
            if (li_poi) {
                li_poi->note_registered(ue_id);
                li_poi->report_serving_system(
                    udm::LiIdentities{ue_id, body->pei, std::nullopt},
                    li_core::xiri::UdmServingSystemMethod::AmfNon3GppAccessRegistration,
                    std::nullopt,
                    std::nullopt);
            }

            sbi_core::http2::Response resp;
            resp.status = is_new ? 201 : 200;
            resp.headers.emplace("content-type", "application/json");
            if (is_new) {
                resp.headers.emplace("location",
                                     std::string(kUecmApiRoot) + "/" + ue_id +
                                         "/registrations/amf-non-3gpp-access");
            }
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-non-3gpp-access",
                     [&amf_non3gpp_registrations, &resolve_supi, udr_unavailable](
                         const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         // ADR-0907: the NSSAAF knows a UE by its GPSI.
                         bool udr_failed = false;
                         const auto supi = resolve_supi(ue_id, &udr_failed);
                         if (udr_failed) {
                             return udr_unavailable();
                         }
                         auto registration =
                             supi.has_value() ? amf_non3gpp_registrations.get(*supi) : std::nullopt;
                         if (!registration.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No AMF non-3GPP-access registration for ueId " + ue_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         if (*supi != ue_id) {
                             (*registration)["supi"] = *supi;
                         }
                         return sbi_core::http2::Response::json(200, registration->dump());
                     });

    server.add_route(
        "PATCH",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/amf-non-3gpp-access",
        [&amf_non3gpp_registrations, &amf_non3gpp_patch_counter, &li_poi](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto patch_dto =
                sbi_core::http2::parse_json_body<sbi_gen::AmfNon3GppAccessRegistrationModification>(
                    req, err);
            if (!patch_dto.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            if (const auto refused = refused_patch(
                    amf_non3gpp_registrations.patch_by_amf(ue_id, json::parse(req.body)),
                    "non-3GPP",
                    ue_id)) {
                return *refused;
            }
            amf_non3gpp_patch_counter->Add(1);
            // ADR-0475 event 3 (TS 33.128 7.2.2.3.4, bullet 3), non-3GPP-access variant.
            if (li_poi && patch_dto->purgeFlag.value_or(false)) {
                li_poi->note_deregistered(ue_id);
                li_poi->report_cancel_location(
                    udm::LiIdentities{ue_id, patch_dto->pei, std::nullopt},
                    li_core::xiri::Plmnid{patch_dto->guami.plmnId.mcc, patch_dto->guami.plmnId.mnc},
                    li_core::xiri::UdmCancelLocationMethod::AmfNon3GppAccessDeregistration);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0217): real, previously
    // undisclosed SMSF registration groups (3GPP-access and non-3GPP-access), both using the
    // real, identical `SmsfRegistration` schema per TS29503_Nudm_UECM.yaml (kept as two distinct
    // store instances, see `SmsfRegistrationStore`'s own header comment). Real, disclosed
    // simplifications applied identically to both groups:
    // - PUT's own real spec documents three success codes (`201`/`200`/`204`); this project uses
    //   only `201` (create) and `200` (update, with body) -- same convention already established
    //   for `3GppRegistration`/`Non3GppRegistration` above, not the alternate bodyless `204`.
    // - The real, optional response `ETag` header (PUT/DELETE) and request `If-Match` header
    //   (DELETE) are accepted/not populated -- no per-resource ETag/versioning layer exists
    //   anywhere in this project (same disclosed gap class as UDR's own `3gpp-Sbi-Etags`,
    //   ADR-0212).
    // - DELETE's own real, optional `smsf-set-id` query filter is accepted but not honored -- this
    //   store has no notion of an SMSF set distinct from the single stored registration.
    // - PATCH's own real spec documents a `200`+`PatchResult` partial-failure execution report;
    //   this project's simple merge-patch has no partial-apply semantics to report on, so a
    //   successful merge returns the real, also-documented `204` (same precedent as
    //   `UpdateNon3GppRegistration` above).
    server.add_route("PUT",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/smsf-3gpp-access",
                     [&smsf_3gpp_registrations, &smsf_3gpp_reg_counter, &notify_sms_event](
                         const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::SmsfRegistration>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto ue_id = req.path_params.at("ueId");
                         const bool is_new = !smsf_3gpp_registrations.get(ue_id).has_value();
                         json j = *body;
                         if (!smsf_3gpp_registrations.put(ue_id, j, req.token_sub)) {
                             return store_full("SMSF 3GPP-access registrations");
                         }
                         smsf_3gpp_reg_counter->Add(1);
                         // ADR-0842: an SMSF registration makes the UE reachable for SMS
                         // (TS 23.540 5.1.8 step 2).
                         notify_sms_event(ue_id, "UE_REACHABILITY_FOR_SMS", "3GPP_ACCESS");

                         sbi_core::http2::Response resp;
                         resp.status = is_new ? 201 : 200;
                         resp.headers.emplace("content-type", "application/json");
                         if (is_new) {
                             resp.headers.emplace("location",
                                                  std::string(kUecmApiRoot) + "/" + ue_id +
                                                      "/registrations/smsf-3gpp-access");
                         }
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route("GET",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/smsf-3gpp-access",
                     [&smsf_3gpp_registrations](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         auto registration = smsf_3gpp_registrations.get(ue_id);
                         if (!registration.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No SMSF 3GPP-access registration for ueId " + ue_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, registration->dump());
                     });

    server.add_route(
        "DELETE",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/smsf-3gpp-access",
        [&smsf_3gpp_registrations, &smsf_3gpp_dereg_counter](const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            if (!smsf_3gpp_registrations.remove(ue_id)) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No SMSF 3GPP-access registration for ueId " + ue_id,
                    "CONTEXT_NOT_FOUND");
            }
            smsf_3gpp_dereg_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/smsf-3gpp-access",
        [&smsf_3gpp_registrations, &smsf_3gpp_patch_counter, &notify_sms_event](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto patch_dto =
                sbi_core::http2::parse_json_body<sbi_gen::SmsfRegistrationModification>(req, err);
            if (!patch_dto.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            auto patched = smsf_3gpp_registrations.merge_patch(ue_id, json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No SMSF 3GPP-access registration for ueId " + ue_id,
                    "CONTEXT_NOT_FOUND");
            }
            smsf_3gpp_patch_counter->Add(1);
            // ADR-0842: Nudm_UECM_Update from the SMSF with the UE's memory available again
            // (TS 23.540 5.1.8 step 2).
            if (patch_dto->ueMemoryAvailableInd.value_or(false)) {
                notify_sms_event(ue_id, "UE_MEMORY_AVAILABLE_FOR_SMS", "3GPP_ACCESS");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route("PUT",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/smsf-non-3gpp-access",
                     [&smsf_non3gpp_registrations, &smsf_non3gpp_reg_counter, &notify_sms_event](
                         const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::SmsfRegistration>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto ue_id = req.path_params.at("ueId");
                         const bool is_new = !smsf_non3gpp_registrations.get(ue_id).has_value();
                         json j = *body;
                         if (!smsf_non3gpp_registrations.put(ue_id, j, req.token_sub)) {
                             return store_full("SMSF non-3GPP-access registrations");
                         }
                         smsf_non3gpp_reg_counter->Add(1);
                         // ADR-0842: TS 23.540 5.1.8 step 2, over non-3GPP access.
                         notify_sms_event(ue_id, "UE_REACHABILITY_FOR_SMS", "NON_3GPP_ACCESS");

                         sbi_core::http2::Response resp;
                         resp.status = is_new ? 201 : 200;
                         resp.headers.emplace("content-type", "application/json");
                         if (is_new) {
                             resp.headers.emplace("location",
                                                  std::string(kUecmApiRoot) + "/" + ue_id +
                                                      "/registrations/smsf-non-3gpp-access");
                         }
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route("GET",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/smsf-non-3gpp-access",
                     [&smsf_non3gpp_registrations](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         auto registration = smsf_non3gpp_registrations.get(ue_id);
                         if (!registration.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No SMSF non-3GPP-access registration for ueId " + ue_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, registration->dump());
                     });

    server.add_route("DELETE",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/smsf-non-3gpp-access",
                     [&smsf_non3gpp_registrations,
                      &smsf_non3gpp_dereg_counter](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         if (!smsf_non3gpp_registrations.remove(ue_id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No SMSF non-3GPP-access registration for ueId " + ue_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         smsf_non3gpp_dereg_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route(
        "PATCH",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/smsf-non-3gpp-access",
        [&smsf_non3gpp_registrations, &smsf_non3gpp_patch_counter, &notify_sms_event](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto patch_dto =
                sbi_core::http2::parse_json_body<sbi_gen::SmsfRegistrationModification>(req, err);
            if (!patch_dto.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            auto patched = smsf_non3gpp_registrations.merge_patch(ue_id, json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No SMSF non-3GPP-access registration for ueId " + ue_id,
                    "CONTEXT_NOT_FOUND");
            }
            smsf_non3gpp_patch_counter->Add(1);
            if (patch_dto->ueMemoryAvailableInd.value_or(false)) {
                notify_sms_event(ue_id, "UE_MEMORY_AVAILABLE_FOR_SMS", "NON_3GPP_ACCESS");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0218): real, previously
    // undisclosed IP-SM-GW registration resource -- real PUT+GET+DELETE, no PATCH exists for this
    // resource in the real spec at all (genuinely simpler than the AMF/SMSF registration groups
    // above, not an oversight). Real, disclosed: PUT uses only `201`/`200` (not the real spec's
    // third alternative bodyless `204`), same convention already established for every other
    // registration group in this file.
    server.add_route(
        "PUT",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/ip-sm-gw",
        [&ip_sm_gw_registrations, &ip_sm_gw_reg_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::IpSmGwRegistration>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            const bool is_new = !ip_sm_gw_registrations.get(ue_id).has_value();
            json j = *body;
            if (!ip_sm_gw_registrations.put(ue_id, j, req.token_sub)) {
                return store_full("IP-SM-GW registrations");
            }
            ip_sm_gw_reg_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = is_new ? 201 : 200;
            resp.headers.emplace("content-type", "application/json");
            if (is_new) {
                resp.headers.emplace("location",
                                     std::string(kUecmApiRoot) + "/" + ue_id +
                                         "/registrations/ip-sm-gw");
            }
            resp.body = j.dump();
            return resp;
        });

    server.add_route("GET",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/ip-sm-gw",
                     [&ip_sm_gw_registrations](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         auto registration = ip_sm_gw_registrations.get(ue_id);
                         if (!registration.has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No IP-SM-GW registration for ueId " + ue_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         return sbi_core::http2::Response::json(200, registration->dump());
                     });

    server.add_route(
        "DELETE",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/ip-sm-gw",
        [&ip_sm_gw_registrations, &ip_sm_gw_dereg_counter](const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            if (!ip_sm_gw_registrations.remove(ue_id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No IP-SM-GW registration for ueId " +
                                                             ue_id,
                                                         "CONTEXT_NOT_FOUND");
            }
            ip_sm_gw_dereg_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0219): real, previously
    // undisclosed NWDAF registration group (NwdafRegistration/GetNwdafRegistration/
    // NwdafDeregistration/UpdateNwdafRegistration). A UE can be served by multiple NWDAF instances
    // concurrently, each under its own `nwdafRegistrationId` -- same nested-map shape as the SMF
    // registration group below. Real, disclosed: `GetNwdafRegistration`'s own response schema is a
    // *bare* JSON array of `NwdafRegistration` (not wrapped in `NwdafRegistrationInfo` the way the
    // SMF group's collection GET wraps in `SmfRegistrationInfo` -- confirmed by direct read of the
    // real spec, the two collection GETs use genuinely different response shapes, not an
    // inconsistency introduced here). Same PUT-uses-only-`201`/`200` and PATCH-returns-real-`204`
    // conventions as every other registration group in this file.
    server.add_route("GET",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/nwdaf-registrations",
                     [&nwdaf_registrations](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         auto list = nwdaf_registrations.list_for_ue(ue_id);
                         if (list.empty()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No NWDAF registration for ueId " + ue_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         json arr = json::array();
                         for (const auto& registration : list) {
                             arr.push_back(registration);
                         }
                         return sbi_core::http2::Response::json(200, arr.dump());
                     });

    server.add_route(
        "PUT",
        std::string(kUecmApiRoot) +
            "/{ueId}/registrations/nwdaf-registrations/{nwdafRegistrationId}",
        [&nwdaf_registrations, &nwdaf_reg_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NwdafRegistration>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            const auto nwdaf_registration_id = req.path_params.at("nwdafRegistrationId");
            const bool is_new = !nwdaf_registrations.get(ue_id, nwdaf_registration_id).has_value();
            json j = *body;
            if (!nwdaf_registrations.put(ue_id, nwdaf_registration_id, j, req.token_sub)) {
                return store_full("NWDAF registrations");
            }
            nwdaf_reg_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = is_new ? 201 : 200;
            resp.headers.emplace("content-type", "application/json");
            if (is_new) {
                resp.headers.emplace("location",
                                     std::string(kUecmApiRoot) + "/" + ue_id +
                                         "/registrations/nwdaf-registrations/" +
                                         nwdaf_registration_id);
            }
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kUecmApiRoot) +
            "/{ueId}/registrations/nwdaf-registrations/{nwdafRegistrationId}",
        [&nwdaf_registrations, &nwdaf_dereg_counter](const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            const auto nwdaf_registration_id = req.path_params.at("nwdafRegistrationId");
            if (!nwdaf_registrations.remove(ue_id, nwdaf_registration_id)) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No NWDAF registration for ueId/nwdafRegistrationId " + ue_id + "/" +
                        nwdaf_registration_id,
                    "CONTEXT_NOT_FOUND");
            }
            nwdaf_dereg_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kUecmApiRoot) +
            "/{ueId}/registrations/nwdaf-registrations/{nwdafRegistrationId}",
        [&nwdaf_registrations, &nwdaf_patch_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto patch_dto =
                sbi_core::http2::parse_json_body<sbi_gen::NwdafRegistrationModification>(req, err);
            if (!patch_dto.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            const auto nwdaf_registration_id = req.path_params.at("nwdafRegistrationId");
            auto patched = nwdaf_registrations.merge_patch(
                ue_id, nwdaf_registration_id, json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No NWDAF registration for ueId/nwdafRegistrationId " + ue_id + "/" +
                        nwdaf_registration_id,
                    "CONTEXT_NOT_FOUND");
            }
            nwdaf_patch_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nudm_UECM: SMF registration group ---

    server.add_route("GET",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/smf-registrations",
                     [&smf_registrations](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         json arr = json::array();
                         for (const auto& registration : smf_registrations.list_for_ue(ue_id)) {
                             arr.push_back(registration);
                         }
                         sbi_gen::SmfRegistrationInfo resp_data;
                         resp_data.smfRegistrationList =
                             arr.get<std::vector<sbi_gen::SmfRegistration>>();
                         json j = resp_data;
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    server.add_route(
        "PUT",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/smf-registrations/{pduSessionId}",
        [&smf_registrations, &smf_reg_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SmfRegistration>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            const auto pdu_session_id = req.path_params.at("pduSessionId");
            const bool is_new = !smf_registrations.get(ue_id, pdu_session_id).has_value();
            json j = *body;
            if (!smf_registrations.put(ue_id, pdu_session_id, j, req.token_sub)) {
                return store_full("SMF registrations");
            }
            smf_reg_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = is_new ? 201 : 200;
            resp.headers.emplace("content-type", "application/json");
            if (is_new) {
                resp.headers.emplace("location",
                                     std::string(kUecmApiRoot) + "/" + ue_id +
                                         "/registrations/smf-registrations/" + pdu_session_id);
            }
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/smf-registrations/{pduSessionId}",
        [&smf_registrations](const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            const auto pdu_session_id = req.path_params.at("pduSessionId");
            auto registration = smf_registrations.get(ue_id, pdu_session_id);
            if (!registration.has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No SMF registration for ueId/pduSessionId " + ue_id + "/" + pdu_session_id,
                    "CONTEXT_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, registration->dump());
        });

    server.add_route(
        "PATCH",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/smf-registrations/{pduSessionId}",
        [&smf_registrations](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto patch_dto =
                sbi_core::http2::parse_json_body<sbi_gen::SmfRegistrationModification>(req, err);
            if (!patch_dto.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            const auto pdu_session_id = req.path_params.at("pduSessionId");
            auto patched =
                smf_registrations.merge_patch(ue_id, pdu_session_id, json::parse(req.body));
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No SMF registration for ueId/pduSessionId " + ue_id + "/" + pdu_session_id,
                    "CONTEXT_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    server.add_route(
        "DELETE",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/smf-registrations/{pduSessionId}",
        [&smf_registrations, &smf_dereg_counter](const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            const auto pdu_session_id = req.path_params.at("pduSessionId");
            if (!smf_registrations.get(ue_id, pdu_session_id).has_value()) {
                return sbi_core::http2::problem_response(
                    404,
                    "Not Found",
                    "No SMF registration for ueId/pduSessionId " + ue_id + "/" + pdu_session_id,
                    "CONTEXT_NOT_FOUND");
            }
            smf_registrations.remove(ue_id, pdu_session_id);
            smf_dereg_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0220): real, previously
    // undisclosed `GetRegistrations` bare aggregate -- the last piece unblocked once every
    // `RegistrationDataSets` field had a real backing store (ADR-0215 through ADR-0219). Composes
    // from the already-built per-group stores exactly like UDR's own `QueryProvisionedData`
    // (ADR-0212) and `dataset-names`-filtered routes (`ReadPolicyData`, ADR-0213) compose from
    // their own stores, reusing the same real `split_form_array()` infra (ADR-0161) for the
    // required `registration-dataset-names` query param. Real, disclosed: `single-nssai`/`dnn`
    // query params are accepted but not honored -- the real spec documents them as narrowing the
    // `SMF_PDU_SESSIONS` dataset's own PDU-session list by slice/DNN, but doing so correctly needs
    // per-session S-NSSAI/DNN inspection this project hasn't built yet; `SMF_PDU_SESSIONS` always
    // returns every PDU session's SMF registration for the ueId, unfiltered. `registration-dataset-
    // names`'s own real `minItems: 2` is enforced as a real `400`, not silently ignored.
    server.add_route(
        "GET",
        std::string(kUecmApiRoot) + "/{ueId}/registrations",
        [&amf_registrations,
         &amf_non3gpp_registrations,
         &smf_registrations,
         &smsf_3gpp_registrations,
         &smsf_non3gpp_registrations,
         &ip_sm_gw_registrations,
         &nwdaf_registrations](const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            std::vector<std::string> names;
            if (const auto it = req.query_params.find("registration-dataset-names");
                it != req.query_params.end()) {
                names = sbi_core::http2::split_form_array(it->second);
            }
            if (names.size() < 2) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "registration-dataset-names requires at least 2 real dataset names",
                    "UNSPECIFIED_MSG_FAILURE");
            }
            const auto wanted = [&names](const char* name) {
                return std::find(names.begin(), names.end(), name) != names.end();
            };

            sbi_gen::RegistrationDataSets result{};
            if (wanted("AMF_3GPP")) {
                if (auto v = amf_registrations.get(ue_id); v.has_value()) {
                    result.amf3Gpp = v->get<sbi_gen::Amf3GppAccessRegistration>();
                }
            }
            if (wanted("AMF_NON_3GPP")) {
                if (auto v = amf_non3gpp_registrations.get(ue_id); v.has_value()) {
                    result.amfNon3Gpp = v->get<sbi_gen::AmfNon3GppAccessRegistration>();
                }
            }
            if (wanted("SMF_PDU_SESSIONS")) {
                auto list = smf_registrations.list_for_ue(ue_id);
                if (!list.empty()) {
                    json arr = json::array();
                    for (const auto& r : list) {
                        arr.push_back(r);
                    }
                    sbi_gen::SmfRegistrationInfo info{};
                    info.smfRegistrationList = arr.get<std::vector<sbi_gen::SmfRegistration>>();
                    result.smfRegistration = info;
                }
            }
            if (wanted("SMSF_3GPP")) {
                if (auto v = smsf_3gpp_registrations.get(ue_id); v.has_value()) {
                    result.smsf3Gpp = v->get<sbi_gen::SmsfRegistration>();
                }
            }
            if (wanted("SMSF_NON_3GPP")) {
                if (auto v = smsf_non3gpp_registrations.get(ue_id); v.has_value()) {
                    result.smsfNon3Gpp = v->get<sbi_gen::SmsfRegistration>();
                }
            }
            if (wanted("IP_SM_GW")) {
                if (auto v = ip_sm_gw_registrations.get(ue_id); v.has_value()) {
                    result.ipSmGw = v->get<sbi_gen::IpSmGwRegistration>();
                }
            }
            if (wanted("NWDAF")) {
                auto list = nwdaf_registrations.list_for_ue(ue_id);
                if (!list.empty()) {
                    json arr = json::array();
                    for (const auto& r : list) {
                        arr.push_back(r);
                    }
                    sbi_gen::NwdafRegistrationInfo info{};
                    info.nwdafRegistrationList = arr.get<std::vector<sbi_gen::NwdafRegistration>>();
                    result.nwdafRegistration = info;
                }
            }
            json j = result;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0221): real, previously
    // undisclosed `SendRoutingInfoSm` custom operation -- composes `RoutingInfoSmResponse` from
    // the real SMSF/IP-SM-GW stores, the last open item in `Nudm_UECM`'s own Tier-B backlog.
    // ADR-1106: the SMS router or the IP-SM-GW in its place (sms_way.hpp). `ipSmGwGuidance` and
    // `mpsMsgIndication` are never set. Nobody has the user: 404 ABSENT_SUBSCRIBER_SM (TS 29.503
    // 5.3.2.13.2 step 2b).
    const udm::SmsRouterUse sms_router_use = [&config] {
        try {
            return udm::SmsRouterUse(config.at("sms_routing"));
        } catch (const std::exception& e) {
            nf_config::fatal(std::string("udm: sms_routing: ") + e.what());
        }
    }();
    sbi_core::http2::Client sms_client({.cert_path = CERTS_DIR "/udm/cert.pem",
                                        .key_path = CERTS_DIR "/udm/key.pem",
                                        .ca_path = CERTS_DIR "/ca/ca.crt",
                                        .verify = {}});
    const sms_routing::Send sms_send = [&sms_client](const auto& req) {
        return sms_client.send(req);
    };
    sms_routing::Finder sms_finder(sms_send, nrf_base_url, "UDM", std::chrono::seconds(60));
    server.add_route(
        "POST",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/send-routing-info-sm",
        [&smsf_3gpp_registrations,
         &smsf_non3gpp_registrations,
         &ip_sm_gw_registrations,
         &sms_router_use,
         &sms_send,
         &sms_finder,
         &send_routing_info_sm_counter,
         &resolve_supi](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::RoutingInfoSmRequest>(req, err);
            if (!body.has_value()) {
                return err;
            }
            // ADR-0842: the SMS-GMSC asks with the recipient's GPSI (TS 23.540 5.1.2 step 3); the
            // SMSF registered under the SUPI.
            const auto supi = resolve_supi(req.path_params.at("ueId"));
            if (!supi) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "no SUPI is associated with " +
                                                             req.path_params.at("ueId"),
                                                         "USER_NOT_FOUND");
            }
            const auto& ue_id = *supi;

            const auto way = udm::sms_way(sms_router_use,
                                          {.smsf_3gpp = smsf_3gpp_registrations.get(ue_id),
                                           .smsf_non_3gpp = smsf_non3gpp_registrations.get(ue_id),
                                           .ip_sm_gw = ip_sm_gw_registrations.get(ue_id)},
                                          req.path_params.at("ueId"),
                                          ue_id,
                                          sms_send,
                                          sms_finder);
            if (!way) {
                return way.error() == udm::SmsWayError::Absent
                           ? sbi_core::http2::problem_response(404,
                                                               "Not Found",
                                                               "no node has this user for SMS",
                                                               "ABSENT_SUBSCRIBER_SM")
                           : sbi_core::http2::problem_response(
                                 500,
                                 "Internal Server Error",
                                 "the node that takes SMS for this user does not work",
                                 "SYSTEM_FAILURE");
            }
            send_routing_info_sm_counter->Add(1);
            const json j = way->get<sbi_gen::RoutingInfoSmResponse>();
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0227): real, previously
    // undisclosed `Trigger P-CSCF Restoration` custom operation -- closes `Nudm_UECM`'s entire
    // remaining Tier-B backlog together with `GetLocationInfo`/`authTrigger` below. Real, confirmed
    // directly from the spec: this operation's own real `operationId` literally contains spaces
    // ("Trigger P-CSCF Restoration") -- an unusual but genuine value from the source YAML, not
    // normalized here. Path is `/restore-pcscf` with no `ueId` -- the target UE is identified by
    // `supi` in the request body instead. Real, disclosed simplification, same class as ADR-0207's
    // own SendSMS disclosure ("no real onward IP-SM-GW/SMSF relay wired -- the real ack is
    // NEF-level acceptance only"): this project has no real onward relay to the serving AMF (which
    // would itself need to carry out the actual P-CSCF restoration procedure toward the UE, TS
    // 23.380) -- accepting the request and confirming the SUPI has a known registration is genuine
    // work this UDM does; relaying the trigger onward is not wired. A `supi` with no known
    // registration at all is a real `404`.
    server.add_route("POST",
                     std::string(kUecmApiRoot) + "/restore-pcscf",
                     [&amf_registrations, &amf_non3gpp_registrations, &restore_pcscf_counter](
                         const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::TriggerRequest>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto& supi = body->supi;
                         if (!amf_registrations.serving(supi).has_value() &&
                             !amf_non3gpp_registrations.serving(supi).has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No AMF registration known for supi " + supi,
                                 "CONTEXT_NOT_FOUND");
                         }
                         restore_pcscf_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0227): real, previously
    // undisclosed `GetLocationInfo` -- unlike the two operations above/below, this one is a real,
    // complete, local composition, no external relay needed: `RegistrationLocationInfo`'s own
    // `amfInstanceId`/`guami`/`vgmlcAddress` fields already exist directly on the stored
    // `Amf3GppAccessRegistration`/`AmfNon3GppAccessRegistration` records (ADR-0215/ADR-0216) --
    // `plmnId` is genuinely derivable from `guami.plmnId` (TS 29.571's own `Guami` already embeds
    // a `PlmnId`, not a fabricated flattening), and `accessTypeList` is genuinely determined by
    // which of the two registration groups a UE has (3GPP vs non-3GPP access is exactly what
    // distinguishes them in the real spec, not an invented inference). A UE with neither
    // registration is a real `404`.
    server.add_route(
        "GET",
        std::string(kUecmApiRoot) + "/{ueId}/registrations/location",
        [&amf_registrations, &amf_non3gpp_registrations, &get_location_info_counter](
            const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            sbi_gen::LocationInfo_Nudm_UECM result{};
            if (auto v = amf_registrations.serving(ue_id); v.has_value()) {
                auto amf = v->get<sbi_gen::Amf3GppAccessRegistration>();
                sbi_gen::RegistrationLocationInfo loc{};
                loc.amfInstanceId = amf.amfInstanceId;
                loc.guami = amf.guami;
                // `Guami.plmnId` is the real, distinct `PlmnIdNid` type (mcc/mnc + optional SNPN
                // `nid`), while `RegistrationLocationInfo.plmnId` expects the plain
                // `PlmnId_CommonData` (mcc/mnc only) -- real, different schemas, not
                // interchangeable. Narrowing to mcc/mnc here is a real, disclosed simplification:
                // an SNPN's own `nid` is dropped since the target schema has no field for it.
                loc.plmnId = sbi_gen::PlmnId_CommonData{amf.guami.plmnId.mcc, amf.guami.plmnId.mnc};
                loc.vgmlcAddress = amf.vgmlcAddress;
                sbi_gen::AccessType_CommonData access_type{};
                access_type.value = sbi_gen::AccessType_CommonData::V3GPP_ACCESS;
                loc.accessTypeList = {access_type};
                result.registrationLocationInfoList.push_back(loc);
            }
            if (auto v = amf_non3gpp_registrations.serving(ue_id); v.has_value()) {
                auto amf = v->get<sbi_gen::AmfNon3GppAccessRegistration>();
                sbi_gen::RegistrationLocationInfo loc{};
                loc.amfInstanceId = amf.amfInstanceId;
                loc.guami = amf.guami;
                // See the identical real PlmnIdNid -> PlmnId_CommonData narrowing comment above.
                loc.plmnId = sbi_gen::PlmnId_CommonData{amf.guami.plmnId.mcc, amf.guami.plmnId.mnc};
                sbi_gen::AccessType_CommonData access_type{};
                access_type.value = sbi_gen::AccessType_CommonData::NON_3GPP_ACCESS;
                loc.accessTypeList = {access_type};
                result.registrationLocationInfoList.push_back(loc);
            }
            if (result.registrationLocationInfoList.empty()) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No AMF registration known for ueId " +
                                                             ue_id,
                                                         "CONTEXT_NOT_FOUND");
            }
            result.supi = ue_id;
            get_location_info_counter->Add(1);
            json j = result;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0227): real, previously
    // undisclosed `authTrigger` -- closes `Nudm_UECM`'s entire remaining Tier-B backlog. Real,
    // disclosed simplification, same class and rationale as `Trigger P-CSCF Restoration` above:
    // this project has no real onward relay to AUSF/the serving AMF to actually carry out primary
    // re-authentication (TS 33.501) -- accepting the request and confirming the ueId has a known
    // registration is genuine work; relaying the trigger onward is not wired. A ueId with no known
    // registration at all is a real `404`.
    server.add_route("GET",
                     std::string(kUecmApiRoot) + "/{ueId}/registrations/trigger-auth",
                     [&amf_registrations, &amf_non3gpp_registrations, &auth_trigger_counter](
                         const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::AuthTriggerInfo>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto ue_id = req.path_params.at("ueId");
                         if (!amf_registrations.serving(ue_id).has_value() &&
                             !amf_non3gpp_registrations.serving(ue_id).has_value()) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No AMF registration known for ueId " + ue_id,
                                 "CONTEXT_NOT_FOUND");
                         }
                         auth_trigger_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Nudm_SDM: subscriber data retrieval (ADR-0069, gap-closure Tier 1b: real UDR calls,
    // replacing the permanently-empty stub the file header originally disclosed) ---

    // Shared real-UDR-GET helper -- ue_id + servingPlmnId + the real provisioned-data sub-
    // resource segment ("am-data"/"smf-selection-subscription-data"/"sm-data") in, either a real
    // parsed JSON body or a real ProblemDetails Response out. A UE genuinely not seeded in UDR
    // (any SUPI other than this slice's own two real seeded test subscribers) now correctly 404s,
    // instead of the old stub's always-200-empty-body behavior.
    auto fetch_from_udr =
        [&udr_client, &udr_oauth, &udr_base_url](
            const std::string& ue_id,
            const std::string& serving_plmn_id,
            const std::string& segment) -> std::variant<json, sbi_core::http2::Response> {
        auto token = udr_oauth.get_bearer_token();
        if (!token.has_value()) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDM could not obtain a token for UDR: " +
                                                         token.error(),
                                                     "SYSTEM_FAILURE");
        }
        sbi_core::http2::ClientRequest udr_req;
        udr_req.method = "GET";
        udr_req.url = udr_base_url + kUdrApiRoot + "/subscription-data/" + seg(ue_id) + "/" +
                      seg(serving_plmn_id) + "/provisioned-data/" + segment;
        udr_req.headers.emplace("authorization", "Bearer " + *token);
        auto udr_resp = udr_client.send(udr_req);
        if (!udr_resp.has_value()) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDM could not reach UDR: " + udr_resp.error(),
                                                     "SYSTEM_FAILURE");
        }
        if (udr_resp->status == 404) {
            return sbi_core::http2::problem_response(404,
                                                     "Not Found",
                                                     "No provisioned " + segment + " for ueId " +
                                                         ue_id,
                                                     "DATA_NOT_FOUND");
        }
        if (udr_resp->status != 200) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDR returned unexpected status " +
                                                         std::to_string(udr_resp->status),
                                                     "SYSTEM_FAILURE");
        }
        try {
            return json::parse(udr_resp->body);
        } catch (const json::exception& e) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDR returned malformed JSON: " +
                                                         std::string(e.what()),
                                                     "SYSTEM_FAILURE");
        }
    };

    // LI IRI-POI (ADR-0475), disabled unless config/udm.json's li_poi.enabled is true -- same
    // pattern as nfs/amf/src/main.cpp's own li_poi construction. Built here, once fetch_from_udr
    // exists, so the subscription-data fetcher (UDMStartOfInterceptionWithRegisteredTarget's
    // uDMSubscriptionDataSets, event 2) can reuse the real UDR am-data call rather than a second
    // client. li_poi was declared earlier in this function so the route handlers above (which
    // capture it by reference) already compile; this assignment runs before server.start(), so
    // every one of them sees a fully-constructed object once requests actually arrive.
    if (config.contains("li_poi") && config.at("li_poi").value("enabled", false)) {
        const auto& lp = config.at("li_poi");
        li_poi::Config poi_cfg;
        poi_cfg.x1_bind_address = lp.at("x1_bind_address").get<std::string>();
        poi_cfg.x1_port = lp.at("x1_port").get<std::uint16_t>();
        poi_cfg.ne_identifier = lp.value("ne_identifier", std::string{"udm-poi"});
        poi_cfg.network_function_id = lp.value("network_function_id", udm_instance_id);
        poi_cfg.interception_point_id =
            lp.value("interception_point_id", std::string{"UDM-IRI-POI-1"});
        poi_cfg.mdf2_host = lp.at("mdf2_host").get<std::string>();
        poi_cfg.mdf2_port = lp.at("mdf2_port").get<std::uint16_t>();
        poi_cfg.mdf2_sni = lp.value("mdf2_sni", std::string{});
        poi_cfg.cert_path = CERTS_DIR "/udm/cert.pem";
        poi_cfg.key_path = CERTS_DIR "/udm/key.pem";
        poi_cfg.ca_path = CERTS_DIR "/ca/ca.crt";
        poi_cfg.x1_keepalive_p1_seconds = lp.value("x1_keepalive_p1_seconds", 60);
        poi_cfg.x1_keepalive_p2_seconds = lp.value("x1_keepalive_p2_seconds", 180);
        poi_cfg.x1_keepalive_p3_seconds = lp.value("x1_keepalive_p3_seconds", 300);
        poi_cfg.x1_allow_deactivate_all = lp.value("x1_allow_deactivate_all", true);
        udm::UdmLiPoi::SubscriptionDataFetcher fetch_am_data =
            [&fetch_from_udr](const std::string& supi) -> std::optional<std::string> {
            const auto result = fetch_from_udr(supi, kDefaultServingPlmnId, "am-data");
            if (!std::holds_alternative<json>(result)) {
                return std::nullopt;
            }
            return std::get<json>(result).dump();
        };
        li_poi = std::make_unique<udm::UdmLiPoi>(std::move(poi_cfg), std::move(fetch_am_data));
        li_poi->start();
    }

    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/am-data",
                     [&sdm_get_counter, &fetch_from_udr](const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         auto result =
                             fetch_from_udr(supi, resolve_serving_plmn_id(req), "am-data");
                         if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                             return *err;
                         }
                         return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
                     });

    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/smf-select-data",
                     [&sdm_get_counter, &fetch_from_udr](const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         auto result = fetch_from_udr(
                             supi, resolve_serving_plmn_id(req), "smf-selection-subscription-data");
                         if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                             return *err;
                         }
                         return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
                     });

    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/sm-data",
                     [&sdm_get_counter, &fetch_from_udr](const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         auto result =
                             fetch_from_udr(supi, resolve_serving_plmn_id(req), "sm-data");
                         if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                             return *err;
                         }
                         // SmSubsData (TS29503_Nudm_SDM.yaml) is an array, or an ExtendedSmSubsData
                         // object; the UDR's store holds one SessionManagementSubscriptionData.
                         auto& data = std::get<json>(result);
                         if (data.is_object() && !data.contains("sharedSmSubsDataIds")) {
                             data = json::array({data});
                         }
                         return sbi_core::http2::Response::json(200, data.dump());
                     });

    // Gap-closure (ADR-0228, Nudm_SDM group A): 4 more real individual-resource GET ops --
    // identical fetch_from_udr shape to am-data/smf-select-data/sm-data above, each backed by
    // UDR's own real individual provisioned-data route (TS29505_Subscription_Data.yaml, real
    // response schemas confirmed against TS29503_Nudm_SDM.yaml directly, not inferred from the
    // operationId).
    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/sms-data",
                     [&sdm_get_counter, &fetch_from_udr](const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         auto result =
                             fetch_from_udr(supi, resolve_serving_plmn_id(req), "sms-data");
                         if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                             return *err;
                         }
                         return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
                     });

    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/sms-mng-data",
                     [&sdm_get_counter, &fetch_from_udr](const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         auto result =
                             fetch_from_udr(supi, resolve_serving_plmn_id(req), "sms-mng-data");
                         if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                             return *err;
                         }
                         return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
                     });

    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/trace-data",
                     [&sdm_get_counter, &fetch_from_udr](const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         auto result =
                             fetch_from_udr(supi, resolve_serving_plmn_id(req), "trace-data");
                         if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                             return *err;
                         }
                         return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
                     });

    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/lcs-bca-data",
                     [&sdm_get_counter, &fetch_from_udr](const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         auto result =
                             fetch_from_udr(supi, resolve_serving_plmn_id(req), "lcs-bca-data");
                         if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                             return *err;
                         }
                         return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
                     });

    // Gap-closure (ADR-0228, Nudm_SDM group B): 9 real individual-resource GET ops whose data
    // exists in UDR's own real ProvisionedDataSets aggregate (ADR-0212, Nudr_DataRepository
    // QueryProvisionedData) but has no individual UDR REST route of its own -- genuinely distinct
    // from group A above, so a new shared helper: fetch the whole aggregate once (real, always
    // 200 per ADR-0212 -- a live view) and extract one named field, real-404ing here (not in UDR)
    // when that specific field is absent. Real, disclosed: none of these 9 ops expose a `plmn-id`
    // query param in TS29503_Nudm_SDM.yaml (unlike am-data/sm-data/etc above), yet UDR's aggregate
    // path requires servingPlmnId -- resolve_serving_plmn_id's existing kDefaultServingPlmnId
    // fallback (already used for other plmn-id-less callers in this file) is reused rather than
    // inventing new special-casing, matching this lab's already-established single-PLMN scope.
    auto fetch_from_udr_bulk_field =
        [&udr_client, &udr_oauth, &udr_base_url](
            const std::string& ue_id,
            const std::string& serving_plmn_id,
            const std::string& field_name) -> std::variant<json, sbi_core::http2::Response> {
        auto token = udr_oauth.get_bearer_token();
        if (!token.has_value()) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDM could not obtain a token for UDR: " +
                                                         token.error(),
                                                     "SYSTEM_FAILURE");
        }
        sbi_core::http2::ClientRequest udr_req;
        udr_req.method = "GET";
        udr_req.url = udr_base_url + kUdrApiRoot + "/subscription-data/" + seg(ue_id) + "/" +
                      seg(serving_plmn_id) + "/provisioned-data";
        udr_req.headers.emplace("authorization", "Bearer " + *token);
        auto udr_resp = udr_client.send(udr_req);
        if (!udr_resp.has_value()) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDM could not reach UDR: " + udr_resp.error(),
                                                     "SYSTEM_FAILURE");
        }
        if (udr_resp->status != 200) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDR returned unexpected status " +
                                                         std::to_string(udr_resp->status),
                                                     "SYSTEM_FAILURE");
        }
        json parsed;
        try {
            parsed = json::parse(udr_resp->body);
        } catch (const json::exception& e) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDR returned malformed JSON: " +
                                                         std::string(e.what()),
                                                     "SYSTEM_FAILURE");
        }
        if (!parsed.contains(field_name)) {
            return sbi_core::http2::problem_response(404,
                                                     "Not Found",
                                                     "No provisioned " + field_name + " for ueId " +
                                                         ue_id,
                                                     "DATA_NOT_FOUND");
        }
        return parsed.at(field_name);
    };

    // Gap-closure (ADR-0230/ADR-0233): a third real UDR-call shape, genuinely distinct from
    // `fetch_from_udr`/`fetch_from_udr_bulk_field` above -- some UDR resources are keyed by ueId
    // alone (no servingPlmnId in their path at all), matching those resources' own real spec
    // definition (no plmn-id query param, no servingPlmnId path segment). Shared across
    // GetEcrData/GetTimeSyncSubscriptionData/GetRangingSlPosData, all three confirmed by direct
    // schema read to share this exact real shape.
    auto fetch_from_udr_no_plmn =
        [&udr_client, &udr_oauth, &udr_base_url](
            const std::string& ue_id,
            const std::string& segment) -> std::variant<json, sbi_core::http2::Response> {
        auto token = udr_oauth.get_bearer_token();
        if (!token.has_value()) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDM could not obtain a token for UDR: " +
                                                         token.error(),
                                                     "SYSTEM_FAILURE");
        }
        sbi_core::http2::ClientRequest udr_req;
        udr_req.method = "GET";
        udr_req.url =
            udr_base_url + kUdrApiRoot + "/subscription-data/" + seg(ue_id) + "/" + segment;
        udr_req.headers.emplace("authorization", "Bearer " + *token);
        auto udr_resp = udr_client.send(udr_req);
        if (!udr_resp.has_value()) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDM could not reach UDR: " + udr_resp.error(),
                                                     "SYSTEM_FAILURE");
        }
        if (udr_resp->status == 404) {
            return sbi_core::http2::problem_response(404,
                                                     "Not Found",
                                                     "No provisioned " + segment + " for ueId " +
                                                         ue_id,
                                                     "DATA_NOT_FOUND");
        }
        if (udr_resp->status != 200) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDR returned unexpected status " +
                                                         std::to_string(udr_resp->status),
                                                     "SYSTEM_FAILURE");
        }
        try {
            return json::parse(udr_resp->body);
        } catch (const json::exception& e) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDR returned malformed JSON: " +
                                                         std::string(e.what()),
                                                     "SYSTEM_FAILURE");
        }
    };

    // Generic verbatim-method passthrough proxy to a UDR route, relaying UDR's own status and
    // JSON body untouched (including its ProblemDetails error bodies -- already the correct real
    // shape, no re-wrapping needed). Genuinely justified now (ADR-0237) that 3 distinct real
    // Nudm_PP-backing UDR resources (pp-data-store, 5g-vn-groups, mbs-group-membership) share this
    // identical direct-proxy shape, same "N call sites, one real shared helper" precedent
    // `fetch_from_udr_no_plmn` (ADR-0233) already established.
    auto proxy_to_udr = [&udr_client, &udr_oauth, &udr_base_url](
                            const std::string& method,
                            const std::string& udr_path,
                            const std::string& body) -> sbi_core::http2::Response {
        auto token = udr_oauth.get_bearer_token();
        if (!token.has_value()) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDM could not obtain a token for UDR: " +
                                                         token.error(),
                                                     "SYSTEM_FAILURE");
        }
        sbi_core::http2::ClientRequest udr_req;
        udr_req.method = method;
        udr_req.url = udr_base_url + kUdrApiRoot + udr_path;
        udr_req.headers.emplace("authorization", "Bearer " + *token);
        if (!body.empty()) {
            udr_req.headers.emplace("content-type", "application/json");
            udr_req.body = body;
        }
        auto udr_resp = udr_client.send(udr_req);
        if (!udr_resp.has_value()) {
            return sbi_core::http2::problem_response(500,
                                                     "Internal Server Error",
                                                     "UDM could not reach UDR: " + udr_resp.error(),
                                                     "SYSTEM_FAILURE");
        }
        sbi_core::http2::Response resp;
        resp.status = static_cast<int>(udr_resp->status);
        if (!udr_resp->body.empty()) {
            resp.headers.emplace("content-type", "application/json");
            resp.body = udr_resp->body;
        }
        return resp;
    };

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{ueId}/lcs-privacy-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto ue_id = req.path_params.at("ueId");
            auto result =
                fetch_from_udr_bulk_field(ue_id, resolve_serving_plmn_id(req), "lcsPrivacyData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/lcs-mo-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result =
                fetch_from_udr_bulk_field(supi, resolve_serving_plmn_id(req), "lcsMoData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/lcs-subscription-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr_bulk_field(
                supi, resolve_serving_plmn_id(req), "lcsSubscriptionData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/v2x-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr_bulk_field(supi, resolve_serving_plmn_id(req), "v2xData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/prose-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result =
                fetch_from_udr_bulk_field(supi, resolve_serving_plmn_id(req), "proseData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/5mbs-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr_bulk_field(
                supi, resolve_serving_plmn_id(req), "mbsSubscriptionData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    // Real, disclosed simplification: the spec's own optional `uc-purpose` query param (a filter
    // over UcSubscriptionData's own per-purpose list) is accepted-but-ignored here -- same
    // established precedent as UDR's own aggregate route already documents for its other
    // real-but-unhonored optional filter params (single-nssai/dnn/adjacent-plmns/ext-group-ids).
    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/uc-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr_bulk_field(supi, resolve_serving_plmn_id(req), "ucData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/a2x-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr_bulk_field(supi, resolve_serving_plmn_id(req), "a2xData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{ueId}/rangingsl-privacy-data",
        [&sdm_get_counter, &fetch_from_udr_bulk_field](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto ue_id = req.path_params.at("ueId");
            auto result = fetch_from_udr_bulk_field(
                ue_id, resolve_serving_plmn_id(req), "rangingSlPrivacyData");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    // Gap-closure (ADR-0230, Nudm_SDM group C1): 5 real ops, real data source confirmed by direct
    // read of TS29503_Nudm_SDM.yaml against this file's own already-stored data -- none needed a
    // new store.
    //
    // GetNSSAI (`GET /{supi}/nssai`) -- real, confirmed by direct schema read: `Nssai` is the
    // exact same schema as `AccessAndMobilitySubscriptionData.nssai` (both `$ref
    // '#/components/schemas/Nssai'`), so this is a real subset view into the already-fetched
    // am-data, not a new resource.
    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/nssai",
        [&sdm_get_counter, &fetch_from_udr](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr(supi, resolve_serving_plmn_id(req), "am-data");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            auto& am_data = std::get<json>(result);
            if (!am_data.contains("nssai")) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No provisioned nssai for ueId " + supi, "DATA_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, am_data.at("nssai").dump());
        });

    // GetUeCtxInAmfData (`GET /{supi}/ue-context-in-amf-data`) -- real, complete local composition
    // of `amfInfo` from the already-stored AMF 3GPP/non-3GPP registration records, same
    // amfInstanceId/guami/accessType pattern ADR-0227's GetLocationInfo already established. Real,
    // disclosed gap: `epsInterworkingInfo` has no data source anywhere in this file (no EPS/N26
    // interworking state is tracked) -- omitted, not fabricated. Real, honest: `UeContextInAmfData`
    // has no required fields at all, so this is always a real `200` (never a fabricated `404`);
    // `amfInfo` itself is omitted (not an empty array) when neither registration exists, since the
    // real schema's own `minItems: 1` on that field forbids an empty array.
    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/ue-context-in-amf-data",
                     [&sdm_get_counter, &amf_registrations, &amf_non3gpp_registrations](
                         const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         std::vector<sbi_gen::AmfInfo_Nudm_SDM> amf_info_list;
                         if (auto v = amf_registrations.serving(supi); v.has_value()) {
                             auto amf = v->get<sbi_gen::Amf3GppAccessRegistration>();
                             sbi_gen::AmfInfo_Nudm_SDM info{};
                             info.amfInstanceId = amf.amfInstanceId;
                             info.guami = amf.guami;
                             sbi_gen::AccessType_CommonData access_type{};
                             access_type.value = sbi_gen::AccessType_CommonData::V3GPP_ACCESS;
                             info.accessType = access_type;
                             amf_info_list.push_back(info);
                         }
                         if (auto v = amf_non3gpp_registrations.serving(supi); v.has_value()) {
                             auto amf = v->get<sbi_gen::AmfNon3GppAccessRegistration>();
                             sbi_gen::AmfInfo_Nudm_SDM info{};
                             info.amfInstanceId = amf.amfInstanceId;
                             info.guami = amf.guami;
                             sbi_gen::AccessType_CommonData access_type{};
                             access_type.value = sbi_gen::AccessType_CommonData::NON_3GPP_ACCESS;
                             info.accessType = access_type;
                             amf_info_list.push_back(info);
                         }
                         sbi_gen::UeContextInAmfData result{};
                         if (!amf_info_list.empty()) {
                             result.amfInfo = amf_info_list;
                         }
                         json j = result;
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    // GetUeCtxInSmfData (`GET /{supi}/ue-context-in-smf-data`) -- real, near-complete local
    // composition of `pduSessions` from the already-stored SmfRegistrationStore (its own
    // `smfInstanceId`/`plmnId`/`singleNssai`/`dnn` fields are a real superset of `PduSession`'s
    // schema, confirmed by direct read of both TS29503_Nudm_SDM.yaml's `PduSession` and
    // TS29503_Nudm_UECM.yaml's `SmfRegistration`). Real, disclosed narrowing: `PduSession.dnn` is
    // required while `SmfRegistration.dnn` is optional -- a stored registration with no `dnn` (a
    // real, valid `SmfRegistration` per its own schema, e.g. this project's own
    // SmfRegistrationLifecycle test data) cannot be represented as a valid `PduSession` without
    // fabricating the field, so that entry is skipped rather than invented. Real, disclosed gap:
    // `pgwInfo`/`emergencyInfo` have no data source anywhere in this file -- omitted. Real, honest:
    // `UeContextInSmfData` has no required fields, always a real `200`.
    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/ue-context-in-smf-data",
                     [&sdm_get_counter, &smf_registrations](const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         json pdu_sessions = json::object();
                         for (const auto& reg_json : smf_registrations.list_for_ue(supi)) {
                             auto reg = reg_json.get<sbi_gen::SmfRegistration>();
                             if (!reg.dnn.has_value()) {
                                 continue;
                             }
                             sbi_gen::PduSession session{};
                             session.dnn = *reg.dnn;
                             session.smfInstanceId = reg.smfInstanceId;
                             session.plmnId = reg.plmnId;
                             session.singleNssai = reg.singleNssai;
                             pdu_sessions[std::to_string(reg.pduSessionId)] = session;
                         }
                         json result = json::object();
                         if (!pdu_sessions.empty()) {
                             result["pduSessions"] = pdu_sessions;
                         }
                         return sbi_core::http2::Response::json(200, result.dump());
                     });

    // GetUeCtxInSmsfData (`GET /{supi}/ue-context-in-smsf-data`) -- real, COMPLETE local
    // composition from the already-stored SMSF 3GPP/non-3GPP registration records: `SmsfInfo`'s
    // own `smsfInstanceId`/`plmnId`/`smsfSetId` fields are an exact 1:1 match with
    // `SmsfRegistration`'s own fields (confirmed by direct read of both schemas), no gap. Real,
    // honest: `UeContextInSmsfData` has no required fields, always a real `200`.
    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/{supi}/ue-context-in-smsf-data",
                     [&sdm_get_counter, &smsf_3gpp_registrations, &smsf_non3gpp_registrations](
                         const sbi_core::http2::Request& req) {
                         sdm_get_counter->Add(1);
                         const auto supi = req.path_params.at("supi");
                         sbi_gen::UeContextInSmsfData result{};
                         if (auto v = smsf_3gpp_registrations.get(supi); v.has_value()) {
                             auto smsf = v->get<sbi_gen::SmsfRegistration>();
                             sbi_gen::SmsfInfo_Nudm_SDM info{};
                             info.smsfInstanceId = smsf.smsfInstanceId;
                             info.plmnId = smsf.plmnId;
                             info.smsfSetId = smsf.smsfSetId;
                             result.smsfInfo3GppAccess = info;
                         }
                         if (auto v = smsf_non3gpp_registrations.get(supi); v.has_value()) {
                             auto smsf = v->get<sbi_gen::SmsfRegistration>();
                             sbi_gen::SmsfInfo_Nudm_SDM info{};
                             info.smsfInstanceId = smsf.smsfInstanceId;
                             info.plmnId = smsf.plmnId;
                             info.smsfSetId = smsf.smsfSetId;
                             result.smsfInfoNon3GppAccess = info;
                         }
                         json j = result;
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    // GetEcrData (`GET /{supi}/am-data/ecr-data`) -- real, confirmed by direct schema read:
    // `EnhancedCoverageRestrictionData` (`{plmnEcInfoList}`) is an exact match for UDR's own
    // already-live `coverage-restriction-data` resource (ADR-0102/ADR-0106).
    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/am-data/ecr-data",
        [&sdm_get_counter, &fetch_from_udr_no_plmn](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr_no_plmn(supi, "coverage-restriction-data");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    // Gap-closure (ADR-0233, Nudm_SDM group C2): GetTimeSyncSubscriptionData
    // (`GET /{supi}/time-sync-data`) and GetRangingSlPosData (`GET /{supi}/ranging-slpos-data`) --
    // real, confirmed by direct read of both TS29503_Nudm_SDM.yaml (these two ops) and
    // nfs/udr/src/main.cpp (its own real `time-sync-data`/`ranging-slpos-data` routes,
    // ADR-0131/ADR-0136, already live and seeded -- corrects ADR-0230's own scoping note, which
    // incorrectly assumed these needed brand-new UDR-side work; UDR already had both). Same
    // ueId-only-keyed shape as GetEcrData above.
    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/time-sync-data",
        [&sdm_get_counter, &fetch_from_udr_no_plmn](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr_no_plmn(supi, "time-sync-data");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{supi}/ranging-slpos-data",
        [&sdm_get_counter, &fetch_from_udr_no_plmn](const sbi_core::http2::Request& req) {
            sdm_get_counter->Add(1);
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr_no_plmn(supi, "ranging-slpos-data");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            return sbi_core::http2::Response::json(200, std::get<json>(result).dump());
        });

    // Gap-closure (ADR-0234): SorAckInfo/UpuAck/`S-NSSAIs Ack`/`CAG Ack` -- 4 real, structurally
    // identical accept-and-validate ops (real spec operationIds for the latter two literally
    // contain spaces, not normalized here, same precedent as ADR-0227's own `Trigger P-CSCF
    // Restoration`). Each is `PUT /{supi}/am-data/<x>-ack`, real body `AcknowledgeInfo` (required
    // `provisioningTime`), real `204`. Real, disclosed non-relay, same class as ADR-0227's own
    // `Trigger P-CSCF Restoration`/`authTrigger` disclosure: no real onward relay to AUSF's own
    // SoR-Protection/UPU-Protection service exists in this build to actually consume these acks,
    // so this project accepts and validates (a real existence check against the same UDR am-data
    // probe `GetAmData`/`Nudm_MT`'s own `GetLocationInfo`-adjacent ops already use) without
    // forwarding. That non-relay disclosure is still accurate: AUSF computes `sorXmacIue` but has
    // no endpoint that consumes a UE ack, so there is genuinely nothing to forward these to.
    //
    // `Update SOR Info` (the 5th op in this group) remains deferred -- but ADR-0257 RE-EXAMINED
    // ADR-0234's stated reasons and BOTH were wrong:
    //   * "no real per-UE CounterSoR state machine (TS 33.501 6.14.2.3) exists anywhere in this
    //     build" -- it does, in AUSF, which is where it architecturally belongs because AUSF owns
    //     KAUSF: `kausf_store.use_counter()` in nfs/ausf/src/main.cpp, including real wrap-around
    //     suspension per that exact clause.
    //   * "real steering-of-roaming list content is missing" -- true, but not blocking:
    //     `steeringContainer` is OPTIONAL in both `SorInfo` (TS29503_Nudm_SDM.yaml) and in AUSF's
    //     own `Nausf_SoRProtection` request, and `SorInfo` requires only `ackInd` +
    //     `provisioningTime`. TS 33.501 Annex A.17 explicitly makes the Steering Info List an
    //     optional P2.
    // The REAL blocker, which ADR-0234 did not identify: the relay UDM would have to make is
    // `POST /{supi}/ue-sor` to AUSF, and AUSF (correctly, and already disclosed in its own file)
    // REQUIRES a `sorHeader` because AUSF-side construction of it is out of scope. Building that
    // header is TS 24.501 clause 9.11.3.51 -- a NAS-layer bit encoding. **TS 24.501 is not in
    // `specs/`, and no SOR transparent container exists anywhere in this project's NAS codec.**
    // Constructing it would be inventing a wire encoding, which is the one thing this project
    // never does. Deferred on missing spec material, the same class as ADR-0104's AUSF ProSe
    // deferral -- and now with an accurate reason instead of a stale one.
    for (const std::string segment : {"sor-ack", "upu-ack", "subscribed-snssais-ack", "cag-ack"}) {
        server.add_route(
            "PUT",
            std::string(kSdmApiRoot) + "/{supi}/am-data/" + segment,
            [&fetch_from_udr, &sdm_ack_counter](const sbi_core::http2::Request& req) {
                sbi_core::http2::Response err;
                auto body = sbi_core::http2::parse_json_body<sbi_gen::AcknowledgeInfo>(req, err);
                if (!body.has_value()) {
                    return err;
                }
                const auto supi = req.path_params.at("supi");
                auto result = fetch_from_udr(supi, resolve_serving_plmn_id(req), "am-data");
                if (auto* udr_err = std::get_if<sbi_core::http2::Response>(&result)) {
                    return *udr_err;
                }
                sdm_ack_counter->Add(1);
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            });
    }

    // --- ADR-0876: a change at the UDR reaches the NFs that subscribed to it ---

    // TS 29.505 onDataChange -> TS 29.503 datachangeNotification (5.2.2.5.2). Answered at once; the
    // subscribers are told on a thread of its own, in the order in which the changes came.
    boost::asio::thread_pool sdm_notify_pool(1);
    auto sdm_notify_counter = meter->CreateUInt64Counter(
        "udm_sdm_notify_total", "Data change notifications the subscribers took");
    server.add_route(
        "POST",
        kDataChangeCallback,
        [&sdm_subscriptions, &notify_client, &sdm_notify_pool, &sdm_notify_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body = sbi_core::http2::parse_json_body<sbi_gen::DataChangeNotify>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const json change = *body;
            const auto ue_id = change.value("ueId", std::string());
            for (const auto& [id, subscription] : sdm_subscriptions.of_ue(ue_id)) {
                json items = json::array();
                for (const auto& item : change.value("notifyItems", json::array())) {
                    // The UDR's ".../provisioned-data/sm-data" is the UDM's ".../{supi}/sm-data".
                    const auto resource = item.value("resourceId", std::string());
                    const auto name = resource.substr(resource.rfind('/') + 1);
                    for (const auto& uri : subscription.data.at("monitoredResourceUris")) {
                        const auto monitored = uri.get<std::string>();
                        const auto path = monitored.substr(0, monitored.find('?'));
                        if (!name.empty() && path.ends_with("/" + name)) {
                            items.push_back({{"resourceId", monitored},
                                             {"changes", item.value("changes", json::array())}});
                            break;
                        }
                    }
                }
                if (items.empty()) {
                    continue;
                }
                sbi_core::http2::ClientRequest notify;
                notify.method = "POST";
                notify.url = subscription.data.at("callbackReference").get<std::string>();
                notify.headers.emplace("content-type", "application/json");
                notify.body = json{{"notifyItems", items}, {"subscriptionId", id}}.dump();
                boost::asio::post(
                    sdm_notify_pool, [&notify_client, &sdm_notify_counter, notify, id] {
                        const auto resp = notify_client.send(notify);
                        if (resp.has_value() && resp->status / 100 == 2) {
                            sdm_notify_counter->Add(1);
                            return;
                        }
                        spdlog::warn("udm: data change for {} not delivered to {}: {}",
                                     id,
                                     notify.url,
                                     resp.has_value() ? std::to_string(resp->status)
                                                      : resp.error());
                    });
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // A notification carries no access token (TS 33.501 13.4.1.0).
        sbi_core::http2::RouteAuth::None);

    // --- Nudm_SDM: notification subscriptions ---

    server.add_route(
        "POST",
        std::string(kSdmApiRoot) + "/{ueId}/sdm-subscriptions",
        [&sdm_subscriptions, &sdm_subscribe_counter, subscription_max_lifetime](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SdmSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_id = req.path_params.at("ueId");
            json data = *body;
            udm::Clock::time_point expires_at;
            try {
                expires_at = confirm_expiry_in(data, sdm_expires_at(), subscription_max_lifetime);
            } catch (const std::invalid_argument& e) {
                return expiry_problem(e, sdm_expires_at());
            }
            const auto id = sdm_subscriptions.create(
                udm::SdmSubscriptionEntry{.ue_id = ue_id, .data = data, .expires_at = expires_at},
                req.token_sub);
            if (!id) {
                return store_full("SDM subscriptions");
            }
            sdm_subscribe_counter->Add(1);

            json j = data;
            j["subscriptionId"] = *id;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace(
                "location", std::string(kSdmApiRoot) + "/" + ue_id + "/sdm-subscriptions/" + *id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route("DELETE",
                     std::string(kSdmApiRoot) + "/{ueId}/sdm-subscriptions/{subscriptionId}",
                     [&sdm_subscriptions](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         const auto subscription_id = req.path_params.at("subscriptionId");
                         auto existing = sdm_subscriptions.get(subscription_id);
                         if (!existing.has_value() || existing->ue_id != ue_id) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such SDM subscription",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sdm_subscriptions.remove(subscription_id);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // Gap-closure (ADR-0232, task #169): Modify -- real RFC 7396 JSON Merge Patch
    // (`application/merge-patch+json`, `SdmSubsModification`), same merge-patch shape already used
    // throughout this file for registration resources. Real response is a `oneOf`
    // (`SdmSubscription` | `PatchResult`) -- returning the full merged `SdmSubscription` is a real,
    // valid response per that `oneOf`, same precedent this file's other merge-patch routes use.
    server.add_route(
        "PATCH",
        std::string(kSdmApiRoot) + "/{ueId}/sdm-subscriptions/{subscriptionId}",
        [&sdm_subscriptions, &sdm_subscription_modify_counter, subscription_max_lifetime](
            const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            const auto subscription_id = req.path_params.at("subscriptionId");
            std::optional<udm::SdmSubscriptionEntry> patched;
            try {
                patched = sdm_subscriptions.merge_patch(
                    subscription_id, ue_id, json::parse(req.body), [&](json& doc) {
                        return confirm_expiry_in(doc, sdm_expires_at(), subscription_max_lifetime);
                    });
            } catch (const std::invalid_argument& e) {
                return expiry_problem(e, sdm_expires_at());
            }
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such SDM subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            sdm_subscription_modify_counter->Add(1);
            json j = patched->data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // --- Nudm_SDM: shared-data group (ADR-0235, task #169) -- real, genuinely NOT per-UE, unlike
    // every other Nudm_SDM resource above. Confirmed by direct read of both TS29503_Nudm_SDM.yaml
    // and nfs/udr/src/main.cpp's own real routes: UDR already has GetIndividualSharedData and
    // GetGroupIdentifiers fully live (ADR-0110/ADR-0140) -- this closes the UDM-side wiring for
    // both, plus GetSharedData (the real bulk/collection op UDR itself never implemented, per
    // ADR-0110's own disclosed gap) composed here by calling UDR's individual route once per real
    // `shared-data-ids` entry rather than needing a new UDR-side bulk endpoint, and the 3
    // subscription-CRUD ops via a new UDM-local SharedDataSubscriptionStore (same shape as
    // SdmSubscriptionStore minus ue_id ownership, since shared-data subscriptions are genuinely
    // global). ---

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/shared-data/{sharedDataId}",
        [&udr_client, &udr_oauth, &udr_base_url, &shared_data_get_counter](
            const sbi_core::http2::Request& req) {
            const auto shared_data_id = req.path_params.at("sharedDataId");
            auto token = udr_oauth.get_bearer_token();
            if (!token.has_value()) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDM could not obtain a token for UDR: " +
                                                             token.error(),
                                                         "SYSTEM_FAILURE");
            }
            sbi_core::http2::ClientRequest udr_req;
            udr_req.method = "GET";
            udr_req.url = udr_base_url + kUdrApiRoot + "/subscription-data/shared-data/" +
                          seg(shared_data_id);
            udr_req.headers.emplace("authorization", "Bearer " + *token);
            auto udr_resp = udr_client.send(udr_req);
            if (!udr_resp.has_value()) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDM could not reach UDR: " +
                                                             udr_resp.error(),
                                                         "SYSTEM_FAILURE");
            }
            if (udr_resp->status == 404) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No shared data for sharedDataId " +
                                                             shared_data_id,
                                                         "DATA_NOT_FOUND");
            }
            if (udr_resp->status != 200) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDR returned unexpected status " +
                                                             std::to_string(udr_resp->status),
                                                         "SYSTEM_FAILURE");
            }
            shared_data_get_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", "application/json");
            resp.body = udr_resp->body;
            return resp;
        });

    // GetSharedData: real bulk retrieval composed from N real individual UDR calls (UDR itself
    // never implemented a bulk route, ADR-0110's own disclosed gap). Real, disclosed: an id that
    // individually 404s at UDR is simply omitted from the result array rather than failing the
    // whole request -- the real response schema (`array of SharedData`) has no `minItems`/
    // completeness constraint, so a partial result for a partially-known id set is a real, valid
    // response, not an invented one.
    server.add_route("GET",
                     std::string(kSdmApiRoot) + "/shared-data",
                     [&udr_client, &udr_oauth, &udr_base_url, &shared_data_get_counter](
                         const sbi_core::http2::Request& req) {
                         const auto ids_it = req.query_params.find("shared-data-ids");
                         if (ids_it == req.query_params.end()) {
                             return sbi_core::http2::problem_response(
                                 400,
                                 "Bad Request",
                                 "shared-data-ids is required",
                                 "MANDATORY_IE_MISSING",
                                 {sbi_core::invalid_query_param("shared-data-ids")});
                         }
                         auto token = udr_oauth.get_bearer_token();
                         if (!token.has_value()) {
                             return sbi_core::http2::problem_response(
                                 500,
                                 "Internal Server Error",
                                 "UDM could not obtain a token for UDR: " + token.error(),
                                 "SYSTEM_FAILURE");
                         }
                         json result = json::array();
                         for (const auto& shared_data_id :
                              sbi_core::http2::split_form_array(ids_it->second)) {
                             sbi_core::http2::ClientRequest udr_req;
                             udr_req.method = "GET";
                             udr_req.url = udr_base_url + kUdrApiRoot +
                                           "/subscription-data/shared-data/" + seg(shared_data_id);
                             udr_req.headers.emplace("authorization", "Bearer " + *token);
                             auto udr_resp = udr_client.send(udr_req);
                             if (!udr_resp.has_value() || udr_resp->status != 200) {
                                 continue;
                             }
                             try {
                                 result.push_back(json::parse(udr_resp->body));
                             } catch (const json::exception&) {
                                 continue;
                             }
                         }
                         shared_data_get_counter->Add(1);
                         return sbi_core::http2::Response::json(200, result.dump());
                     });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/group-data/group-identifiers",
        [&udr_client, &udr_oauth, &udr_base_url, &group_identifiers_get_counter](
            const sbi_core::http2::Request& req) {
            const auto ext_it = req.query_params.find("ext-group-id");
            const auto int_it = req.query_params.find("int-group-id");
            if (ext_it == req.query_params.end() && int_it == req.query_params.end()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "At least one of ext-group-id or int-group-id is required",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_query_param(
                         "ext-group-id", "one of ext-group-id or int-group-id is required"),
                     sbi_core::invalid_query_param(
                         "int-group-id", "one of ext-group-id or int-group-id is required")});
            }
            auto token = udr_oauth.get_bearer_token();
            if (!token.has_value()) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDM could not obtain a token for UDR: " +
                                                             token.error(),
                                                         "SYSTEM_FAILURE");
            }
            sbi_core::http2::ClientRequest udr_req;
            udr_req.method = "GET";
            udr_req.url =
                udr_base_url + kUdrApiRoot + "/subscription-data/group-data/" +
                std::string("group-identifiers") + "?" +
                (ext_it != req.query_params.end()
                     ? "ext-group-id=" + sbi_core::uri::encode_query_value(ext_it->second)
                     : "int-group-id=" + sbi_core::uri::encode_query_value(int_it->second));
            udr_req.headers.emplace("authorization", "Bearer " + *token);
            auto udr_resp = udr_client.send(udr_req);
            if (!udr_resp.has_value()) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDM could not reach UDR: " +
                                                             udr_resp.error(),
                                                         "SYSTEM_FAILURE");
            }
            if (udr_resp->status == 404) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No Group Identifiers found", "GROUP_IDENTIFIER_NOT_FOUND");
            }
            if (udr_resp->status != 200) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDR returned unexpected status " +
                                                             std::to_string(udr_resp->status),
                                                         "SYSTEM_FAILURE");
            }
            group_identifiers_get_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", "application/json");
            resp.body = udr_resp->body;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kSdmApiRoot) + "/shared-data-subscriptions",
        [&shared_data_subscriptions, &shared_data_subscribe_counter, subscription_max_lifetime](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SdmSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            json j = *body;
            udm::Clock::time_point expires_at;
            try {
                expires_at = confirm_expiry_in(j, sdm_expires_at(), subscription_max_lifetime);
            } catch (const std::invalid_argument& e) {
                return expiry_problem(e, sdm_expires_at());
            }
            const auto id = shared_data_subscriptions.create(j, expires_at, req.token_sub);
            if (!id) {
                return store_full("shared-data subscriptions");
            }
            shared_data_subscribe_counter->Add(1);
            json j2 = j;
            j2["subscriptionId"] = *id;
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kSdmApiRoot) + "/shared-data-subscriptions/" + *id);
            resp.body = j2.dump();
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kSdmApiRoot) + "/shared-data-subscriptions/{subscriptionId}",
        [&shared_data_subscriptions](const sbi_core::http2::Request& req) {
            const auto subscription_id = req.path_params.at("subscriptionId");
            if (!shared_data_subscriptions.get(subscription_id).has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such shared-data subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            shared_data_subscriptions.remove(subscription_id);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kSdmApiRoot) + "/shared-data-subscriptions/{subscriptionId}",
        [&shared_data_subscriptions, &shared_data_modify_counter, subscription_max_lifetime](
            const sbi_core::http2::Request& req) {
            const auto subscription_id = req.path_params.at("subscriptionId");
            std::optional<json> patched;
            try {
                patched = shared_data_subscriptions.merge_patch(
                    subscription_id, json::parse(req.body), [&](json& doc) {
                        return confirm_expiry_in(doc, sdm_expires_at(), subscription_max_lifetime);
                    });
            } catch (const std::invalid_argument& e) {
                return expiry_problem(e, sdm_expires_at());
            }
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such shared-data subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            shared_data_modify_counter->Add(1);
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    // --- Nudm_SDM: identifier-lookup group (ADR-0236, task #169) -- real, genuinely bounded: the
    // forward direction (given a SUPI, find its GPSI) is closed using the real `gpsis` field on
    // AccessAndMobilitySubscriptionData (ADR-0236's own UDR seed-data addition). The reverse
    // direction (given a GPSI, find its SUPI) is a real, disclosed gap -- it would need either a
    // query-by-gpsi capability that does not exist anywhere in the real Nudr_DR API (checked, not
    // assumed: no such resource in TS29504_Nudr_DR.yaml/TS29505_Subscription_Data.yaml), or UDM
    // maintaining its own duplicate subscriber index, and this project's NFs talk only over SBI
    // (CLAUDE.md), so neither is available. Real 404/omission, not a fabricated translation. ---

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/{ueId}/id-translation-result",
        [&fetch_from_udr, &id_translation_counter, &resolve_supi, &af_identifiers](
            const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            if (!is_supi_shaped(ue_id)) {
                // ADR-0498: GPSI -> SUPI via the UDR's Identity Data (resolve_supi, ADR-0842).
                const auto supi = resolve_supi(ue_id);
                if (!supi) {
                    return sbi_core::http2::problem_response(
                        404, "Not Found", "no SUPI is associated with " + ue_id, "USER_NOT_FOUND");
                }
                sbi_gen::IdTranslationResult out;
                out.supi = *supi;
                out.gpsi = ue_id;
                id_translation_counter->Add(1);
                return sbi_core::http2::Response::json(200, json(out).dump());
            }
            auto result = fetch_from_udr(ue_id, resolve_serving_plmn_id(req), "am-data");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            const auto& am_data = std::get<json>(result);
            sbi_gen::IdTranslationResult out;
            out.supi = ue_id;
            // TS 29.503 5.2.2.2.10: an External Identifier for this AF only (ADR-1063).
            const auto param = [&req](const char* name) {
                const auto it = req.query_params.find(name);
                return it == req.query_params.end() ? std::string{} : it->second;
            };
            if (param("requested-gpsi-type") == "EXT_ID") {
                const auto af =
                    json::array({param("af-id"), param("mtc-provider-info"), param("app-port-id")});
                out.gpsi = af_identifiers.make(ue_id, af.dump());
                id_translation_counter->Add(1);
                return sbi_core::http2::Response::json(200, json(out).dump());
            }
            if (am_data.contains("gpsis") && am_data.at("gpsis").is_array() &&
                !am_data.at("gpsis").empty()) {
                out.gpsi = am_data.at("gpsis").at(0).get<std::string>();
            }
            id_translation_counter->Add(1);
            json j = out;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "GET",
        std::string(kSdmApiRoot) + "/multiple-identifiers",
        [&fetch_from_udr, &id_translation_counter](const sbi_core::http2::Request& req) {
            json ue_id_gpsi_list = json::object();
            const auto supi_list_it = req.query_params.find("supi-list");
            if (supi_list_it != req.query_params.end()) {
                for (const auto& supi : sbi_core::http2::split_form_array(supi_list_it->second)) {
                    auto result = fetch_from_udr(supi, resolve_serving_plmn_id(req), "am-data");
                    if (std::get_if<sbi_core::http2::Response>(&result) != nullptr) {
                        continue;
                    }
                    const auto& am_data = std::get<json>(result);
                    if (am_data.contains("gpsis") && am_data.at("gpsis").is_array() &&
                        !am_data.at("gpsis").empty()) {
                        ue_id_gpsi_list[supi] = json{{"gpsiList", am_data.at("gpsis")}};
                    }
                }
            }
            sbi_gen::UeIdentifiers out;
            if (!ue_id_gpsi_list.empty()) {
                out.ueIdGpsiList = ue_id_gpsi_list;
            }
            id_translation_counter->Add(1);
            json j = out;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // --- Nudm_UEAU: authentication data generation + confirmation ---

    // ADR-0908: the realms of credentials holders with an AAA server.
    const auto aaa_realms = config.value("aaa_realms", std::vector<std::string>{});
    // The answer for a SUPI that has no subscription here, nothing when it has one.
    const auto without_subscription =
        [&fetch_from_udr](
            const std::string& supi,
            const sbi_core::http2::Request& req) -> std::optional<sbi_core::http2::Response> {
        auto found = fetch_from_udr(supi, resolve_serving_plmn_id(req), "am-data");
        const auto* error = std::get_if<sbi_core::http2::Response>(&found);
        if (error == nullptr) {
            return std::nullopt;
        }
        return error->status == 404
                   ? sbi_core::http2::problem_response(
                         404, "Not Found", "no subscription of " + supi, "USER_NOT_FOUND")
                   : *error;
    };

    server.add_route(
        "POST",
        std::string(kUeauApiRoot) + "/{supiOrSuci}/security-information/generate-auth-data",
        [&sidf,
         &auth_subscriptions,
         &generate_auth_data_counter,
         &li_poi,
         &aaa_realms,
         &without_subscription](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AuthenticationInfoRequest_Nudm_UEAU>(req,
                                                                                               err);
            if (!body.has_value()) {
                return err;
            }
            const auto raw_supi_or_suci = req.path_params.at("supiOrSuci");
            const auto deconcealed = sidf.open(raw_supi_or_suci);
            if (!deconcealed.has_value()) {
                return suci_not_deconcealed(raw_supi_or_suci);
            }
            const auto supi_or_suci = *deconcealed;

            // ADR-0912, TS 33.501 S.3.2 step 7.
            const bool nswo = body->nswoInd.value_or(false);
            const auto no_nswo = [] {
                return sbi_core::http2::problem_response(
                    403, "Forbidden", "NSWO is not in the subscription", "AUTHENTICATION_REJECTED");
            };
            // ADR-0908, TS 33.501 I.2.2.2.2 steps 4 and 5: the credentials holder of this realm
            // runs the authentication with its AAA server.
            if (supi_or_suci.starts_with("nai-")) {
                if (nswo) {
                    return no_nswo(); // annex I.10.5, for SNPNs, is not built
                }
                const auto at = supi_or_suci.rfind('@');
                if (!is_usable_nai(supi_or_suci) ||
                    std::ranges::find(aaa_realms, supi_or_suci.substr(at + 1)) ==
                        aaa_realms.end()) {
                    return sbi_core::http2::problem_response(
                        404, "Not Found", "no such user: " + supi_or_suci, "USER_NOT_FOUND");
                }
                if (!is_anonymous_nai(supi_or_suci)) {
                    if (auto refused = without_subscription(supi_or_suci, req)) {
                        return *refused;
                    }
                }
                sbi_gen::AuthenticationInfoResult_Nudm_UEAU external{};
                external.supi = supi_or_suci;
                external.authType.value = sbi_gen::AuthType_Nudm_UEAU::NONE;
                external.authAaa = true;
                generate_auth_data_counter->Add(1);
                return sbi_core::http2::Response::json(200, json(external).dump());
            }

            // SQN resynchronisation (TS 33.102 §6.3.3, ADR-0037): if AUSF forwarded resync info
            // (a UE's earlier AuthenticationFailure carried AUTS), verify+apply it BEFORE the
            // normal get_and_advance_sqn() read below -- otherwise the vector this call is about
            // to generate would still use the stale, already-desynced SQN.
            if (const auto refused =
                    resynchronise(auth_subscriptions, body->resynchronizationInfo, supi_or_suci)) {
                return *refused;
            }

            auto sub = auth_subscriptions.get_and_advance_sqn(supi_or_suci);
            if (!sub.has_value()) {
                return auth_data_problem(sub.error(), supi_or_suci);
            }

            const auto rand = aka_crypto::generate_rand();
            const auto mac_a = aka_crypto::f1(sub->opc, sub->k, rand, sub->sqn, sub->amf);
            const auto out = aka_crypto::f2345(sub->opc, sub->k, rand);
            const auto sqn_xor_ak_value = aka_crypto::sqn_xor_ak(sub->sqn, out.ak);

            std::array<uint8_t, 16> autn{};
            std::copy(sqn_xor_ak_value.begin(), sqn_xor_ak_value.end(), autn.begin());
            std::copy(sub->amf.begin(), sub->amf.end(), autn.begin() + 6);
            std::copy(mac_a.begin(), mac_a.end(), autn.begin() + 8);

            sbi_gen::AuthenticationInfoResult_Nudm_UEAU result{};
            result.supi = supi_or_suci;
            if (nswo && !sub->nswo_allowed) {
                return no_nswo();
            }
            // ADR-0495, TS 33.535 6.1 step 2: "If the AKMA indication is included, the UDM shall
            // also include the RID of the UE" -- the subscription's routingId, else the TS 23.003
            // 2.2B default "0".
            if (sub->akma_allowed && !nswo) { // no KAUSF, so no AKMA either
                result.akmaInd = true;
                result.routingId = sub->routing_id.empty() ? "0" : sub->routing_id;
            }

            const bool eap_aka_prime = nswo || sub->authentication_method == "EAP_AKA_PRIME";
            if (eap_aka_prime) {
                const auto ck_ik_prime = aka_crypto::derive_ck_ik_prime(
                    out.ck, out.ik, body->servingNetworkName, sqn_xor_ak_value);
                sbi_gen::AvEapAkaPrime av{};
                av.avType.value = sbi_gen::AvType::EAP_AKA_PRIME;
                av.rand = aka_crypto::to_hex(rand);
                av.xres = aka_crypto::to_hex(out.res);
                av.autn = aka_crypto::to_hex(autn);
                av.ckPrime = aka_crypto::to_hex(ck_ik_prime.first);
                av.ikPrime = aka_crypto::to_hex(ck_ik_prime.second);
                result.authType.value = sbi_gen::AuthType_Nudm_UEAU::EAP_AKA_PRIME;
                result.authenticationVector = nlohmann::json(av);
            } else {
                const auto xres_star = aka_crypto::derive_res_star(
                    out.ck, out.ik, body->servingNetworkName, rand, out.res);
                const auto kausf = aka_crypto::derive_kausf(
                    out.ck, out.ik, body->servingNetworkName, sqn_xor_ak_value);
                sbi_gen::Av5GHeAka av{};
                av.avType.value = sbi_gen::AvType::V5G_HE_AKA;
                av.rand = aka_crypto::to_hex(rand);
                av.xresStar = aka_crypto::to_hex(xres_star);
                av.autn = aka_crypto::to_hex(autn);
                av.kausf = aka_crypto::to_hex(kausf);
                result.authType.value = sbi_gen::AuthType_Nudm_UEAU::V5G_AKA;
                result.authenticationVector = nlohmann::json(av);
            }

            generate_auth_data_counter->Add(1);
            // ADR-0475 event 4 (TS 33.128 7.2.2.3.8): this real operation is always called by the
            // AUSF (TS 29.503 6.3.6.2.2), never guessed per-call. No AKMA request field exists on
            // this real AuthenticationInfoRequest body -- akma_indicator left absent, not guessed.
            if (li_poi) {
                const auto auth_type = eap_aka_prime
                                           ? li_core::xiri::PrimaryAuthenticationType::EapAkaPrime
                                           : li_core::xiri::PrimaryAuthenticationType::FiveGAka;
                li_poi->report_ue_authentication_response(
                    supi_or_suci, body->servingNetworkName, auth_type, std::nullopt);
            }
            json j = result;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0091): real GenerateProseAV --
    // real 3GPP R17+ extension (5G ProSe, TS 33.503), free5GC-only per the original capability
    // sweep, previously deferred (this file's own header comment above). Structurally almost
    // identical to generate-auth-data's EAP-AKA' branch above (same Milenage vectors, same real
    // AvEapAkaPrime shape) -- TS 33.503's own clause 6.1.3.2 states the ProSe Remote UE's KAUSF_P
    // "is obtained in the same way as KAUSF is obtained for EAP-AKA' in clause 6.1.3.1 in
    // TS 33.501", i.e. ProSe always uses EAP-AKA' regardless of this subscriber's own configured
    // authentication_method -- real, deliberate difference from generate-auth-data's own
    // method-dependent branch above.
    server.add_route(
        "POST",
        std::string(kUeauApiRoot) + "/{supiOrSuci}/prose-security-information/generate-av",
        [&sidf, &auth_subscriptions, &generate_prose_av_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::ProSeAuthenticationInfoRequest>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto raw_supi_or_suci = req.path_params.at("supiOrSuci");
            const auto deconcealed = sidf.open(raw_supi_or_suci);
            if (!deconcealed.has_value()) {
                return suci_not_deconcealed(raw_supi_or_suci);
            }
            const auto supi_or_suci = *deconcealed;

            auto sub = auth_subscriptions.get_and_advance_sqn(supi_or_suci);
            if (!sub.has_value()) {
                return auth_data_problem(sub.error(), supi_or_suci);
            }

            const auto rand = aka_crypto::generate_rand();
            const auto mac_a = aka_crypto::f1(sub->opc, sub->k, rand, sub->sqn, sub->amf);
            const auto out = aka_crypto::f2345(sub->opc, sub->k, rand);
            const auto sqn_xor_ak_value = aka_crypto::sqn_xor_ak(sub->sqn, out.ak);

            std::array<uint8_t, 16> autn{};
            std::copy(sqn_xor_ak_value.begin(), sqn_xor_ak_value.end(), autn.begin());
            std::copy(sub->amf.begin(), sub->amf.end(), autn.begin() + 6);
            std::copy(mac_a.begin(), mac_a.end(), autn.begin() + 8);

            const auto ck_ik_prime = aka_crypto::derive_ck_ik_prime(
                out.ck, out.ik, body->servingNetworkName, sqn_xor_ak_value);
            sbi_gen::AvEapAkaPrime av{};
            av.avType.value = sbi_gen::AvType::EAP_AKA_PRIME;
            av.rand = aka_crypto::to_hex(rand);
            av.xres = aka_crypto::to_hex(out.res);
            av.autn = aka_crypto::to_hex(autn);
            av.ckPrime = aka_crypto::to_hex(ck_ik_prime.first);
            av.ikPrime = aka_crypto::to_hex(ck_ik_prime.second);

            sbi_gen::ProSeAuthenticationInfoResult result{};
            result.authType.value = sbi_gen::AuthType_Nudm_UEAU::EAP_AKA_PRIME;
            result.supi = supi_or_suci;
            result.proseAuthenticationVectors = sbi_gen::ProSeAuthenticationVectors{av};

            generate_prose_av_counter->Add(1);
            json j = result;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0214): real, previously
    // undisclosed `GetRgAuthData`. Real, disclosed design choice -- see
    // `AuthEventStore::has_successful_event`'s own header comment for why `authInd` is backed by
    // an existing `ConfirmAuth`-created `AuthEvent`, not a new, separate notion of "authenticated".
    // Real, structural: `authenticated-ind` (the caller's own claim) is accepted per the real
    // spec's own required query param, but this project's own `authInd` in the response always
    // reflects this UDM's own real stored state, not the caller's unverified claim -- returning
    // the caller's own claim back unchecked would be a fabricated confirmation, not a real one.
    server.add_route(
        "GET",
        std::string(kUeauApiRoot) + "/{supiOrSuci}/security-information-rg",
        [&sidf, &auth_events, &get_rg_auth_data_counter](const sbi_core::http2::Request& req) {
            if (req.query_params.find("authenticated-ind") == req.query_params.end()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "Required query parameter authenticated-ind is missing",
                    "MANDATORY_QUERY_PARAM_MISSING",
                    {sbi_core::invalid_query_param("authenticated-ind")});
            }
            const auto raw_supi_or_suci = req.path_params.at("supiOrSuci");
            const auto deconcealed = sidf.open(raw_supi_or_suci);
            if (!deconcealed.has_value()) {
                return suci_not_deconcealed(raw_supi_or_suci);
            }
            const auto supi_or_suci = *deconcealed;

            sbi_gen::RgAuthCtx_Nudm_UEAU result{};
            result.authInd = auth_events.has_successful_event(supi_or_suci);
            result.supi = supi_or_suci;

            get_rg_auth_data_counter->Add(1);
            json j = result;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0214): real, previously
    // undisclosed `GenerateAv` (EPS/IMS/GBA-domain HSS vectors). Reuses the exact same Milenage
    // `aka_crypto::f1`/`f2345` primitives + `auth_subscriptions` per-subscriber SQN advance
    // already used by `GenerateAuthData`/`GenerateProseAV` above -- real vectors, not stubs, for
    // 4 of 5 real `hssAuthType` branches. Real, disclosed gap: the `eps-aka` branch's own
    // `AvEpsAka.kasme` needs TS 33.401 Annex A.2 KASME derivation, a distinct KDF this project's
    // `libs/aka-crypto` does not yet implement (only the 5G KAUSF/KSEAF chain, TS 33.501, exists)
    // -- returns the real, spec-documented `501` rather than fabricating a KASME value.
    server.add_route(
        "POST",
        std::string(kUeauApiRoot) + "/{supi}/hss-security-information/{hssAuthType}/generate-av",
        [&auth_subscriptions, &generate_av_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::HssAuthenticationInfoRequest>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto supi = req.path_params.at("supi");
            const auto hss_auth_type = req.path_params.at("hssAuthType");

            if (hss_auth_type == "eps-aka") {
                return sbi_core::http2::problem_response(
                    501,
                    "Not Implemented",
                    "eps-aka KASME derivation (TS 33.401 Annex A.2) is not yet implemented in "
                    "libs/aka-crypto",
                    std::nullopt);
            }
            std::string serving_network_name;
            if (hss_auth_type == "eap-aka-prime") {
                if (!body->servingNetworkId.has_value()) {
                    return sbi_core::http2::problem_response(
                        400,
                        "Bad Request",
                        "servingNetworkId is required to derive CK'/IK' for eap-aka-prime",
                        "MANDATORY_IE_MISSING",
                        {sbi_core::invalid_body_ie(json::json_pointer("/servingNetworkId"),
                                                   "required for hssAuthType eap-aka-prime")});
                }
                const auto& mnc = body->servingNetworkId->mnc;
                const std::string padded_mnc =
                    mnc.size() < 3 ? std::string(3 - mnc.size(), '0') + mnc : mnc;
                serving_network_name = "5G:mnc" + padded_mnc + ".mcc" +
                                       body->servingNetworkId->mcc + ".3gppnetwork.org";
            } else if (hss_auth_type != "eap-aka" && hss_auth_type != "ims-aka" &&
                       hss_auth_type != "gba-aka") {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         "Unrecognized hssAuthType " +
                                                             hss_auth_type,
                                                         "UNSPECIFIED_MSG_FAILURE");
            }

            const std::int64_t num_vectors = body->numOfRequestedVectors;
            json vectors = json::array();
            // ADR-0383: one UDR read + one SQN compare-and-swap reserves all N consecutive SQNs,
            // instead of N round trips; vector i uses base SQN + i, exactly the sequence the
            // per-vector advance produced before.
            std::optional<udm::AuthenticationSubscription> sub;
            if (num_vectors > 0) {
                auto fetched = auth_subscriptions.get_and_advance_sqn(
                    supi, static_cast<std::uint64_t>(num_vectors));
                if (!fetched.has_value()) {
                    return auth_data_problem(fetched.error(), supi);
                }
                sub = *fetched;
            }
            for (std::int64_t i = 0; i < num_vectors; ++i) {
                const auto sqn = udm::sqn_add(sub->sqn, static_cast<std::uint64_t>(i));
                const auto rand = aka_crypto::generate_rand();
                const auto mac_a = aka_crypto::f1(sub->opc, sub->k, rand, sqn, sub->amf);
                const auto out = aka_crypto::f2345(sub->opc, sub->k, rand);
                const auto sqn_xor_ak_value = aka_crypto::sqn_xor_ak(sqn, out.ak);
                std::array<uint8_t, 16> autn{};
                std::copy(sqn_xor_ak_value.begin(), sqn_xor_ak_value.end(), autn.begin());
                std::copy(sub->amf.begin(), sub->amf.end(), autn.begin() + 6);
                std::copy(mac_a.begin(), mac_a.end(), autn.begin() + 8);

                if (hss_auth_type == "eap-aka-prime") {
                    const auto ck_ik_prime = aka_crypto::derive_ck_ik_prime(
                        out.ck, out.ik, serving_network_name, sqn_xor_ak_value);
                    sbi_gen::AvEapAkaPrime av{};
                    av.avType.value = sbi_gen::AvType::EAP_AKA_PRIME;
                    av.rand = aka_crypto::to_hex(rand);
                    av.xres = aka_crypto::to_hex(out.res);
                    av.autn = aka_crypto::to_hex(autn);
                    av.ckPrime = aka_crypto::to_hex(ck_ik_prime.first);
                    av.ikPrime = aka_crypto::to_hex(ck_ik_prime.second);
                    vectors.push_back(av);
                } else {
                    sbi_gen::AvImsGbaEapAka av{};
                    av.avType.value = hss_auth_type == "eap-aka"   ? sbi_gen::HssAvType::EAP_AKA
                                      : hss_auth_type == "ims-aka" ? sbi_gen::HssAvType::IMS_AKA
                                                                   : sbi_gen::HssAvType::GBA_AKA;
                    av.rand = aka_crypto::to_hex(rand);
                    av.xres = aka_crypto::to_hex(out.res);
                    av.autn = aka_crypto::to_hex(autn);
                    av.ck = aka_crypto::to_hex(out.ck);
                    av.ik = aka_crypto::to_hex(out.ik);
                    vectors.push_back(av);
                }
            }

            json result;
            result["hssAuthenticationVectors"] = vectors;
            generate_av_counter->Add(1);
            return sbi_core::http2::Response::json(200, result.dump());
        });

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #169, ADR-0214): real, previously
    // undisclosed `GenerateGbaAv`. Only one real `GbaAuthType` value exists
    // (`DIGEST_AKAV1_MD5`), and `N3GAkaAv`'s own real fields (rand/xres/autn/ck/ik) are exactly
    // the same raw Milenage output already used above -- real vectors, no new primitive needed.
    server.add_route(
        "POST",
        std::string(kUeauApiRoot) + "/{supi}/gba-security-information/generate-av",
        [&auth_subscriptions, &generate_gba_av_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::GbaAuthenticationInfoRequest>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto supi = req.path_params.at("supi");
            if (body->authType.value != sbi_gen::GbaAuthType::DIGEST_AKAV1_MD5) {
                return sbi_core::http2::problem_response(
                    501, "Not Implemented", "only DIGEST_AKAV1_MD5 is supported", std::nullopt);
            }
            if (const auto refused =
                    resynchronise(auth_subscriptions, body->resynchronizationInfo, supi)) {
                return *refused;
            }
            auto sub = auth_subscriptions.get_and_advance_sqn(supi);
            if (!sub.has_value()) {
                return auth_data_problem(sub.error(), supi);
            }
            const auto rand = aka_crypto::generate_rand();
            const auto mac_a = aka_crypto::f1(sub->opc, sub->k, rand, sub->sqn, sub->amf);
            const auto out = aka_crypto::f2345(sub->opc, sub->k, rand);
            const auto sqn_xor_ak_value = aka_crypto::sqn_xor_ak(sub->sqn, out.ak);
            std::array<uint8_t, 16> autn{};
            std::copy(sqn_xor_ak_value.begin(), sqn_xor_ak_value.end(), autn.begin());
            std::copy(sub->amf.begin(), sub->amf.end(), autn.begin() + 6);
            std::copy(mac_a.begin(), mac_a.end(), autn.begin() + 8);

            sbi_gen::N3GAkaAv av{};
            av.rand = aka_crypto::to_hex(rand);
            av.xres = aka_crypto::to_hex(out.res);
            av.autn = aka_crypto::to_hex(autn);
            av.ck = aka_crypto::to_hex(out.ck);
            av.ik = aka_crypto::to_hex(out.ik);

            sbi_gen::GbaAuthenticationInfoResult result{};
            result.n3gAkaAv = av;
            generate_gba_av_counter->Add(1);
            json j = result;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route("POST",
                     std::string(kUeauApiRoot) + "/{supi}/auth-events",
                     [&auth_events, &confirm_auth_counter, &without_subscription](
                         const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::AuthEvent>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto supi = req.path_params.at("supi");
                         // ADR-0908, TS 33.501 I.2.2.2.2 steps 11 to 13: only the AAA server
                         // knew who the phone is.
                         if (supi.starts_with("nai-") && body->success) {
                             if (!is_usable_nai(supi)) {
                                 return sbi_core::http2::problem_response(
                                     404, "Not Found", "no such user", "USER_NOT_FOUND");
                             }
                             if (auto refused = without_subscription(supi, req)) {
                                 return *refused;
                             }
                         }
                         json j = *body;
                         const auto id = auth_events.create(supi, j, req.token_sub);
                         if (!id) {
                             return store_full("authentication events");
                         }
                         confirm_auth_counter->Add(1);

                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location",
                                              std::string(kUeauApiRoot) + "/" + supi +
                                                  "/auth-events/" + *id);
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route("PUT",
                     std::string(kUeauApiRoot) + "/{supi}/auth-events/{authEventId}",
                     [&auth_events, &delete_auth_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<sbi_gen::AuthEvent>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         const auto supi = req.path_params.at("supi");
                         const auto auth_event_id = req.path_params.at("authEventId");
                         if (!auth_events.remove(supi, auth_event_id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No auth event " + auth_event_id + " for supi " + supi,
                                 "DATA_NOT_FOUND");
                         }
                         delete_auth_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Nudm_EE (ADR-0082, gap-closure task #105) ---

    server.add_route(
        "POST",
        std::string(kEeApiRoot) + "/{ueIdentity}/ee-subscriptions",
        [&ee_subscriptions,
         &ee_subscribe_counter,
         &amf_registrations,
         &home_plmns,
         &udr_unavailable,
         &resolve_supi,
         &notify_client,
         &smf_base_urls,
         &amf_base_urls,
         &udm_instance_id,
         subscription_max_lifetime](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::EeSubscription_Nudm_EE>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto ue_identity = req.path_params.at("ueIdentity");
            json j = *body;
            // ADR-0842: an SMS-GMSC subscribes by GPSI (TS 23.540 5.1.5 step 11) while the SMSF
            // registers under the SUPI; resolve it now so the registration can find this
            // subscription (TS 23.540 5.1.8).
            std::string resolved_supi;
            bool sms_event = false;
            if (j.contains("monitoringConfigurations") &&
                j.at("monitoringConfigurations").is_object()) {
                for (const auto& [ref, cfg] : j.at("monitoringConfigurations").items()) {
                    const auto type = cfg.is_object() ? cfg.value("eventType", "") : std::string{};
                    sms_event = sms_event || type == "UE_REACHABILITY_FOR_SMS" ||
                                type == "UE_MEMORY_AVAILABLE_FOR_SMS";
                }
            }
            if (sms_event && !is_supi_shaped(ue_identity)) {
                bool udr_failed = false;
                const auto supi = resolve_supi(ue_identity, &udr_failed);
                if (udr_failed) {
                    return udr_unavailable();
                }
                if (!supi) {
                    return sbi_core::http2::problem_response(404,
                                                             "Not Found",
                                                             "no SUPI is associated with " +
                                                                 ue_identity,
                                                             "USER_NOT_FOUND");
                }
                resolved_supi = *supi;
            }
            // ADR-0497: ROAMING_STATUS with immediateFlag -> an immediate RoamingStatusReport in
            // eventReports (TS 29.503 Nudm_EE; consumer: the AAnF, TS 33.535 6.2.1 step 5-6). The
            // serving PLMN is the one of the UE's AMF registration (guami.plmnId); roaming = not
            // one of this UDM's home PLMNs. No AMF registration on record: no report.
            json reports = json::array();
            if (j.contains("monitoringConfigurations") &&
                j.at("monitoringConfigurations").is_object()) {
                for (const auto& [ref, cfg] : j.at("monitoringConfigurations").items()) {
                    if (cfg.value("eventType", "") != "ROAMING_STATUS" ||
                        !cfg.value("immediateFlag", false)) {
                        continue;
                    }
                    const auto reg = amf_registrations.serving(ue_identity);
                    if (!reg || !reg->contains("guami") || !reg->at("guami").contains("plmnId")) {
                        continue;
                    }
                    const auto& plmn = reg->at("guami").at("plmnId");
                    const bool home = std::ranges::any_of(home_plmns, [&](const json& h) {
                        return h.value("mcc", "") == plmn.value("mcc", "") &&
                               h.value("mnc", "") == plmn.value("mnc", "");
                    });
                    std::int64_t reference_id = 0;
                    try {
                        reference_id = std::stoll(ref);
                    } catch (const std::exception&) {
                        continue; // ReferenceId is a Uint64: a non-numeric key has none
                    }
                    reports.push_back(json{
                        {"referenceId", reference_id},
                        {"eventType", "ROAMING_STATUS"},
                        {"timeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
                        {"report",
                         json{{"roaming", !home},
                              {"newServingPlmn", plmn},
                              {"accessType", "3GPP_ACCESS"}}}});
                }
            }
            udm::Clock::time_point expires_at;
            try {
                expires_at = confirm_expiry_in(j, ee_expiry_at(), subscription_max_lifetime);
            } catch (const std::invalid_argument& e) {
                return expiry_problem(e, ee_expiry_at());
            }
            // ADR-1064: TS 29.503 5.5.2.2, where the phone is; the AMF detects it.
            std::vector<std::string> at_nfs;
            if (auto wanted = udm::amf_subscription(j, "", udm_instance_id);
                wanted.has_value() && amf_base_urls.empty()) {
                spdlog::warn("udm: nobody reports where {} is: amf_base_urls is empty",
                             ue_identity);
            } else if (wanted.has_value()) {
                bool udr_failed = false;
                const auto supi = resolve_supi(ue_identity, &udr_failed);
                if (udr_failed) {
                    return udr_unavailable();
                }
                if (!supi) {
                    return sbi_core::http2::problem_response(404,
                                                             "Not Found",
                                                             "no SUPI is associated with " +
                                                                 ue_identity,
                                                             "USER_NOT_FOUND");
                }
                (*wanted)["subscription"]["supi"] = *supi;
                bool taken = false;
                auto places = json::array();
                for (const auto& amf : amf_base_urls) {
                    const std::string root = amf + "/namf-evts/v1/subscriptions";
                    sbi_core::http2::ClientRequest ask;
                    ask.method = "POST";
                    ask.url = root;
                    ask.headers.emplace("content-type", "application/json");
                    ask.body = wanted->dump();
                    const auto answer = notify_client.send(ask);
                    if (!answer.has_value() || answer->status != 201) {
                        spdlog::warn("udm: the AMF {} did not take an event subscription ({})",
                                     amf,
                                     answer ? std::to_string(answer->status) : answer.error());
                        continue;
                    }
                    taken = true;
                    if (const auto location = answer->headers.find("location");
                        location != answer->headers.end()) {
                        at_nfs.push_back(root +
                                         location->second.substr(location->second.rfind('/')));
                    }
                    for (auto& place : udm::location_reports(
                             j, json::parse(answer->body, nullptr, /*allow_exceptions=*/false))) {
                        if (!is_supi_shaped(ue_identity)) {
                            place["gpsi"] = ue_identity;
                        }
                        places.push_back(std::move(place));
                    }
                }
                if (!taken) {
                    return sbi_core::http2::problem_response(502,
                                                             "Bad Gateway",
                                                             "no AMF took the subscription to the "
                                                             "location",
                                                             "INBOUND_SERVER_ERROR");
                }
                if (!places.empty() && j.contains("reportingOptions") &&
                    j.at("reportingOptions").value("maxNumOfReports", 0) == 1) {
                    end_at_nfs(notify_client, at_nfs); // it has been said once
                    at_nfs.clear();
                }
                reports.insert(reports.end(), places.begin(), places.end());
            }
            // ADR-0535: TS 29.503 6.4.6.2.6 -- maxNumOfReports 1 and the event report in this
            // response: "the value of the expiry included in the response shall be an immediate
            // timestamp".
            if (!reports.empty() && j.at("reportingOptions").value("maxNumOfReports", 0) == 1) {
                expires_at = udm::Clock::now();
                j["reportingOptions"]["expiry"] = sbi_core::format_rfc3339(expires_at);
            }
            // ADR-0901: TS 29.503 5.5.2.2, events that the SMF detects.
            const auto at_amfs = at_nfs.size();
            if (auto wanted = udm::smf_subscription(j, "", udm_instance_id)) {
                bool udr_failed = false;
                const auto supi = resolve_supi(ue_identity, &udr_failed);
                if (udr_failed) {
                    return udr_unavailable();
                }
                if (!supi) {
                    return sbi_core::http2::problem_response(404,
                                                             "Not Found",
                                                             "no SUPI is associated with " +
                                                                 ue_identity,
                                                             "USER_NOT_FOUND");
                }
                (*wanted)["supi"] = *supi;
                for (const auto& smf : smf_base_urls) {
                    const std::string root = smf + "/nsmf-event-exposure/v1/subscriptions";
                    sbi_core::http2::ClientRequest ask;
                    ask.method = "POST";
                    ask.url = root;
                    ask.headers.emplace("content-type", "application/json");
                    ask.body = wanted->dump();
                    const auto answer = notify_client.send(ask);
                    if (answer.has_value() && answer->status == 201 &&
                        answer->headers.contains("location")) {
                        const auto& location = answer->headers.find("location")->second;
                        at_nfs.push_back(root + location.substr(location.rfind('/')));
                    } else {
                        spdlog::warn("udm: the SMF {} did not take an event subscription ({})",
                                     smf,
                                     answer ? std::to_string(answer->status) : answer.error());
                    }
                }
                if (at_nfs.size() == at_amfs) {
                    end_at_nfs(notify_client, at_nfs);
                    return sbi_core::http2::problem_response(
                        502,
                        "Bad Gateway",
                        "no SMF took the subscription to the PDU session status",
                        "INBOUND_SERVER_ERROR");
                }
            }
            const auto id =
                ee_subscriptions.create(udm::EeSubscriptionEntry{.ue_identity = ue_identity,
                                                                 .data = j,
                                                                 .expires_at = expires_at,
                                                                 .resolved_supi = resolved_supi,
                                                                 .at_nfs = at_nfs},
                                        req.token_sub);
            if (!id) {
                end_at_nfs(notify_client, at_nfs);
                return store_full("EE subscriptions");
            }
            ee_subscribe_counter->Add(1);

            j["subscriptionId"] = *id;
            sbi_gen::CreatedEeSubscription_Nudm_EE created{};
            created.eeSubscription = j.get<sbi_gen::EeSubscription_Nudm_EE>();
            json resp_j = created;
            if (!reports.empty()) {
                resp_j["eventReports"] = reports;
            }
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kEeApiRoot) + "/" + ue_identity +
                                     "/ee-subscriptions/" + *id);
            resp.body = resp_j.dump();
            return resp;
        });

    server.add_route("DELETE",
                     std::string(kEeApiRoot) + "/{ueIdentity}/ee-subscriptions/{subscriptionId}",
                     [&ee_subscriptions, &ee_delete_counter, &notify_client](
                         const sbi_core::http2::Request& req) {
                         const auto ue_identity = req.path_params.at("ueIdentity");
                         const auto subscription_id = req.path_params.at("subscriptionId");
                         auto existing = ee_subscriptions.get(subscription_id);
                         if (!existing.has_value() || existing->ue_identity != ue_identity) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Not Found",
                                                                      "No such EE subscription",
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         ee_subscriptions.remove(subscription_id);
                         end_at_nfs(notify_client, existing->at_nfs);
                         ee_delete_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    server.add_route(
        "PATCH",
        std::string(kEeApiRoot) + "/{ueIdentity}/ee-subscriptions/{subscriptionId}",
        [&ee_subscriptions, &ee_update_counter, subscription_max_lifetime](
            const sbi_core::http2::Request& req) {
            const auto ue_identity = req.path_params.at("ueIdentity");
            const auto subscription_id = req.path_params.at("subscriptionId");
            auto existing = ee_subscriptions.get(subscription_id);
            if (!existing.has_value() || existing->ue_identity != ue_identity) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such EE subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            // Real spec: application/json-patch+json (RFC 6902) -- see stores.hpp's own comment
            // for why this differs from PP Data's own RFC 7396 merge-patch below.
            json patch_ops;
            try {
                patch_ops = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            std::optional<json> patched;
            try {
                patched = ee_subscriptions.apply_patch(subscription_id, patch_ops, [&](json& doc) {
                    return confirm_expiry_in(doc, ee_expiry_at(), subscription_max_lifetime);
                });
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Invalid JSON Patch", e.what(), "INVALID_MSG_FORMAT");
            } catch (const std::invalid_argument& e) {
                return expiry_problem(e, ee_expiry_at());
            }
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such EE subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            ee_update_counter->Add(1);
            return sbi_core::http2::Response::json(200, patched->dump());
        });

    // --- Nudm_PP (ADR-0082, gap-closure task #105) ---

    server.add_route(
        "GET",
        std::string(kPpApiRoot) + "/{ueId}/pp-data",
        [&pp_data, &pp_get_counter](const sbi_core::http2::Request& req) {
            const auto ue_id = req.path_params.at("ueId");
            auto data = pp_data.get(ue_id);
            if (!data.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No PP data for ueId " + ue_id, "USER_NOT_FOUND");
            }
            pp_get_counter->Add(1);
            return sbi_core::http2::Response::json(200, data->dump());
        });

    server.add_route("PATCH",
                     std::string(kPpApiRoot) + "/{ueId}/pp-data",
                     [&pp_data, &pp_update_counter](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         // Real spec: application/merge-patch+json (RFC 7396) -- confirmed by
                         // reading TS29503_Nudm_PP.yaml's own Update requestBody content type
                         // directly, same real distinction PCF's own ModAppSession (ADR-0080)
                         // already established for this project.
                         json patch_doc;
                         try {
                             patch_doc = json::parse(req.body);
                         } catch (const json::parse_error& e) {
                             return sbi_core::http2::problem_response(
                                 400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
                         }
                         auto patched = pp_data.merge_patch(ue_id, patch_doc, req.token_sub);
                         if (!patched) {
                             return store_full("parameter provisioning data");
                         }
                         pp_update_counter->Add(1);
                         return sbi_core::http2::Response::json(200, patched->dump());
                     });

    // --- Nudm_PP gap-closure (ADR-0237, task #169): 11 real ops across 3 real UDR-backed
    // sub-groups named in ADR-0082's own disclosed scope-narrowing (5G VN Group CRUD, PP Data
    // Entry CRUD, 5G MBS Group CRUD). UDR already has all 3 real backing stores fully live
    // (PpDataStore/FiveGVnGroupStore/MbsGroupMembershipStore, ADR-0109/ADR-0144/ADR-0167), checked
    // first per this project's own re-learned "check UDR before assuming new work" lesson
    // (ADR-0233). Create/Delete/Get for all 3 groups are real, direct `proxy_to_udr` passthroughs
    // -- UDR's own response shapes (201/204 for PUT, 204/404 for DELETE, 200/404 for GET) already
    // match Nudm_PP's own real spec exactly. Modify (5G VN Group / 5G MBS Group only -- PP Data
    // Entry has no Modify op) is genuinely NOT a passthrough: Nudm_PP's real spec uses
    // `application/merge-patch+json` (RFC 7396) for both, but UDR's own PATCH for both resources
    // is real RFC 6902 JSON Patch (confirmed by direct read of both YAMLs) -- so Modify is
    // implemented as a real GET+merge_patch(locally)+PUT round trip against UDR instead, giving
    // the real Nudm_PP caller correct RFC 7396 semantics without UDR needing to change. ---

    // PP Data Entry: Create/Delete/Get -- real, direct proxies to UDR's own already-live
    // pp-data-store/{afInstanceId} resource (ADR-0109). No Modify op exists for this resource.
    server.add_route("PUT",
                     std::string(kPpApiRoot) + "/{ueId}/pp-data-store/{afInstanceId}",
                     [&proxy_to_udr, &pp_data_entry_counter](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         const auto af_instance_id = req.path_params.at("afInstanceId");
                         auto resp = proxy_to_udr("PUT",
                                                  "/subscription-data/" + seg(ue_id) +
                                                      "/pp-data-store/" + seg(af_instance_id),
                                                  req.body);
                         pp_data_entry_counter->Add(1);
                         return resp;
                     });

    server.add_route("DELETE",
                     std::string(kPpApiRoot) + "/{ueId}/pp-data-store/{afInstanceId}",
                     [&proxy_to_udr, &pp_data_entry_counter](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         const auto af_instance_id = req.path_params.at("afInstanceId");
                         auto resp = proxy_to_udr("DELETE",
                                                  "/subscription-data/" + seg(ue_id) +
                                                      "/pp-data-store/" + seg(af_instance_id),
                                                  "");
                         pp_data_entry_counter->Add(1);
                         return resp;
                     });

    server.add_route("GET",
                     std::string(kPpApiRoot) + "/{ueId}/pp-data-store/{afInstanceId}",
                     [&proxy_to_udr, &pp_data_entry_counter](const sbi_core::http2::Request& req) {
                         const auto ue_id = req.path_params.at("ueId");
                         const auto af_instance_id = req.path_params.at("afInstanceId");
                         auto resp = proxy_to_udr("GET",
                                                  "/subscription-data/" + seg(ue_id) +
                                                      "/pp-data-store/" + seg(af_instance_id),
                                                  "");
                         pp_data_entry_counter->Add(1);
                         return resp;
                     });

    // 5G VN Group: Create/Delete/Get -- real, direct proxies to UDR's own already-live
    // 5g-vn-groups/{externalGroupId} resource (ADR-0144).
    server.add_route(
        "PUT",
        std::string(kPpApiRoot) + "/5g-vn-groups/{extGroupId}",
        [&proxy_to_udr, &pp_5g_vn_group_counter](const sbi_core::http2::Request& req) {
            const auto ext_group_id = req.path_params.at("extGroupId");
            auto resp = proxy_to_udr(
                "PUT", "/subscription-data/group-data/5g-vn-groups/" + seg(ext_group_id), req.body);
            pp_5g_vn_group_counter->Add(1);
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kPpApiRoot) + "/5g-vn-groups/{extGroupId}",
        [&proxy_to_udr, &pp_5g_vn_group_counter](const sbi_core::http2::Request& req) {
            const auto ext_group_id = req.path_params.at("extGroupId");
            auto resp = proxy_to_udr(
                "DELETE", "/subscription-data/group-data/5g-vn-groups/" + seg(ext_group_id), "");
            pp_5g_vn_group_counter->Add(1);
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kPpApiRoot) + "/5g-vn-groups/{extGroupId}",
        [&proxy_to_udr, &pp_5g_vn_group_counter](const sbi_core::http2::Request& req) {
            const auto ext_group_id = req.path_params.at("extGroupId");
            auto resp = proxy_to_udr(
                "GET", "/subscription-data/group-data/5g-vn-groups/" + seg(ext_group_id), "");
            pp_5g_vn_group_counter->Add(1);
            return resp;
        });

    // 5G VN Group: Modify -- real RFC 7396 merge-patch semantics via GET+merge_patch+PUT against
    // UDR's own RFC 6902 JSON-Patch-based resource (see this block's own top comment).
    server.add_route("PATCH",
                     std::string(kPpApiRoot) + "/5g-vn-groups/{extGroupId}",
                     [&proxy_to_udr, &pp_5g_vn_group_counter](const sbi_core::http2::Request& req) {
                         const auto ext_group_id = req.path_params.at("extGroupId");
                         const std::string udr_path =
                             "/subscription-data/group-data/5g-vn-groups/" + seg(ext_group_id);
                         auto get_resp = proxy_to_udr("GET", udr_path, "");
                         if (get_resp.status != 200) {
                             return get_resp;
                         }
                         json patch_doc;
                         try {
                             patch_doc = json::parse(req.body);
                         } catch (const json::parse_error& e) {
                             return sbi_core::http2::problem_response(
                                 400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
                         }
                         json current;
                         try {
                             current = json::parse(get_resp.body);
                         } catch (const json::exception& e) {
                             return sbi_core::http2::problem_response(
                                 500,
                                 "Internal Server Error",
                                 "UDR returned malformed JSON: " + std::string(e.what()),
                                 "SYSTEM_FAILURE");
                         }
                         current.merge_patch(patch_doc);
                         auto put_resp = proxy_to_udr("PUT", udr_path, current.dump());
                         if (put_resp.status != 201) {
                             return put_resp;
                         }
                         pp_5g_vn_group_counter->Add(1);
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // 5G MBS Group: Create/Delete/Get -- real, direct proxies to UDR's own already-live
    // mbs-group-membership/{externalGroupId} resource (ADR-0167).
    server.add_route(
        "PUT",
        std::string(kPpApiRoot) + "/mbs-group-membership/{extGroupId}",
        [&proxy_to_udr, &pp_5g_mbs_group_counter](const sbi_core::http2::Request& req) {
            const auto ext_group_id = req.path_params.at("extGroupId");
            auto resp = proxy_to_udr("PUT",
                                     "/subscription-data/group-data/mbs-group-membership/" +
                                         seg(ext_group_id),
                                     req.body);
            pp_5g_mbs_group_counter->Add(1);
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kPpApiRoot) + "/mbs-group-membership/{extGroupId}",
        [&proxy_to_udr, &pp_5g_mbs_group_counter](const sbi_core::http2::Request& req) {
            const auto ext_group_id = req.path_params.at("extGroupId");
            auto resp = proxy_to_udr("DELETE",
                                     "/subscription-data/group-data/mbs-group-membership/" +
                                         seg(ext_group_id),
                                     "");
            pp_5g_mbs_group_counter->Add(1);
            return resp;
        });

    server.add_route(
        "GET",
        std::string(kPpApiRoot) + "/mbs-group-membership/{extGroupId}",
        [&proxy_to_udr, &pp_5g_mbs_group_counter](const sbi_core::http2::Request& req) {
            const auto ext_group_id = req.path_params.at("extGroupId");
            auto resp = proxy_to_udr("GET",
                                     "/subscription-data/group-data/mbs-group-membership/" +
                                         seg(ext_group_id),
                                     "");
            pp_5g_mbs_group_counter->Add(1);
            return resp;
        });

    // 5G MBS Group: Modify -- real RFC 7396 merge-patch semantics via GET+merge_patch+PUT against
    // UDR's own RFC 6902 JSON-Patch-based resource (see this block's own top comment).
    server.add_route(
        "PATCH",
        std::string(kPpApiRoot) + "/mbs-group-membership/{extGroupId}",
        [&proxy_to_udr, &pp_5g_mbs_group_counter](const sbi_core::http2::Request& req) {
            const auto ext_group_id = req.path_params.at("extGroupId");
            const std::string udr_path =
                "/subscription-data/group-data/mbs-group-membership/" + seg(ext_group_id);
            auto get_resp = proxy_to_udr("GET", udr_path, "");
            if (get_resp.status != 200) {
                return get_resp;
            }
            json patch_doc;
            try {
                patch_doc = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            json current;
            try {
                current = json::parse(get_resp.body);
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(500,
                                                         "Internal Server Error",
                                                         "UDR returned malformed JSON: " +
                                                             std::string(e.what()),
                                                         "SYSTEM_FAILURE");
            }
            current.merge_patch(patch_doc);
            auto put_resp = proxy_to_udr("PUT", udr_path, current.dump());
            if (put_resp.status != 201) {
                return put_resp;
            }
            pp_5g_mbs_group_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ---- TS29503_Nudm_MT.yaml (ADR-0202) ----

    server.add_route(
        "GET",
        std::string(kMtApiRoot) + "/{supi}",
        [&fetch_from_udr, &mt_query_ue_info_counter](const sbi_core::http2::Request& req) {
            const auto supi = req.path_params.at("supi");
            // Real existence check: same real UDR am-data probe GetAmData etc. already use --
            // no dedicated new store needed.
            auto result = fetch_from_udr(supi, resolve_serving_plmn_id(req), "am-data");
            if (auto* err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *err;
            }
            mt_query_ue_info_counter->Add(1);
            // Disclosed simplification: honestly-empty UeInfo -- no real VoPS/5G-SRVCC/userState
            // data exists anywhere in this build to populate it from.
            sbi_gen::UeInfo_Nudm_MT resp_data;
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "POST",
        std::string(kMtApiRoot) + "/{supi}/loc-info/provide-loc-info",
        [&fetch_from_udr, &mt_provide_loc_info_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::LocationInfoRequest>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto supi = req.path_params.at("supi");
            auto result = fetch_from_udr(supi, resolve_serving_plmn_id(req), "am-data");
            if (auto* fetch_err = std::get_if<sbi_core::http2::Response>(&result)) {
                return *fetch_err;
            }
            mt_provide_loc_info_counter->Add(1);
            // Disclosed simplification: honestly-empty LocationInfoResult -- no real location
            // tracking exists anywhere in this build to populate it from.
            sbi_gen::LocationInfoResult resp_data;
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // ---- TS29503_Nudm_NIDDAU.yaml (ADR-0202) ----

    server.add_route(
        "POST",
        std::string(kNiddauApiRoot) + "/{ueIdentity}/authorize",
        [&niddau_authorize_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::AuthorizationInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }
            niddau_authorize_counter->Add(1);
            // Disclosed gap: no real MTC-provider/NIDD authorization policy data exists anywhere
            // in this build to authorize against.
            return sbi_core::http2::problem_response(501,
                                                     "Not Implemented",
                                                     "No NIDD authorization policy data configured",
                                                     std::nullopt);
        });

    // ---- TS29503_Nudm_RSDS.yaml (ADR-0202) ----

    server.add_route("POST",
                     std::string(kRsdsApiRoot) + "/{ueIdentity}/sm-delivery-status",
                     [&rsds_report_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::SmDeliveryStatus>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         rsds_report_counter->Add(1);
                         // Disclosed simplification: no real SMS routing/retry logic exists to act
                         // on the report -- it is structurally validated and accepted.
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // ---- TS29503_Nudm_SSAU.yaml (ADR-0202) ----

    server.add_route("POST",
                     std::string(kSsauApiRoot) + "/{ueIdentity}/{serviceType}/authorize",
                     [&ssau_authorize_counter](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<
                             sbi_gen::ServiceSpecificAuthorizationInfo_Nudm_SSAU>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         ssau_authorize_counter->Add(1);
                         // Disclosed gap: no real service-specific authorization policy data exists
                         // for any of the real
                         // AF_GUIDANCE_FOR_URSP/AF_REQUESTED_QOS/AF_PROVISION_N3GPP_DEV_ID_INFO
                         // service types in this build.
                         return sbi_core::http2::problem_response(
                             501,
                             "Not Implemented",
                             "No service-specific authorization policy data configured",
                             std::nullopt);
                     });

    server.add_route(
        "POST",
        std::string(kSsauApiRoot) + "/{ueIdentity}/{serviceType}/remove",
        [&ssau_remove_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::ServiceSpecificAuthorizationRemoveData>(
                    req, err);
            if (!body.has_value()) {
                return err;
            }
            ssau_remove_counter->Add(1);
            // Disclosed: ServiceSpecificAuthorization above always 501s, so no real authId is
            // ever issued -- no removal request can ever match one.
            return sbi_core::http2::problem_response(404,
                                                     "Not Found",
                                                     "No such service-specific authorization: " +
                                                         body->authId,
                                                     "AUTHORIZATION_NOT_FOUND");
        });

    // ---- TS29503_Nudm_UEID.yaml (ADR-0202) ----

    server.add_route(
        "POST",
        std::string(kUeidApiRoot) + "/deconceal",
        [&sidf, &ueid_deconceal_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::DeconcealReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            // Real, working de-concealment -- reuses the UDM's own udm::SuciOpener,
            // the same TS 33.501 Annex C ECIES Profile A/B logic GenerateAuthData/GenerateProseAV
            // already exercise internally (ADR-0037/Tier 1c), not a stub.
            const auto deconcealed = sidf.open(body->suci);
            if (!deconcealed.has_value()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "Could not de-conceal SUCI " + body->suci +
                        " (malformed, unsupported protection scheme, or MAC verification failed)",
                    "MANDATORY_IE_INCORRECT",
                    {sbi_core::invalid_body_ie(json::json_pointer("/suci"),
                                               "could not be de-concealed")});
            }
            ueid_deconceal_counter->Add(1);
            sbi_gen::DeconcealRspData resp_data;
            resp_data.supi = *deconcealed;
            json j = resp_data;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(
        run_nrf_lifecycle, udm_instance_id, nrf_base_url, profile_ipv4, port);

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    std::jthread udr_subscription(run_udr_subscription,
                                  std::ref(udr_client),
                                  std::ref(udr_oauth),
                                  udr_base_url,
                                  self_base_url,
                                  subscription_max_lifetime);
    spdlog::info("udm: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("udm: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    sdm_notify_pool.join(); // its work counts in a counter that goes before it
    return 0;
}
