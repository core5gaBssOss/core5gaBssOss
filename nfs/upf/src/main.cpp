// nfs/upf: UPF (User Plane Function) -- Phase 3 Stages 1+3 (docs/DECISIONS.md ADR-0039/ADR-0042).
// PFCP/N4 server (TS 29.244), UPF's real primary protocol interface -- real 3GPP architecture has
// SMF talk to UPF over N4/PFCP for session control, never SBI, for that core exchange. UPF's SBI
// role has always included being a REGISTRATION CLIENT to NRF (real: NFType=UPF and
// NFProfile.upfInfo are genuine fields in TS26510_CommonData_grp.hpp's generated types, confirmed
// before writing this, not assumed) so SMF can discover it -- Stage 2 wires that discovery up for
// real.
//
// CORRECTION (ADR-0203, gap-closure task #162): this file's own header previously claimed "no
// Nupf_* API exists in the OpenAPI corpus" -- found, during ADR-0193's audit, to be false. Real
// R17+ UPF direct-exposure services DO exist in this project's own vendored R19 archive:
// TS29564_Nupf_EventExposure.yaml and TS29564_Nupf_GetUEPrivateIPaddrAndIdentifiers.yaml, both
// real, optional SBI services layered on top of UPF's still-primary N4/PFCP control interface (not
// a replacement for it -- TS 23.501's own architecture is unchanged). Both are now wired -- see the
// UPDATE below -- making this UPF the first in this project to run a real inbound SBI HTTP/2
// server alongside its PFCP one, each on its own thread/io_context.
//
// Implements: Heartbeat (§7.4.2), Association Setup (§7.4.4.1/§7.4.4.2), and Session
// Establishment (§7.5.2/§7.5.3, ADR-0042) -- specifically one uplink PDR/FAR pair per session
// (Source Interface=Access with a UP-allocated F-TEID, forwarding to Core), the minimal real
// slice TS 23.502's PDU Session Establishment needs. No downlink PDR/FAR: that needs the gNB's
// N3 GTP-U endpoint, which requires NGAP PDU Session Resource Setup (still not implemented, a
// disclosed gap predating this turn -- ADR-0038's own N2 SM info note).
//
// Deliberately deferred, not dropped: Session Modification/Deletion, Association Update/Release,
// Node Report, PFD Management, QER/URR (QoS enforcement/usage reporting) -- everything this build
// doesn't need yet. No packet forwarding datapath exists yet either (Stage 4, eBPF/XDP --
// ADR-0039); Session Establishment here allocates a real F-TEID and echoes it back, but no packet
// ever actually flows through it -- disclosed, not silently implied to work end-to-end.
//
// Disclosed simplification: this build never terminates -- no SIGINT/SIGTERM handling, matching
// every other NF in this project (none of them have graceful shutdown either).
//
// ADR-0050 Stage 2 update: a minimal per-TEID session map (TeidSessionStore below) now DOES exist
// -- SMF's real address and this session's CP F-SEID/URR ID, remembered only for as long as it
// takes to address a real, unsolicited Sx Session Report Request back to SMF once the datapath's
// real per-TEID byte counter (nfs/upf/bpf/gtpu_decap.bpf.c) crosses a provisioned Volume
// Threshold/Quota. Still in-memory only, still lost on restart -- no real Session
// Modification/Deletion exists yet to ever remove an entry either (a real, disclosed gap, not
// urgent while this project has no process-restart/session-teardown testing).
//
// UPDATE (ADR-0203, gap-closure task #162): UPF's first-ever real inbound SBI HTTP/2 server,
// TLS 1.3 + mTLS + OAuth2-verified like every other NF in this project, on its own dedicated
// thread/io_context (run_sbi_server, started from main() alongside run_nrf_lifecycle and
// run_pfcp_lifecycle -- three real, independent threads now, not two).
// - TS29564_Nupf_EventExposure.yaml (api root /nupf-ee/v1): all 3 operations, backed by a new
//   EventSubscriptionStore (event_subscription_store.hpp -- same real assign-id/store/remove
//   shape as nfs/smf/src's own ADR-0201 store, deliberately re-implemented rather than shared,
//   since NFs may not include each other's private headers). CreateSubscription real structural
//   validation of CreateEventSubscription's required subscription (itself requiring
//   eventList/eventNotifyUri/notifyCorrelationId/eventReportingMode/nfId), real 201+Location.
//   ModifySubscription real get/404 then real RFC 6902 JSON Patch
//   (nlohmann::json::patch()) against the stored subscription, real 200. DeleteSubscription real
//   get/404-then-remove/204. Disclosed: no real event notification delivery exists -- this UPF
//   has no real QoS-monitoring/usage-measurement/NAT-mapping data production pipeline behind any
//   of the real EventType values (QOS_MONITORING, USER_DATA_USAGE_MEASURES, ...), so nothing
//   would ever have real data to notify with even if delivery were wired up.
// - TS29564_Nupf_GetUEPrivateIPaddrAndIdentifiers.yaml (api root /nupf-gueip/v1):
//   SearchUeIpInfo, real query-parameter parsing (all optional per spec), then a real, honestly-
//   empty UeIpInfo{} 200 -- disclosed: this UPF's own real per-session state
//   (TeidSessionStore/SeidToTeidStore) tracks F-TEID/CP-SEID for Sx reporting, not any real
//   private/public UE IP address or NAT mapping (no real NAT44/CGN capability exists anywhere in
//   this build), so there is no real data to search.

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
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <span>
#include <stop_token>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "TS29564_Nupf_GetUEPrivateIPaddrAndIdentifiers.hpp"
#include "datapath.hpp"
#include "event_subscription_store.hpp"
#include "li_poi.hpp"
#include "mbs.hpp"
#include "n6_config.hpp"
#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/pfd_ies.hpp"
#include "pfcp_core/session_ies.hpp"
#include "pfcp_sequence.hpp"
#include "report_sender.hpp"
#include "sdf_classifier.hpp"
#include "traffic_endpoint.hpp"
#include "usage_exposure.hpp"

// docs/DECISIONS.md ADR-0077 -- no hardcoded deployment literal in source.
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/upf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/upf/CMakeLists.txt)"
#endif

namespace {

using nlohmann::json;

constexpr const char* kNfType = "UPF";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// TS29564_Nupf_EventExposure.yaml / TS29564_Nupf_GetUEPrivateIPaddrAndIdentifiers.yaml own real
// api roots (ADR-0203), confirmed via each YAML's own `servers:` block.
constexpr const char* kEeApiRoot = "/nupf-ee/v1";
constexpr const char* kGueipApiRoot = "/nupf-gueip/v1";

// ADR-0050 Stage 2: what UPF needs to remember, per allocated uplink TEID, to address a real
// unsolicited Sx Session Report Request back to SMF once a Volume Threshold/Quota crossing fires.
// Populated by run_pfcp_lifecycle's main thread on Session Establishment; read (and its per-URR
// UR-SEQN counter advanced) from Datapath's own ring-buffer-polling thread whenever the usage
// report handler fires -- hence the mutex, unlike every other piece of session-establishment state
// in this file, which never leaves run_pfcp_lifecycle's single thread.
struct UrrSessionInfo {
    boost::asio::ip::udp::endpoint smf_endpoint;
    std::uint64_t cp_seid = 0;
    std::uint32_t urr_id = 0;
};

class TeidSessionStore {
public:
    void put(std::uint32_t teid, UrrSessionInfo info) {
        std::lock_guard<std::mutex> lock(mutex_);
        sessions_[teid] = info;
        next_ur_seqn_[teid] = 1; // TS 29.244 UR-SEQN: this project's own per-URR counter, not the
                                 // PFCP header's separate node-level Sequence Number (see
                                 // usage_report_handler's own comment on that distinction).
    }

    // Returns the session info plus the UR-SEQN to use for this report, advancing the counter for
    // next time. std::nullopt if no Create URR was ever provisioned for this TEID (e.g. the usage
    // report handler firing for a TEID this store never learned about -- shouldn't happen given
    // the datapath only counts TEIDs register_urr was called for, but checked rather than assumed).
    std::optional<std::pair<UrrSessionInfo, std::uint32_t>>
    get_and_advance_seqn(std::uint32_t teid) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = sessions_.find(teid);
        if (it == sessions_.end()) {
            return std::nullopt;
        }
        const std::uint32_t seqn = next_ur_seqn_[teid]++;
        return std::make_pair(it->second, seqn);
    }

    // ADR-0050 Stage 5: a pure, non-mutating read -- Session Modification Response needs this
    // session's real cp_seid (to address the response correctly, TS 29.244's addressing rule) but
    // must not advance the UR-SEQN counter as a side effect of that lookup.
    std::optional<UrrSessionInfo> get(std::uint32_t teid) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = sessions_.find(teid);
        if (it == sessions_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    // ADR-0863: where to report a session to, with or without a URR. `association`: where the
    // CP function sent the request from (ADR-0951).
    void put_peer(std::uint32_t teid,
                  boost::asio::ip::udp::endpoint endpoint,
                  std::uint64_t seid,
                  boost::asio::ip::udp::endpoint association) {
        std::lock_guard<std::mutex> lock(mutex_);
        peers_[teid] = {std::move(endpoint), seid};
        associations_[teid] = std::move(association);
    }
    bool belongs_to(std::uint32_t teid, const boost::asio::ip::udp::endpoint& association) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = associations_.find(teid);
        return it != associations_.end() && it->second == association;
    }
    // Where the reports of this CP function's sessions go.
    std::set<boost::asio::ip::udp::endpoint>
    report_targets(const boost::asio::ip::udp::endpoint& association) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::set<boost::asio::ip::udp::endpoint> out{association};
        for (const auto& [teid, from] : associations_) {
            if (from == association) {
                out.insert(peers_.at(teid).first);
            }
        }
        return out;
    }
    std::optional<std::pair<boost::asio::ip::udp::endpoint, std::uint64_t>>
    peer(std::uint32_t teid) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = peers_.find(teid);
        return it == peers_.end() ? std::nullopt : std::make_optional(it->second);
    }

    // ADR-0071, gap-closure Tier 1d: real Session Deletion cleanup -- without this, a deleted
    // session's entry would live here for the rest of the process's lifetime (this project's own
    // disclosed "no restart/session-teardown testing yet" gap, from before Session Deletion had
    // any handler at all, no longer applies once this is called from one). No-op if the TEID isn't
    // present (already removed, or never had a URR).
    void remove(std::uint32_t teid) {
        std::lock_guard<std::mutex> lock(mutex_);
        sessions_.erase(teid);
        next_ur_seqn_.erase(teid);
        peers_.erase(teid);
        associations_.erase(teid);
    }

private:
    std::mutex mutex_;
    std::unordered_map<std::uint32_t, UrrSessionInfo> sessions_;
    std::unordered_map<std::uint32_t, std::uint32_t> next_ur_seqn_;
    std::unordered_map<std::uint32_t, std::pair<boost::asio::ip::udp::endpoint, std::uint64_t>>
        peers_;
    std::unordered_map<std::uint32_t, boost::asio::ip::udp::endpoint> associations_;
};

// ADR-0050 Stage 5: resolves a real Session Modification Request's header SEID (this UPF's own
// F-SEID for the session, allocated at Establishment -- see SessionEstablishmentResult::up_seid)
// back to the TEID it corresponds to. Written and read on run_pfcp_lifecycle's single thread only
// (unlike TeidSessionStore, no datapath-thread access here) -- mutex-guarded anyway, for the same
// "don't rely on today's single-thread access staying true" reasoning already applied elsewhere in
// this file.
class SeidToTeidStore {
public:
    void put(std::uint64_t seid, std::uint32_t teid) {
        std::lock_guard<std::mutex> lock(mutex_);
        seid_to_teid_[seid] = teid;
    }

    std::optional<std::uint32_t> get(std::uint64_t seid) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = seid_to_teid_.find(seid);
        if (it == seid_to_teid_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    std::vector<std::pair<std::uint64_t, std::uint32_t>> all() {
        std::lock_guard<std::mutex> lock(mutex_);
        return {seid_to_teid_.begin(), seid_to_teid_.end()};
    }

    // ADR-0071: same real Session Deletion cleanup rationale as TeidSessionStore::remove above.
    void remove(std::uint64_t seid) {
        std::lock_guard<std::mutex> lock(mutex_);
        seid_to_teid_.erase(seid);
    }

private:
    std::mutex mutex_;
    std::unordered_map<std::uint64_t, std::uint32_t> seid_to_teid_;
};

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #107 part 2, ADR-0086): provisioning-plane
// storage for PFDs pushed by a real Sx PFD Management Request (TS 29.244 §7.4.3), keyed by
// Application ID. Real, disclosed gap: this project's UPF has no Application Detection Filter
// (ADF) traffic-classification engine yet, so nothing on the data-plane side actually reads from
// this store today -- it exists so PFDs can be received, replaced, and deleted correctly per the
// real spec semantics (see build_pfd_management_response_ies's own comment), a real, separate,
// much larger gap than this message pair alone. Only ever touched by run_pfcp_lifecycle's own
// single thread today; mutex-guarded anyway, same "don't rely on today's single-thread access
// staying true" reasoning as SeidToTeidStore above.
class PfdStore {
public:
    void put(const std::string& application_id, std::vector<pfcp_core::PfdContents> pfds) {
        std::lock_guard<std::mutex> lock(mutex_);
        pfds_by_app_id_[application_id] = std::move(pfds);
    }

    void remove(const std::string& application_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        pfds_by_app_id_.erase(application_id);
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        pfds_by_app_id_.clear();
    }

    std::size_t application_count() {
        std::lock_guard<std::mutex> lock(mutex_);
        return pfds_by_app_id_.size();
    }

private:
    std::mutex mutex_;
    std::unordered_map<std::string, std::vector<pfcp_core::PfdContents>> pfds_by_app_id_;
};

// Same pattern as every other NF's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019), with
// one real difference: UPF has no HTTP2 server of its own to advertise (see file header) -- this
// is purely an outbound SBI client role.
// ADR-0661: one NFService of the UPF's NF profile (TS29510_Nnrf_NFManagement.yaml NFService).
json upf_service(const char* name,
                 const char* api_full_version,
                 const std::string& ipv4,
                 unsigned short port) {
    return json{
        {"serviceInstanceId", name},
        {"serviceName", name},
        {"versions",
         json::array({json{{"apiVersionInUri", "v1"}, {"apiFullVersion", api_full_version}}})},
        {"scheme", "https"},
        {"nfServiceStatus", "REGISTERED"},
        {"ipEndPoints", json::array({json{{"ipv4Address", ipv4}, {"port", port}}})},
    };
}

// The thread is a std::jthread that main() stops and joins before it returns, as the UDR's
// (ADR-0757): detached, it could still be inside OpenSSL while the exit handlers freed OpenSSL's
// locks.
// ADR-0872: what this UPF serves, for the SMF's choice (config/upf.json).
struct Serving {
    json slices = json::array(); // [{sNssai, dnns, dnais}]; empty: any session
    json tais = json::array();   // [Tai]; empty: everywhere
    int priority = 0;            // the lowest is used first
};

// UpfInfo of TS29510_Nnrf_NFManagement.yaml.
json upf_info(const Serving& serving) {
    json items = json::array();
    for (const auto& served : serving.slices) {
        json dnns = json::array();
        for (const auto& dnn : served.at("dnns")) {
            dnns.push_back({{"dnn", dnn}});
            if (const auto dnais = served.value("dnais", json::array()); !dnais.empty()) {
                dnns.back()["dnaiList"] = dnais; // ADR-0878
            }
        }
        items.push_back({{"sNssai", served.at("sNssai")}, {"dnnUpfInfoList", std::move(dnns)}});
    }
    json info{{"sNssaiUpfInfoList", std::move(items)}};
    if (!serving.tais.empty()) {
        info["taiList"] = serving.tais;
    }
    return info;
}

void run_nrf_lifecycle(const std::stop_token& stop,
                       const Serving& serving,
                       const std::string& upf_instance_id,
                       const std::string& nrf_base,
                       const std::string& advertised_ipv4,
                       unsigned short sbi_port) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/upf/cert.pem",
        .key_path = CERTS_DIR "/upf/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", upf_instance_id);

    constexpr int kHeartbeatSeconds = 30;

    json profile{
        {"nfInstanceId", upf_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({advertised_ipv4})}, // ADR-0466: not 127.0.0.1
        {"heartBeatTimer", kHeartbeatSeconds},
        // ADR-0661: the UPF's own SBI services, so a consumer (the SMF, TS 23.502 4.15.4.5.2 step
        // 4) can discover where Nupf_EventExposure is. apiFullVersion is each YAML's info.version.
        {"nfServices",
         json::array({upf_service("nupf-ee", "1.2.1", advertised_ipv4, sbi_port),
                      upf_service("nupf-gueip", "1.1.1", advertised_ipv4, sbi_port)})},
        {"priority", serving.priority},
    };
    if (!serving.slices.empty()) {
        profile["upfInfo"] = upf_info(serving);
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + upf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();

        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("upf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("upf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = upf_instance_id,
                                   .profile = profile,
                                   .log_name = "upf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// ADR-0661: a subscription this UPF cannot report, as TS 29.500 Table 5.2.7.2-1's
// OPTIONAL_IE_INCORRECT with the offending member in invalidParams.
sbi_core::http2::Response usage_rejection(const upf::usage_exposure::Rejection& r) {
    return sbi_core::http2::problem_response(
        400,
        "Bad Request",
        r.reason,
        "OPTIONAL_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(r.pointer), r.reason)});
}

// ADR-0661: the session's volumes for a USER_DATA_USAGE_MEASURES report, or nullopt when the UE
// IP names no session, there is no datapath, or the session has no URR.
std::optional<upf::usage_exposure::Measured>
usage_for(const upf::usage_exposure::Plan& plan,
          const upf::usage_exposure::SessionByUeIp& sessions_by_ue_ip,
          const upf::Datapath* datapath) {
    const auto teid = sessions_by_ue_ip.get(plan.ue);
    if (!teid.has_value() || datapath == nullptr) {
        return std::nullopt;
    }
    // The flows first: what comes in between is then in the session, never in a flow alone.
    auto flows = datapath->flow_volumes(*teid);
    const auto session = datapath->session_volumes(*teid);
    if (!session.has_value()) {
        return std::nullopt;
    }
    return upf::usage_exposure::Measured{*session, std::move(flows)};
}

// ADR-0661: sends the USER_DATA_USAGE_MEASURES reports that fall due (TS29564 eeNotification
// callback: POST {eventNotifyUri}, NotificationData, 204 expected). Once a second until stopped.
// A notification the consumer does not answer 204 is logged and not retried. A report due for a
// session with nothing to read (no session for the UE IP yet, no datapath, no URR) is skipped,
// and still counts towards maxReports and ONE_TIME.
void run_usage_reporting(std::stop_token stop,
                         upf::usage_exposure::Reporter& usage_reporter,
                         upf::EventSubscriptionStore& event_subs,
                         const upf::usage_exposure::SessionByUeIp& sessions_by_ue_ip,
                         const upf::Datapath* datapath) {
    namespace ue = upf::usage_exposure;
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/upf/cert.pem",
        .key_path = CERTS_DIR "/upf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    while (!stop.stop_requested()) {
        const auto now = ue::Clock::now();
        for (const auto& due : usage_reporter.due(now)) {
            if (due.last) {
                event_subs.remove(due.subscription_id);
            }
            if (due.expired) {
                spdlog::info("upf: ee subscription {} expired", due.subscription_id);
                continue;
            }
            const auto volumes = usage_for(due.plan, sessions_by_ue_ip, datapath);
            if (!volumes.has_value()) {
                spdlog::info("upf: ee subscription {}: no measured session for the UE IP, report "
                             "skipped",
                             due.subscription_id);
                continue;
            }
            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            req.url = due.plan.notify_uri;
            req.headers.emplace("content-type", "application/json");
            req.body = ue::notification_data(
                           due.plan, ue::notification_item(due.plan, *volumes, now, due.start))
                           .dump();
            const auto resp = client.send(req);
            if (!resp.has_value() || resp->status != 204) {
                spdlog::warn("upf: ee notification for subscription {} to {} not accepted ({})",
                             due.subscription_id,
                             due.plan.notify_uri,
                             resp.has_value() ? std::to_string(resp->status) : resp.error());
            }
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

// ADR-0203: UPF's first-ever real inbound SBI HTTP/2 server (TS29564_Nupf_EventExposure.yaml +
// TS29564_Nupf_GetUEPrivateIPaddrAndIdentifiers.yaml). Runs on its own dedicated thread/
// io_context, same "never on another subsystem's thread" reasoning as run_nrf_lifecycle above and
// AMF's own NGAP thread (ADR-0030/ADR-0031) -- blocks forever via its own ioc.run(), never
// returns.
void run_sbi_server(unsigned short port,
                    std::string sbi_bind_address,
                    upf::EventSubscriptionStore& event_subs,
                    upf::usage_exposure::Reporter& usage_reporter,
                    const upf::usage_exposure::SessionByUeIp& sessions_by_ue_ip,
                    upf::Datapath* datapath,
                    sbi_core::TpsLimitConfig tps_limit,
                    sbi_core::http2::AuthorizerConfig auth) {
    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/upf/cert.pem",
        .key_path = CERTS_DIR "/upf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    auto meter = sbi_core::get_meter("upf");
    auto ee_create_counter = meter->CreateUInt64Counter(
        "upf_ee_create_subscription_total", "Total Nupf_EventExposure CreateSubscription calls");
    auto ee_modify_counter = meter->CreateUInt64Counter(
        "upf_ee_modify_subscription_total", "Total Nupf_EventExposure ModifySubscription calls");
    auto ee_delete_counter = meter->CreateUInt64Counter(
        "upf_ee_delete_subscription_total", "Total Nupf_EventExposure DeleteSubscription calls");
    auto gueip_search_counter = meter->CreateUInt64Counter(
        "upf_gueip_search_ue_ip_info_total",
        "Total Nupf_GetUEPrivateIPaddrAndIdentifiers SearchUeIpInfo calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as every other NF's own bind (ADR-0014).
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service
    // (scopes nupf-ee, nupf-gueip) unless `oauth2_required` is false -- the UPF serves no
    // notification route.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        std::move(auth),
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));

    // P15 / P4.12 (ADR-0280): optional TPS ceiling from this NF's own config (`max_tps`,
    // `tps_burst`), overridable per deployment via SBI_MAX_TPS. Absent means unlimited, so this
    // changes nothing until an operator opts in.
    if (tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
        spdlog::info("TPS ceiling active: {} req/s sustained, burst {}",
                     tps_limit.sustained_tps,
                     tps_limit.burst > 0.0 ? tps_limit.burst : tps_limit.sustained_tps);
    }

    // ---- TS29564_Nupf_EventExposure.yaml ----

    server.add_route(
        "POST",
        std::string(kEeApiRoot) + "/ee-subscriptions",
        [&event_subs, &ee_create_counter, &usage_reporter, &sessions_by_ue_ip, datapath](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::CreateEventSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            // ADR-0661: USER_DATA_USAGE_MEASURES is reported; a subscription asking for what this
            // UPF cannot measure is refused rather than stored and never reported.
            namespace ue = upf::usage_exposure;
            const json sub_json = body->subscription;
            auto planned = ue::plan_for(sub_json);
            if (const auto* rejection = std::get_if<ue::Rejection>(&planned)) {
                return usage_rejection(*rejection);
            }
            const auto id = event_subs.create(body->subscription);
            ee_create_counter->Add(1);
            sbi_gen::CreatedEventSubscription resp_data;
            resp_data.subscription = body->subscription;
            resp_data.subscriptionId = id;
            json j = resp_data;
            if (auto* plan = std::get_if<ue::Plan>(&planned)) {
                const auto now = ue::Clock::now();
                usage_reporter.add(id, *plan, now);
                // immediateFlag: the current measurement goes in the 201's reportList.
                if (plan->immediate) {
                    if (const auto volumes = usage_for(*plan, sessions_by_ue_ip, datapath)) {
                        j["reportList"] =
                            json::array({ue::notification_item(*plan, *volumes, now, now)});
                        if (!usage_reporter.count_report(id, now)) {
                            event_subs.remove(id);
                        }
                    }
                }
            }
            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kEeApiRoot) + "/ee-subscriptions/" + id);
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kEeApiRoot) + "/ee-subscriptions/{subscriptionId}",
        [&event_subs, &ee_modify_counter, &usage_reporter](const sbi_core::http2::Request& req) {
            const auto sub_id = req.path_params.at("subscriptionId");
            auto existing = event_subs.get(sub_id);
            if (!existing.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            json patch_doc;
            try {
                patch_doc = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            json patched;
            try {
                patched = existing->patch(patch_doc);
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         std::string("Invalid JSON Patch: ") +
                                                             e.what(),
                                                         "INVALID_MSG_FORMAT");
            }
            sbi_gen::UpfEventSubscription updated;
            try {
                updated = patched.get<sbi_gen::UpfEventSubscription>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         std::string("Patched document invalid: ") +
                                                             e.what(),
                                                         sbi_core::http2::dto_error_cause(e));
            }
            // ADR-0661: the patched subscription is planned again; reporting restarts from now.
            auto planned = upf::usage_exposure::plan_for(json(updated));
            if (const auto* rejection = std::get_if<upf::usage_exposure::Rejection>(&planned)) {
                return usage_rejection(*rejection);
            }
            if (auto* plan = std::get_if<upf::usage_exposure::Plan>(&planned)) {
                usage_reporter.add(sub_id, *plan, upf::usage_exposure::Clock::now());
            } else {
                usage_reporter.remove(sub_id);
            }
            event_subs.update(sub_id, patched);
            ee_modify_counter->Add(1);
            json j = updated;
            return sbi_core::http2::Response::json(200, j.dump());
        });

    server.add_route(
        "DELETE",
        std::string(kEeApiRoot) + "/ee-subscriptions/{subscriptionId}",
        [&event_subs, &ee_delete_counter, &usage_reporter](const sbi_core::http2::Request& req) {
            const auto sub_id = req.path_params.at("subscriptionId");
            if (!event_subs.get(sub_id).has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No such subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            event_subs.remove(sub_id);
            usage_reporter.remove(sub_id); // ADR-0661
            ee_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ---- TS29564_Nupf_GetUEPrivateIPaddrAndIdentifiers.yaml ----

    server.add_route("GET",
                     std::string(kGueipApiRoot) + "/ue-ip-info",
                     [&gueip_search_counter](const sbi_core::http2::Request& req) {
                         gueip_search_counter->Add(1);
                         // Disclosed simplification: honestly-empty UeIpInfo -- this UPF's own real
                         // per- session state (TeidSessionStore/SeidToTeidStore) tracks
                         // F-TEID/CP-SEID for Sx reporting, not any real private/public UE IP
                         // address or NAT mapping (no real NAT44/CGN capability exists anywhere in
                         // this build).
                         sbi_gen::UeIpInfo resp_data;
                         json j = resp_data;
                         return sbi_core::http2::Response::json(200, j.dump());
                     });

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info(
        "upf: SBI server listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    sbi_core::run_multi_threaded(ioc); // blocks forever
}

// Builds a Heartbeat Response or Association Setup Response's IE region for the given sequence
// number, dispatched by run_pfcp_lifecycle below.
std::vector<std::uint8_t> build_heartbeat_response_ies(std::time_t start_time) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                         pfcp_core::encode_recovery_time_stamp(start_time));
    return ies;
}

// TS 29.244 Table 8.2.25-1, feature octet 5 bit 5 (FTUP): "F-TEID allocation / release in the UP
// function is supported by the UP function" -- true now that Stage 3 (ADR-0042) actually allocates
// F-TEIDs on CH request, so this must say so honestly rather than staying the all-zero
// "no optional features" bitmask Stage 1 originally sent.
std::vector<std::uint8_t> encode_up_function_features(bool vn_groups, bool mbs) {
    constexpr std::uint8_t kFtupBit = 0x10; // octet 5, bit 5
    constexpr std::uint8_t kEmpuBit = 0x01; // octet 6, bit 1: sends End Markers (ADR-0882)
    constexpr std::uint8_t kPdiuBit = 0x02; // octet 6, bit 2: Traffic Endpoints (ADR-0883)
    constexpr std::uint8_t kGcomBit = 0x80; // octet 7, bit 8: 5G VN groups (ADR-0929)
    constexpr std::size_t kMbschOctet = 9;  // octet 14, bit 1: counts MBS data (ADR-1097)
    std::vector<std::uint8_t> out{kFtupBit, kEmpuBit | kPdiuBit};
    if (vn_groups) {
        out.push_back(kGcomBit);
    }
    if (mbs) {
        out.resize(kMbschOctet + 1);
        out[kMbschOctet] = 0x01;
    }
    return out;
}

std::vector<std::uint8_t>
build_association_setup_response_ies(std::time_t start_time,
                                     std::array<std::uint8_t, 4> node_ipv4,
                                     bool sessions_retained,
                                     bool vn_groups,
                                     bool mbs) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                         pfcp_core::encode_node_id_ipv4(node_ipv4));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                         pfcp_core::encode_recovery_time_stamp(start_time));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::UpFunctionFeatures),
                         encode_up_function_features(vn_groups, mbs));
    if (sessions_retained) {
        pfcp_core::encode_ie(ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::PfcpAsRspFlags),
                             pfcp_core::encode_sessions_retained());
    }
    return ies;
}

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #107, ADR-0084): real TS 29.244 §7.4.4.3/
// §7.4.4.4 Sx Association Update Request/Response -- real IE table confirmed directly against
// the vendored spec text (specs/PFCP/29244-e30.pdf), same source ADR-0039 already established
// for every other PFCP message in this file. Real, disclosed scope: the request's own optional
// "Sx Association Release Request"/"Graceful Release Period"/"User Plane IP Resource Information"
// IEs (used when the UP function itself is the one requesting changes via this message) are not
// decoded -- this build only handles the CP-initiated "update my own Node ID's advertised
// features" direction, the one real scenario this lab's single-CP-per-UP topology actually needs.
// Real, disclosed limitation: UP/CP Function Features are unconditionally accepted/echoed back
// (RequestAccepted) -- this lab has no real per-feature negotiation state machine, same
// disclosed simplification AssociationSetupResponse's own encode_up_function_features
// already carries.
std::vector<std::uint8_t> build_association_update_response_ies(
    std::array<std::uint8_t, 4> node_ipv4, bool vn_groups, bool mbs) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                         pfcp_core::encode_node_id_ipv4(node_ipv4));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::UpFunctionFeatures),
                         encode_up_function_features(vn_groups, mbs));
    return ies;
}

// Real TS 29.244 §7.4.4.5/§7.4.4.6 Sx Association Release Request/Response -- real IE table
// confirmed against the same vendored spec text. Real, disclosed scope: a real Association
// Release conceptually tears down ALL Sx sessions associated with the releasing peer (TS 29.244
// §7.4.4 general text) -- this build accepts the release and logs it, but does NOT bulk-delete
// this UPF's own session state for the requesting peer (this lab's own single-CP-per-UP scope
// means Session Set Deletion, TS 29.244 §7.4.6, is the real, precise, FQ-CSID-scoped mechanism
// spec'd for exactly this cleanup -- a separate, still-open gap, not fabricated here as a side
// effect of this message instead).
std::vector<std::uint8_t>
build_association_release_response_ies(std::array<std::uint8_t, 4> node_ipv4) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                         pfcp_core::encode_node_id_ipv4(node_ipv4));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    return ies;
}

// Returns every top-level IE of `type` in `ies`, in wire order -- find_ie only returns the first
// match, which every message this project decoded before this one was content with (at most one
// real occurrence of any IE it cared about); PFD Management's own "Application ID's PFDs" and
// "PFD" IEs are real, spec-permitted repeated groups ("Several IEs with the same IE type may be
// present..."), so this project's first genuine need for a multi-match lookup.
std::vector<const pfcp_core::Ie*> find_all_ies(const std::vector<pfcp_core::Ie>& ies,
                                               std::uint16_t type) {
    std::vector<const pfcp_core::Ie*> matches;
    for (const auto& ie : ies) {
        if (ie.type == type) {
            matches.push_back(&ie);
        }
    }
    return matches;
}

// Real TS 29.244 §7.4.3.1/§7.4.3.2 Sx PFD Management Request/Response -- real IE tables confirmed
// directly against the vendored spec text. Real, replace-not-merge semantics per Table 7.4.3.1-1/
// 7.4.3.1-2's own condition text, applied literally: if the top-level "Application ID's PFDs" IE
// is absent from the whole message, delete every PFD stored for every Application ID; for each
// "Application ID's PFDs" group that IS present, if its own "PFD" child is absent, delete every
// PFD stored for just that Application ID; otherwise, the PFD Contents carried in this message
// become that Application ID's complete new set (not an incremental add). Real, disclosed scope
// narrowing matching this session's own AssociationUpdate/Release precedent: always responds
// Cause=RequestAccepted, no Offending IE support -- a malformed request is logged and the offending
// group is simply skipped rather than rejecting the whole message, since this project has no other
// real error case to distinguish it from (no admission-control/quota reason PFD provisioning would
// ever genuinely fail in this lab).
std::vector<std::uint8_t>
build_pfd_management_response_ies(const std::vector<std::uint8_t>& request_ies,
                                  PfdStore& pfd_store) {
    const auto ies = pfcp_core::decode_ies(request_ies);
    const auto app_pfds_ies =
        ies.has_value()
            ? find_all_ies(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::ApplicationIdsPfds))
            : std::vector<const pfcp_core::Ie*>{};

    if (app_pfds_ies.empty()) {
        pfd_store.clear();
        spdlog::info("upf: PFD Management Request carried no Application ID's PFDs -- cleared "
                     "all provisioned PFDs");
    } else {
        for (const auto* app_pfds_ie : app_pfds_ies) {
            const auto group = pfcp_core::decode_ies(app_pfds_ie->value);
            if (!group.has_value()) {
                spdlog::warn("upf: PFD Management Request has a malformed Application ID's PFDs "
                             "group, skipping it");
                continue;
            }
            const auto* app_id_ie = pfcp_core::find_ie(
                *group, static_cast<std::uint16_t>(pfcp_core::IeType::ApplicationId));
            if (app_id_ie == nullptr) {
                spdlog::warn("upf: PFD Management Request has an Application ID's PFDs group "
                             "missing the mandatory Application ID, skipping it");
                continue;
            }
            const auto application_id = pfcp_core::decode_application_id(app_id_ie->value);

            const auto pfd_context_ies =
                find_all_ies(*group, static_cast<std::uint16_t>(pfcp_core::IeType::PfdContext));
            if (pfd_context_ies.empty()) {
                pfd_store.remove(application_id);
                spdlog::info("upf: PFD Management Request deleted all PFDs for Application ID {}",
                             application_id);
                continue;
            }

            std::vector<pfcp_core::PfdContents> pfds;
            for (const auto* pfd_context_ie : pfd_context_ies) {
                const auto pfd_context = pfcp_core::decode_ies(pfd_context_ie->value);
                if (!pfd_context.has_value()) {
                    continue;
                }
                for (const auto& pfd_ie : *pfd_context) {
                    if (pfd_ie.type != static_cast<std::uint16_t>(pfcp_core::IeType::PfdContents)) {
                        continue;
                    }
                    auto contents = pfcp_core::decode_pfd_contents(pfd_ie.value);
                    if (contents.has_value()) {
                        pfds.push_back(std::move(*contents));
                    }
                }
            }
            pfd_store.put(application_id, pfds);
            spdlog::info("upf: PFD Management Request provisioned {} PFD(s) for Application ID {}",
                         pfds.size(),
                         application_id);
        }
    }

    std::vector<std::uint8_t> resp_ies;
    pfcp_core::encode_ie(resp_ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    return resp_ies;
}

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #107, ADR-0087): real TS 29.244 §7.4.5.1 Sx
// Node Report Request, reporting a User Plane Path Failure Report toward one remote GTP-U peer.
// This is UP-function-initiated (the spec's own §7.4.5.1.1: "sent... by the UP function"), so
// unlike every earlier PFCP builder in this file, it produces a REQUEST this UPF would send, not a
// response to one it received -- same real direction as this file's own SessionReportRequest
// (built inline in the datapath's usage_report_handler below) and Association Setup Request (SMF
// side, nfs/smf/src/main.cpp).
//
// Real, disclosed gap: this project's UPF has no live GTP-U path-failure DETECTION (the eBPF/XDP
// datapath, ADR-0043, decapsulates/forwards; it does not monitor peer reachability) -- so nothing
// in this codebase calls this function yet. It exists, byte-correct and unit-tested, so a real
// detector can call it once one exists, matching this project's own established precedent of
// building a real send-side function ahead of its live trigger (ReportSender's own
// SessionReportRequest machinery, ADR-0050 Stage 2, was built the same way before Stage 5 gave it
// a real caller).
// [[maybe_unused]]: real, disclosed above -- no live caller exists yet (no path-failure detector),
// same reasoning applied here as everywhere else in this codebase to a genuinely unused-for-now
// but real, tested, spec-correct function.
[[maybe_unused]] std::vector<std::uint8_t>
build_node_report_request_ies(std::array<std::uint8_t, 4> node_ipv4,
                              std::array<std::uint8_t, 4> failed_remote_peer_ipv4) {
    pfcp_core::NodeReportType report_type;
    report_type.user_plane_path_failure_report = true;

    std::vector<std::uint8_t> failure_report_ies;
    pfcp_core::encode_ie(failure_report_ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::RemoteGtpuPeer),
                         pfcp_core::encode_remote_gtpu_peer_ipv4(failed_remote_peer_ipv4));

    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                         pfcp_core::encode_node_id_ipv4(node_ipv4));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeReportType),
                         pfcp_core::encode_node_report_type(report_type));
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::UserPlanePathFailureReport),
                         failure_report_ies);
    return ies;
}

// ADR-0929: a group-level N4 session of a 5G VN group (TS 23.501 5.8.2.13). It is no session of a
// UE: no URR, no QER, and nothing on N3.
struct VnGroupSessions {
    struct Owner {
        boost::asio::ip::udp::endpoint smf;
        std::uint64_t cp_seid = 0;
    };
    std::map<std::uint64_t, Owner> by_seid; // this UPF's SEID
    // Where there is no datapath: the rules are kept all the same.
    upf::vn::Table without_datapath;
};

// Table 7.5.3.1-1 / 7.5.5.1-1: Cause, and a Created PDR for each F-TEID given.
void append_vn_answer(std::vector<std::uint8_t>& ies,
                      const upf::vn::Table::Change& change,
                      std::array<std::uint8_t, 4> node_ipv4) {
    pfcp_core::encode_ie(ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(change.ok ? pfcp_core::Cause::RequestAccepted
                                                           : pfcp_core::Cause::RequestRejected));
    for (const auto& [pdr_id, teid] : change.n19_teids) {
        std::vector<std::uint8_t> created;
        pfcp_core::encode_ie(created,
                             static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                             pfcp_core::encode_pdr_id(pdr_id));
        pfcp_core::encode_ie(created,
                             static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                             pfcp_core::encode_f_teid_allocated_ipv4(teid, node_ipv4));
        pfcp_core::encode_ie(
            ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr), created);
    }
}

upf::vn::Table::Change apply_vn_rules(upf::vn::Table& table,
                                      std::uint64_t seid,
                                      const std::vector<std::uint8_t>& request_ies,
                                      std::uint32_t& next_teid) {
    const auto rules = upf::vn::rules_from(request_ies);
    if (!rules.has_value()) {
        spdlog::warn("upf: 5G VN group session {:#x}: a rule that this UPF cannot do", seid);
        return {};
    }
    auto change = table.apply(seid, *rules, next_teid);
    if (change.ok) {
        spdlog::info("upf: 5G VN group session {:#x}: {} rule(s) more, {} fewer, {} member(s) at "
                     "other UPFs",
                     seid,
                     rules->pdrs.size(),
                     rules->remove_pdrs.size(),
                     table.remote_members());
    } else {
        spdlog::warn("upf: 5G VN group session {:#x}: rules refused (they do not fit together, or "
                     "vn_max_remote_members is reached)",
                     seid);
    }
    return change;
}

struct SessionEstablishmentResult {
    std::vector<std::uint8_t> ies;
    // The header SEID for this response: TS 29.244's addressing rule ("the sending entity uses
    // the SEID value provided by the corresponding receiving entity") means UPF's response header
    // must carry the value the CP F-SEID IE in the request said to use -- not UPF's own new SEID.
    std::uint64_t response_header_seid = 0;
    // The address in the CP F-SEID IE (dotted quad): with the SEID it is the F-SEID the SMF's LI
    // CC-TF names as a target (ADR-0464).
    std::string cp_address;
    // Set whenever the session got an uplink F-TEID, with or without a URR: it has to be found
    // again for a Session Modification or Deletion (ADR-0071), and its flows may have URRs
    // (ADR-0878).
    std::optional<std::uint32_t> allocated_teid;
    std::optional<std::uint32_t> urr_id; // the session's own URR, when it has one
    // ADR-0050 Stage 5: this UPF's own newly-generated F-SEID for the session -- exposed so
    // run_pfcp_lifecycle can register it in SeidToTeidStore (a later real Session Modification
    // Request addresses this session using exactly this value, per the same addressing rule this
    // struct's own response_header_seid comment already documents).
    std::uint64_t up_seid = 0;
};

// ADR-0745 (UPF part): the service data flow PDRs of a request -- the Create PDRs carrying SDF
// Filter IEs (TS 29.244 V19.6.0 8.2.5), next to the session's default PDR -- and the URR and QER
// IDs they reference. Without any SDF PDR every "first IE" selection below is the one this file
// always made, so a single-PDR session is handled byte for byte as before.
struct SdfPlan {
    std::vector<upf::sdf::ParsedPdr> pdrs;
    std::set<const pfcp_core::Ie*> pdr_ies;
    std::set<std::uint32_t> urr_ids;
    std::set<std::uint32_t> qer_ids;
};

SdfPlan sdf_plan_of(const std::vector<pfcp_core::Ie>& ies) {
    SdfPlan plan;
    for (const auto* ie : upf::sdf::find_all(ies, pfcp_core::IeType::CreatePdr)) {
        auto pdr = upf::sdf::parse_create_pdr(ie->value);
        if (!pdr.has_value() || pdr->flow_descriptions.empty()) {
            continue;
        }
        plan.pdr_ies.insert(ie);
        if (pdr->urr_id.has_value()) {
            plan.urr_ids.insert(*pdr->urr_id);
        }
        if (pdr->qer_id.has_value()) {
            plan.qer_ids.insert(*pdr->qer_id);
        }
        plan.pdrs.push_back(std::move(*pdr));
    }
    return plan;
}

// The ID (URR ID / QER ID) inside a grouped Create/Update URR or QER IE.
std::optional<std::uint32_t> grouped_rule_id(const pfcp_core::Ie& ie, pfcp_core::IeType id_type) {
    const auto inner = pfcp_core::decode_ies(ie.value);
    const auto* id_ie = inner.has_value()
                            ? pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(id_type))
                            : nullptr;
    if (id_ie == nullptr) {
        return std::nullopt;
    }
    if (id_type == pfcp_core::IeType::PdrId) {
        const auto id = pfcp_core::decode_pdr_id(id_ie->value);
        return id.has_value() ? std::optional<std::uint32_t>(*id) : std::nullopt;
    }
    return id_type == pfcp_core::IeType::UrrId ? pfcp_core::decode_urr_id(id_ie->value)
                                               : pfcp_core::decode_qer_id(id_ie->value);
}

// The session's own (non-SDF) Create PDR: the first not in the plan; the first of all when every
// Create PDR is an SDF PDR (the behaviour before ADR-0745).
const pfcp_core::Ie* session_create_pdr(const std::vector<pfcp_core::Ie>& ies,
                                        const SdfPlan& plan) {
    for (const auto* ie : upf::sdf::find_all(ies, pfcp_core::IeType::CreatePdr)) {
        if (!plan.pdr_ies.contains(ie)) {
            return ie;
        }
    }
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreatePdr));
}

// The session's own URR or QER IE of `type`: the first whose ID no SDF PDR references.
const pfcp_core::Ie* session_rule_ie(const std::vector<pfcp_core::Ie>& ies,
                                     pfcp_core::IeType type,
                                     pfcp_core::IeType id_type,
                                     const std::set<std::uint32_t>& sdf_ids) {
    for (const auto* ie : upf::sdf::find_all(ies, type)) {
        const auto id = sdf_ids.empty() ? std::nullopt : grouped_rule_id(*ie, id_type);
        if (!id.has_value() || !sdf_ids.contains(*id)) {
            return ie;
        }
    }
    return nullptr;
}

// Installs the plan's SDF PDRs on the session `teid` (its N3 F-TEID). An uplink SDF PDR is taken
// only when its F-TEID is a CH request with the same CHOOSE ID as the session's default PDR (8.2.3:
// same F-TEID), and gets its own Created PDR with that F-TEID (Table 7.5.3.1-1: present when the
// UP function was requested to allocate a local F-TEID for the PDR). An uplink SDF PDR asking for
// an F-TEID of its own is not supported (one N3 tunnel per session in this datapath): logged and
// not installed. Returns the number of SDF PDRs not installed.
std::size_t install_sdf_pdrs(const std::vector<pfcp_core::Ie>& ies,
                             const SdfPlan& plan,
                             const std::optional<upf::sdf::ParsedPdr>& session_pdr,
                             std::uint32_t teid,
                             const std::optional<std::array<std::uint8_t, 4>>& node_ipv4,
                             std::vector<std::uint8_t>* ies_out,
                             upf::Datapath* datapath) {
    std::size_t skipped = 0;
    upf::sdf::Classifier* classifier = datapath != nullptr ? &datapath->sdf_classifier() : nullptr;
    if (classifier != nullptr && session_pdr.has_value()) {
        classifier->set_default_precedence(teid, session_pdr->precedence);
    }
    upf::sdf::NewFlows flows; // ADR-0964: installed at once, below
    for (const auto& pdr : plan.pdrs) {
        const auto rule = upf::sdf::rule_from(pdr);
        if (!rule.has_value()) {
            spdlog::warn("upf: SDF PDR {} not installed: source interface not Access/Core or a "
                         "flow description outside the supported IPFilterRule subset",
                         pdr.pdr_id);
            ++skipped;
            continue;
        }
        if (rule->uplink) {
            // ADR-0883: a PDR in a later request names the F-TEID by its Traffic Endpoint, and
            // no Created PDR answers it.
            const bool of_known_endpoint =
                pdr.traffic_endpoint.has_value() &&
                (classifier == nullptr || classifier->has_endpoint(teid, *pdr.traffic_endpoint));
            const bool shares_session_teid = pdr.f_teid_choose && pdr.choose_id.has_value() &&
                                             session_pdr.has_value() &&
                                             session_pdr->choose_id == pdr.choose_id &&
                                             node_ipv4.has_value() && ies_out != nullptr;
            if (!shares_session_teid && !of_known_endpoint) {
                spdlog::warn("upf: uplink SDF PDR {} not installed: it needs the session's Traffic "
                             "Endpoint or an F-TEID CH request with the session PDR's CHOOSE ID",
                             pdr.pdr_id);
                ++skipped;
                continue;
            }
            if (shares_session_teid) {
                std::vector<std::uint8_t> created_pdr;
                pfcp_core::encode_ie(created_pdr,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                                     pfcp_core::encode_pdr_id(pdr.pdr_id));
                pfcp_core::encode_ie(created_pdr,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                                     pfcp_core::encode_f_teid_allocated_ipv4(teid, *node_ipv4));
                pfcp_core::encode_ie(*ies_out,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr),
                                     created_pdr);
            }
        }
        flows.rules.push_back(*rule);
        spdlog::info("upf: SDF PDR {} ({}, precedence {}, {} filter(s), URR {}, QER {}) on TEID "
                     "{:#x}",
                     pdr.pdr_id,
                     rule->uplink ? "uplink" : "downlink",
                     pdr.precedence,
                     rule->filters.size(),
                     pdr.urr_id.has_value() ? std::to_string(*pdr.urr_id) : "-",
                     pdr.qer_id.has_value() ? std::to_string(*pdr.qer_id) : "-",
                     teid);
    }
    if (classifier == nullptr) {
        return skipped;
    }
    // The SDF PDRs' QERs: QFI and Gate Status (8.2.7). Gate Status is mandatory in a Create QER
    // (Table 7.5.2.5-1); an SDF QER without a decodable one is installed with both gates closed
    // rather than left open (fail closed -- the SMF closes them when the CHF granted no units).
    for (const auto* ie : upf::sdf::find_all(ies, pfcp_core::IeType::CreateQer)) {
        const auto id = grouped_rule_id(*ie, pfcp_core::IeType::QerId);
        if (!id.has_value() || !plan.qer_ids.contains(*id)) {
            continue;
        }
        auto qer = upf::sdf::parse_qer(ie->value);
        if (!qer.has_value() || !qer->gate.has_value()) {
            spdlog::warn("upf: SDF Create QER {} without a valid Gate Status: both gates closed",
                         *id);
            upf::sdf::QerInfo closed;
            closed.qer_id = *id;
            closed.qfi = qer.has_value() ? qer->qfi : std::nullopt;
            closed.gate = pfcp_core::GateStatus{true, true};
            qer = closed;
        }
        flows.qers.push_back(*qer);
        const auto mbr = qer->mbr.value_or(pfcp_core::Mbr{});
        spdlog::info("upf: SDF QER {} on TEID {:#x}: ul_gate={} dl_gate={} mbr_ul_kbps={} "
                     "mbr_dl_kbps={}",
                     qer->qer_id,
                     teid,
                     qer->gate->ul_closed ? "CLOSED" : "OPEN",
                     qer->gate->dl_closed ? "CLOSED" : "OPEN",
                     mbr.ul_kbps,
                     mbr.dl_kbps);
    }
    for (const auto* ie : upf::sdf::find_all(ies, pfcp_core::IeType::CreateUrr)) {
        const auto id = grouped_rule_id(*ie, pfcp_core::IeType::UrrId);
        if (!id.has_value() || !plan.urr_ids.contains(*id)) {
            continue;
        }
        if (const auto limits = upf::sdf::parse_urr_limits(ie->value); limits.has_value()) {
            flows.urrs.push_back(*limits);
            spdlog::info("upf: SDF URR {} on TEID {:#x}: threshold={} quota={} octets",
                         limits->urr_id,
                         teid,
                         limits->volume_threshold,
                         limits->volume_quota);
        } else {
            spdlog::warn(
                "upf: SDF Create URR {} malformed (no URR ID or an IE that does not decode), not "
                "metered",
                *id);
        }
    }
    classifier->install(teid, std::move(flows));
    return skipped;
}

// Session Establishment (TS 29.244 §7.5.2/§7.5.3, ADR-0042). Decodes the CP F-SEID and the first
// Create PDR/Create FAR pair, allocates a real local F-TEID (if the PDI's F-TEID requested CH)
// and a real UP F-SEID, and builds the response. `next_seid`/`next_teid` are simple counters --
// safe as plain (non-atomic) locals since this function only ever runs on run_pfcp_lifecycle's
// single thread.
std::optional<SessionEstablishmentResult>
build_session_establishment_response_ies(const std::vector<std::uint8_t>& received_ies,
                                         std::array<std::uint8_t, 4> node_ipv4,
                                         std::uint64_t& next_seid,
                                         std::uint32_t& next_teid,
                                         upf::Datapath* datapath) {
    const auto expanded = upf::endpoint::expand(received_ies); // ADR-0883
    if (!expanded.has_value()) {
        spdlog::warn("upf: Session Establishment Request with a Traffic Endpoint that cannot be "
                     "used, or not decodable");
        return std::nullopt;
    }
    const auto& request_ies = expanded->ies;
    const auto ies = pfcp_core::decode_ies(request_ies);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* cp_f_seid_ie =
        pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::FSeid));
    // ADR-0745: the SDF PDRs and their URRs/QERs; the rest is the session's own default PDR.
    const SdfPlan sdf_plan = sdf_plan_of(*ies);
    const auto* create_pdr_ie = session_create_pdr(*ies, sdf_plan);
    if (cp_f_seid_ie == nullptr || create_pdr_ie == nullptr) {
        spdlog::warn(
            "upf: Session Establishment Request missing mandatory CP F-SEID or Create PDR");
        return std::nullopt;
    }
    const auto cp_f_seid = pfcp_core::decode_f_seid_ipv4(cp_f_seid_ie->value);
    if (!cp_f_seid.has_value()) {
        spdlog::warn("upf: Session Establishment Request has a malformed CP F-SEID");
        return std::nullopt;
    }

    const auto pdr_ies = pfcp_core::decode_ies(create_pdr_ie->value);
    const auto* pdr_id_ie =
        pdr_ies.has_value()
            ? pfcp_core::find_ie(*pdr_ies, static_cast<std::uint16_t>(pfcp_core::IeType::PdrId))
            : nullptr;
    const auto* pdi_ie =
        pdr_ies.has_value()
            ? pfcp_core::find_ie(*pdr_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Pdi))
            : nullptr;
    const auto pdr_id =
        pdr_id_ie != nullptr ? pfcp_core::decode_pdr_id(pdr_id_ie->value) : std::nullopt;

    // ADR-0050 Stage 2: the real Create URR IE (TS 29.244 §7.5.2.4), if SMF's Stage 1 provisioned
    // one from CHF's actual grant (ADR-0048's Nchf_ConvergedCharging_Create) -- top-level sibling
    // of Create PDR/Create FAR, not nested inside either. Only the fields Annex C.2.1.1's volume-
    // based flow uses are read; URR ID is read from the wire rather than assumed to always be 1,
    // since nothing about UPF's own logic depends on SMF's specific numbering choice.
    const auto* create_urr_ie = session_rule_ie(
        *ies, pfcp_core::IeType::CreateUrr, pfcp_core::IeType::UrrId, sdf_plan.urr_ids);
    std::optional<std::uint32_t> urr_id;
    std::optional<std::uint64_t> urr_volume_threshold;
    std::optional<std::uint64_t> urr_volume_quota;
    // ADR-0806: the time part (Measurement Method DURAT, Time Threshold, Time Quota, Inactivity
    // Detection Time); the same parse as an SDF URR's.
    std::optional<upf::usage::TimeLimits> urr_time;
    if (create_urr_ie != nullptr) {
        if (const auto parsed = upf::sdf::parse_urr_limits(create_urr_ie->value);
            parsed.has_value() && parsed->measure_duration.value_or(false)) {
            urr_time = upf::usage::TimeLimits{true,
                                              parsed->time_threshold_s.value_or(0),
                                              parsed->time_quota_s.value_or(0),
                                              parsed->inactivity_detection_s.value_or(0)};
        }
        const auto urr_ies = pfcp_core::decode_ies(create_urr_ie->value);
        if (urr_ies.has_value()) {
            const auto* urr_id_ie =
                pfcp_core::find_ie(*urr_ies, static_cast<std::uint16_t>(pfcp_core::IeType::UrrId));
            const auto* threshold_ie = pfcp_core::find_ie(
                *urr_ies, static_cast<std::uint16_t>(pfcp_core::IeType::VolumeThreshold));
            const auto* quota_ie = pfcp_core::find_ie(
                *urr_ies, static_cast<std::uint16_t>(pfcp_core::IeType::VolumeQuota));
            if (urr_id_ie != nullptr) {
                urr_id = pfcp_core::decode_urr_id(urr_id_ie->value);
            }
            if (threshold_ie != nullptr) {
                urr_volume_threshold = pfcp_core::decode_volume_total(threshold_ie->value);
            }
            if (quota_ie != nullptr) {
                urr_volume_quota = pfcp_core::decode_volume_total(quota_ie->value)
                                       .transform(upf::sdf::quota_octets);
            }
        }
        // ADR-0806: a URR measuring duration needs no Volume Threshold or Volume Quota (0: not
        // provisioned); otherwise both stay required, as before.
        if (urr_time.has_value() && urr_id.has_value()) {
            urr_volume_threshold = urr_volume_threshold.value_or(0);
            urr_volume_quota = urr_volume_quota.value_or(0);
        }
        if (!urr_id.has_value() || !urr_volume_threshold.has_value() ||
            !urr_volume_quota.has_value()) {
            spdlog::warn("upf: Session Establishment Request carried a malformed Create URR, "
                         "ignoring usage tracking for this session");
        }
    }

    // ADR-0071, gap-closure Tier 1d: the real Create QER IE (TS 29.244 Table 7.5.2.5-1), top-level
    // sibling of Create PDR/Create FAR/Create URR, same as the Create URR handling above. Real,
    // disclosed simplification matching Create URR's own established scope: only the first Create
    // QER is applied (this build's per-TEID datapath map holds one QER slot, same "one per
    // session" narrowing already applied to URR). Gate Status is real Mandatory in Create QER; a
    // request missing it is treated as malformed and this session gets no QoS enforcement, logged
    // rather than silently accepted. Maximum Bitrate is real Conditional -- absent means no real
    // MBR enforcement (register_qer's own header comment already documents mbr_ul_kbps=0 as that
    // exact case).
    const auto* create_qer_ie = session_rule_ie(
        *ies, pfcp_core::IeType::CreateQer, pfcp_core::IeType::QerId, sdf_plan.qer_ids);
    std::optional<pfcp_core::GateStatus> qer_gate_status;
    std::uint32_t qer_mbr_ul_kbps = 0;
    std::uint64_t qer_mbr_dl_kbps = 0;   // ADR-0846
    std::optional<std::uint8_t> qer_qfi; // ADR-0645: the downlink PDU Session Container's QFI
    if (create_qer_ie != nullptr) {
        const auto qer_ies = pfcp_core::decode_ies(create_qer_ie->value);
        if (qer_ies.has_value()) {
            if (const auto* qfi_ie = pfcp_core::find_ie(
                    *qer_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Qfi));
                qfi_ie != nullptr) {
                qer_qfi = pfcp_core::decode_qfi(qfi_ie->value);
            }
            const auto* gate_status_ie = pfcp_core::find_ie(
                *qer_ies, static_cast<std::uint16_t>(pfcp_core::IeType::GateStatus));
            const auto* mbr_ie =
                pfcp_core::find_ie(*qer_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Mbr));
            if (gate_status_ie != nullptr) {
                qer_gate_status = pfcp_core::decode_gate_status(gate_status_ie->value);
            }
            if (mbr_ie != nullptr) {
                if (const auto mbr = pfcp_core::decode_mbr(mbr_ie->value); mbr.has_value()) {
                    qer_mbr_ul_kbps = static_cast<std::uint32_t>(
                        std::min<std::uint64_t>(mbr->ul_kbps, 0xFFFFFFFFULL));
                    qer_mbr_dl_kbps = mbr->dl_kbps;
                }
            }
        }
        if (!qer_gate_status.has_value()) {
            spdlog::warn("upf: Session Establishment Request carried a malformed/incomplete "
                         "Create QER (missing Mandatory Gate Status), ignoring QoS enforcement "
                         "for this session");
        }
    }

    // ADR-0071: real Create BAR IE (TS 29.244 Table 7.5.2.6-1), parsed and acknowledged only --
    // the UPF buffers by its own limits (dl_buffering, ADR-0863) and this project's SMF sends no
    // BAR.
    const auto* create_bar_ie =
        pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreateBar));
    if (create_bar_ie != nullptr) {
        const auto bar_ies = pfcp_core::decode_ies(create_bar_ie->value);
        const auto* bar_id_ie =
            bar_ies.has_value()
                ? pfcp_core::find_ie(*bar_ies, static_cast<std::uint16_t>(pfcp_core::IeType::BarId))
                : nullptr;
        const auto bar_id =
            bar_id_ie != nullptr ? pfcp_core::decode_bar_id(bar_id_ie->value) : std::nullopt;
        if (bar_id.has_value()) {
            spdlog::info("upf: Create BAR {} acknowledged but not applied: the limits are those of "
                         "dl_buffering (ADR-0863)",
                         *bar_id);
        } else {
            spdlog::warn("upf: Session Establishment Request carried a malformed Create BAR "
                         "(missing Mandatory BAR ID)");
        }
    }

    SessionEstablishmentResult result;

    std::vector<std::uint8_t> ies_out;
    pfcp_core::encode_ie(ies_out,
                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                         pfcp_core::encode_node_id_ipv4(node_ipv4));
    pfcp_core::encode_ie(ies_out,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));

    pfcp_core::FSeid up_f_seid;
    up_f_seid.seid = next_seid++;
    up_f_seid.ipv4 = node_ipv4;
    result.up_seid = up_f_seid.seid;
    pfcp_core::encode_ie(ies_out,
                         static_cast<std::uint16_t>(pfcp_core::IeType::FSeid),
                         pfcp_core::encode_f_seid_ipv4(up_f_seid));

    if (pdr_id.has_value() && pdi_ie != nullptr) {
        const auto pdi_ies = pfcp_core::decode_ies(pdi_ie->value);
        const auto* f_teid_ie =
            pdi_ies.has_value()
                ? pfcp_core::find_ie(*pdi_ies, static_cast<std::uint16_t>(pfcp_core::IeType::FTeid))
                : nullptr;
        if (f_teid_ie != nullptr && pfcp_core::decode_f_teid_is_choose_request(f_teid_ie->value)) {
            const std::uint32_t allocated_teid = next_teid++;
            std::vector<std::uint8_t> created_pdr;
            pfcp_core::encode_ie(created_pdr,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                                 pfcp_core::encode_pdr_id(*pdr_id));
            pfcp_core::encode_ie(
                created_pdr,
                static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                pfcp_core::encode_f_teid_allocated_ipv4(allocated_teid, node_ipv4));
            pfcp_core::encode_ie(
                ies_out, static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr), created_pdr);
            spdlog::info("upf: allocated F-TEID {:#x} for PDR ID {}", allocated_teid, *pdr_id);
            // ADR-0043: registers the TEID with the real XDP program so it actually recognizes
            // and decapsulates uplink traffic for this PDR -- a no-op (logged, not fatal) if no
            // datapath was created (e.g. missing privileges, see datapath.hpp's own comment).
            if (datapath != nullptr) {
                datapath->register_teid(allocated_teid);
                if (urr_id.has_value() && urr_volume_threshold.has_value() &&
                    urr_volume_quota.has_value()) {
                    datapath->register_urr(
                        allocated_teid, *urr_volume_threshold, *urr_volume_quota);
                    spdlog::info(
                        "upf: registered URR {} for TEID {:#x}: threshold={} quota={} octets",
                        *urr_id,
                        allocated_teid,
                        *urr_volume_threshold,
                        *urr_volume_quota);
                    if (urr_time.has_value()) { // ADR-0806
                        datapath->set_urr_time(allocated_teid, *urr_time);
                        spdlog::info("upf: URR {} for TEID {:#x} measures duration: time "
                                     "threshold={} s, time quota={} s, inactivity detection={} s",
                                     *urr_id,
                                     allocated_teid,
                                     urr_time->threshold_s,
                                     urr_time->quota_s,
                                     urr_time->inactivity_detection_s);
                    }
                }
                if (qer_qfi.has_value()) {
                    datapath->set_downlink_qfi(allocated_teid, *qer_qfi); // ADR-0645
                }
                if (qer_gate_status.has_value()) {
                    datapath->register_qer(allocated_teid,
                                           qer_gate_status->ul_closed,
                                           qer_gate_status->dl_closed,
                                           qer_mbr_ul_kbps,
                                           qer_mbr_dl_kbps);
                    spdlog::info("upf: registered QER for TEID {:#x}: ul_gate={} dl_gate={} "
                                 "mbr_ul_kbps={} mbr_dl_kbps={}",
                                 allocated_teid,
                                 qer_gate_status->ul_closed ? "CLOSED" : "OPEN",
                                 qer_gate_status->dl_closed ? "CLOSED" : "OPEN",
                                 qer_mbr_ul_kbps,
                                 qer_mbr_dl_kbps);
                }
            }
            // ADR-0878: the session's way to its anchor UPF.
            const auto* far_id_ie =
                pfcp_core::find_ie(*pdr_ies, static_cast<std::uint16_t>(pfcp_core::IeType::FarId));
            const auto uplink_far_id =
                far_id_ie != nullptr ? pfcp_core::decode_far_id(far_id_ie->value) : std::nullopt;
            const auto n9 = upf::n9::request_from(request_ies, uplink_far_id);
            // ADR-0922: a session that is only passed on needs no anchor UPF yet.
            const auto anchor =
                n9.anchor.has_value() || !n9.relay_far_id.has_value()
                    ? n9.anchor
                    : std::optional(upf::n9::Anchor{.far_id = uplink_far_id.value_or(0)});
            if (anchor.has_value() && n9.tunnel_pdr_id.has_value()) {
                const std::uint32_t n9_teid = next_teid++;
                std::vector<std::uint8_t> created;
                pfcp_core::encode_ie(created,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                                     pfcp_core::encode_pdr_id(*n9.tunnel_pdr_id));
                pfcp_core::encode_ie(created,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                                     pfcp_core::encode_f_teid_allocated_ipv4(n9_teid, node_ipv4));
                pfcp_core::encode_ie(
                    ies_out, static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr), created);
                if (datapath != nullptr && n9.relay_far_id.has_value()) {
                    datapath->set_relay(
                        allocated_teid, *anchor, n9_teid, *n9.tunnel_pdr_id, *n9.relay_far_id);
                } else if (datapath != nullptr) {
                    datapath->set_anchor(allocated_teid, *anchor, n9_teid);
                }
                spdlog::info(
                    "upf: {} for TEID {:#x}: anchor UPF {}.{}.{}.{} TEID {:#x}, from it on "
                    "TEID {:#x}",
                    n9.relay_far_id.has_value() ? "passing on" : "uplink classifier",
                    allocated_teid,
                    anchor->ipv4[0],
                    anchor->ipv4[1],
                    anchor->ipv4[2],
                    anchor->ipv4[3],
                    anchor->teid,
                    n9_teid);
            }
            const auto session_pdr = upf::sdf::parse_create_pdr(create_pdr_ie->value);
            if (datapath != nullptr && session_pdr.has_value() && session_pdr->ue_ip.has_value()) {
                datapath->sdf_classifier().set_ue(allocated_teid,
                                                  upf::sdf::addresses_of(*session_pdr->ue_ip));
            }
            for (const auto& [endpoint_id, pdr_ids] : expanded->pdrs) {
                if (datapath != nullptr && pdr_ids.contains(*pdr_id)) {
                    datapath->sdf_classifier().set_endpoint(allocated_teid, endpoint_id);
                }
            }
            // ADR-0881: the UE's Router Solicitations and the like go to the SMF.
            if (const auto smf = upf::n9::smf_tunnel_from(request_ies);
                smf.has_value() && datapath != nullptr) {
                datapath->set_smf_tunnel(allocated_teid, *smf);
            }
            // ADR-0929: the session of a member of a 5G VN group.
            if (const auto uplink = upf::vn::member_uplink_from(request_ies);
                uplink.has_value() && datapath != nullptr) {
                datapath->vn_groups().set_member_uplink(allocated_teid, *uplink);
            }
            // ADR-0745: the SDF PDRs ride on this session's F-TEID (same CHOOSE ID).
            if (!sdf_plan.pdrs.empty()) {
                install_sdf_pdrs(
                    *ies, sdf_plan, session_pdr, allocated_teid, node_ipv4, &ies_out, datapath);
            }
            // ADR-0071: unconditional -- see this field's own header comment on the real bug this
            // fixes (SEID resolution must work for every session with an allocated F-TEID).
            result.allocated_teid = allocated_teid;
            if (urr_id.has_value() && urr_volume_threshold.has_value() &&
                urr_volume_quota.has_value()) {
                result.urr_id = urr_id;
            }
        }
    }

    result.ies = upf::endpoint::with_created_endpoints(ies_out, expanded->pdrs);
    result.response_header_seid = cp_f_seid->seid;
    result.cp_address =
        std::to_string(cp_f_seid->ipv4[0]) + "." + std::to_string(cp_f_seid->ipv4[1]) + "." +
        std::to_string(cp_f_seid->ipv4[2]) + "." + std::to_string(cp_f_seid->ipv4[3]);
    return result;
}

// The content of the Usage Report of a URR that goes away: URR ID, UR-SEQN, Usage Report Trigger
// TERMR and Volume Measurement, the same in Tables 7.5.5.2-1 and 7.5.7.2-1.
std::vector<std::uint8_t>
final_usage_report(std::uint32_t urr_id, std::uint32_t seqn, const upf::usage::Volumes& v) {
    std::vector<std::uint8_t> out;
    const auto put = [&out](pfcp_core::IeType type, const std::vector<std::uint8_t>& value) {
        pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
    };
    put(pfcp_core::IeType::UrrId, pfcp_core::encode_urr_id(urr_id));
    put(pfcp_core::IeType::UrSeqn, pfcp_core::encode_ur_seqn(seqn));
    put(pfcp_core::IeType::UsageReportTrigger, pfcp_core::encode_usage_report_trigger_termr());
    put(pfcp_core::IeType::VolumeMeasurement,
        pfcp_core::encode_volume_measurement(v.total, v.uplink, v.downlink));
    return out;
}

struct SessionModificationResult {
    std::vector<std::uint8_t> ies;
    std::uint64_t response_header_seid = 0;
};

// Real Sx Session Modification (TS 29.244 §7.5.4/§7.5.5, ADR-0050 Stage 5) -- this build's only
// supported modification is a real Update URR (grouped IE type=13, TS 29.244 Table 7.5.4.4-1)
// pushing a re-authorized Volume Threshold/Volume Quota for an already-created URR. `request_seid`
// is the incoming header's own SEID -- this UPF's own F-SEID for the session (the value the CP
// addressed the request TO, per the addressing rule SessionEstablishmentResult's own comment
// documents), not what the response should echo back.
std::optional<SessionModificationResult>
build_session_modification_response_ies(const std::vector<std::uint8_t>& request_ies,
                                        std::uint64_t request_seid,
                                        SeidToTeidStore& seid_to_teid_store,
                                        TeidSessionStore& teid_session_store,
                                        std::array<std::uint8_t, 4> node_ipv4,
                                        std::uint32_t& next_teid,
                                        upf::Datapath* datapath,
                                        upf::usage_exposure::SessionByUeIp& sessions_by_ue_ip) {
    SessionModificationResult result;
    // Real spec addressing rule: the response echoes the CP's own SEID for this session -- only
    // known via the session's already-stored UrrSessionInfo below. Falls back to request_seid
    // (technically the wrong direction, same disclosed simplification ADR-0050 Stage 0 already
    // carries for Session Report Response) only if that lookup fails.
    result.response_header_seid = request_seid;

    const auto teid = seid_to_teid_store.get(request_seid);
    if (!teid.has_value()) {
        spdlog::warn("upf: Session Modification Request references unknown SEID {:#x}",
                     request_seid);
        pfcp_core::encode_ie(result.ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                             pfcp_core::encode_cause(pfcp_core::Cause::RequestRejected));
        return result;
    }
    if (const auto peer = teid_session_store.peer(*teid); peer.has_value()) {
        result.response_header_seid = peer->second; // ADR-0863: also without a URR
    }

    const auto ies = pfcp_core::decode_ies(request_ies);

    // ADR-0071, gap-closure Tier 1d: real Session Modification can carry any combination of
    // Update URR / Update QER / Remove QER / Update BAR / Remove BAR as top-level sibling IEs (TS
    // 29.244 Table 7.5.4.1-1 -- all Conditional/Optional, none Mandatory). This project's earlier
    // Stage 5 build only ever handled Update URR and returned as soon as that one IE was checked;
    // extended here (rather than kept as separate early-returns) so a single real request touching
    // more than one of these actually gets all of them applied, not just the first. `failed` tracks
    // whether ANY requested modification could not be applied -- the whole response is Rejected if
    // so (this build has no per-IE Failed Rule ID reporting, a real, disclosed simplification: TS
    // 29.244 does support partial success via Failed Rule ID, not implemented here).
    bool failed = false;
    std::vector<std::vector<std::uint8_t>> removed_usage; // Usage Reports of removed URRs
    bool session_qer_removal = false;

    // ADR-0863: Update FAR (Table 7.5.4.3-1), the Apply Action of the downlink FAR: buffer for an
    // idle UE and tell the SMF, discard, or forward again. ADR-0882: and the Outer Header Creation
    // in Update Forwarding Parameters (Table 7.5.4.3-2), the UE's gNB after a handover, with the
    // flag SNDEM for an End Marker on the old tunnel. Its other IEs are refused, not half applied.
    for (const auto* update_far :
         ies.has_value()
             ? find_all_ies(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::UpdateFar))
             : std::vector<const pfcp_core::Ie*>{}) {
        const auto far_id = grouped_rule_id(*update_far, pfcp_core::IeType::FarId);
        const auto far_ies = pfcp_core::decode_ies(update_far->value);
        const auto* action_ie =
            far_ies.has_value()
                ? pfcp_core::find_ie(*far_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::ApplyAction))
                : nullptr;
        const auto action =
            action_ie != nullptr ? pfcp_core::decode_apply_action(action_ie->value) : std::nullopt;
        const auto* parameters_ie =
            far_ies.has_value()
                ? pfcp_core::find_ie(
                      *far_ies,
                      static_cast<std::uint16_t>(pfcp_core::IeType::UpdateForwardingParameters))
                : nullptr;
        const auto new_tunnel = parameters_ie != nullptr
                                    ? upf::n9::new_tunnel_from(parameters_ie->value)
                                    : std::nullopt;
        if (!far_id.has_value() || (action_ie == nullptr && parameters_ie == nullptr) ||
            (action_ie != nullptr && !action.has_value()) ||
            (parameters_ie != nullptr && !new_tunnel.has_value())) {
            spdlog::warn("upf: Update FAR for TEID {:#x} is malformed or changes more than the "
                         "Apply Action and the tunnel, refused",
                         *teid);
            failed = true;
            continue;
        }
        if (datapath == nullptr) {
            spdlog::warn("upf: Update FAR {} for TEID {:#x} acknowledged, but NO datapath exists: "
                         "nothing is buffered",
                         *far_id,
                         *teid);
            continue;
        }
        if (new_tunnel.has_value() && new_tunnel->to_anchor) { // ADR-0922, the uplink FAR
            // Its Apply Action can only be to forward: the session has no other use for the FAR.
            if (new_tunnel->send_end_marker || new_tunnel->teid == 0 ||
                (action.has_value() && !action->forw) ||
                !datapath->move_anchor(*teid, {new_tunnel->teid, new_tunnel->ipv4, *far_id})) {
                spdlog::warn("upf: Update FAR {} for TEID {:#x}: not a way to an anchor UPF, or "
                             "more than a new tunnel",
                             *far_id,
                             *teid);
                failed = true;
                continue;
            }
            spdlog::info("upf: uplink FAR {} for TEID {:#x}: now to TEID {:#x} at {}.{}.{}.{}",
                         *far_id,
                         *teid,
                         new_tunnel->teid,
                         new_tunnel->ipv4[0],
                         new_tunnel->ipv4[1],
                         new_tunnel->ipv4[2],
                         new_tunnel->ipv4[3]);
            continue;
        }
        if (new_tunnel.has_value()) { // first, so that what was buffered goes to the new gNB
            if (!datapath->retarget_downlink(*teid,
                                             *far_id,
                                             new_tunnel->teid,
                                             new_tunnel->ipv4,
                                             new_tunnel->send_end_marker)) {
                spdlog::warn(
                    "upf: Update FAR {} for TEID {:#x}: no such downlink FAR", *far_id, *teid);
                failed = true;
                continue;
            }
            spdlog::info("upf: downlink FAR {} for TEID {:#x}: now to TEID {:#x} at {}.{}.{}.{}{}",
                         *far_id,
                         *teid,
                         new_tunnel->teid,
                         new_tunnel->ipv4[0],
                         new_tunnel->ipv4[1],
                         new_tunnel->ipv4[2],
                         new_tunnel->ipv4[3],
                         new_tunnel->send_end_marker ? ", End Marker on the old tunnel" : "");
        }
        if (!action.has_value()) {
            continue;
        }
        const auto wanted = action->buff   ? upf::downlink::Action::Buffer
                            : action->forw ? upf::downlink::Action::Forward
                                           : upf::downlink::Action::Drop;
        if (!datapath->set_downlink_action(*teid, *far_id, wanted, action->nocp)) {
            spdlog::warn("upf: Update FAR {} for TEID {:#x}: the session has no such downlink FAR",
                         *far_id,
                         *teid);
            failed = true;
            continue;
        }
        spdlog::info("upf: downlink FAR {} for TEID {:#x}: {}",
                     *far_id,
                     *teid,
                     action->buff   ? "buffering"
                     : action->forw ? "forwarding"
                                    : "discarding");
    }

    // Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #101, ADR-0092): real Create PDR/Create
    // FAR within a Session Modification Request (TS 29.244 Table 7.5.4.1-1 -- both real,
    // Conditional, legal here just as in Session Establishment, not just at session creation).
    // SMF's own PATH_SWITCH_REQ handling uses this to provision this project's first-ever real
    // downlink PDR/FAR (with a real Outer Header Creation pointing GTP-U at the new gNB). Real,
    // disclosed scope, same class as Update BAR/Remove BAR's own established "PFCP-level only"
    // disclosure a few lines below: this project's real eBPF/XDP datapath (see
    // datapath->register_teid's own real, disclosed uplink-decapsulation-only scope, Phase 3) has
    // no real GTP-U encapsulation path at all -- a downlink FAR's own Outer Header Creation is
    // decoded and logged for real (not silently ignored, unlike before this ADR), acknowledged at
    // the real PFCP control-plane level, but does NOT yet cause real outgoing packets to actually
    // be encapsulated toward the gNB. Before this ADR, a Create PDR/Create FAR arriving here was
    // silently ignored while the response still unconditionally claimed Cause=RequestAccepted -- a
    // real, now-fixed false-positive-success bug, not merely an added feature.
    // ADR-0745: SDF PDRs (Create PDRs with SDF Filters) are installed on their own below; this
    // block handles the session's own downlink PDR, as before.
    const SdfPlan mod_sdf_plan = ies.has_value() ? sdf_plan_of(*ies) : SdfPlan{};
    const auto* mod_create_pdr_ie =
        ies.has_value() ? session_create_pdr(*ies, mod_sdf_plan) : nullptr;
    if (mod_create_pdr_ie != nullptr && mod_sdf_plan.pdr_ies.contains(mod_create_pdr_ie)) {
        mod_create_pdr_ie = nullptr; // only SDF PDRs in this request
    }
    // ADR-0881: a PDR for what the SMF sends to the UE over N4-u gets an F-TEID here (TS 29.244
    // 5.3.1) and a Created PDR in the response (Table 7.5.5.1-1).
    std::vector<std::vector<std::uint8_t>> created_pdrs;
    if (const auto pdr = mod_create_pdr_ie != nullptr
                             ? upf::sdf::parse_create_pdr(mod_create_pdr_ie->value)
                             : std::nullopt;
        pdr.has_value() && pdr->source_interface == pfcp_core::InterfaceValue::CpFunction) {
        mod_create_pdr_ie = nullptr;
    }
    for (const auto* ie : ies.has_value() ? upf::sdf::find_all(*ies, pfcp_core::IeType::CreatePdr)
                                          : std::vector<const pfcp_core::Ie*>{}) {
        const auto pdr = upf::sdf::parse_create_pdr(ie->value);
        if (!pdr.has_value() || !pdr->f_teid_choose ||
            pdr->source_interface != pfcp_core::InterfaceValue::CpFunction) {
            continue;
        }
        const std::uint32_t n4u_teid = next_teid++;
        auto& created = created_pdrs.emplace_back();
        pfcp_core::encode_ie(created,
                             static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                             pfcp_core::encode_pdr_id(pdr->pdr_id));
        pfcp_core::encode_ie(created,
                             static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                             pfcp_core::encode_f_teid_allocated_ipv4(n4u_teid, node_ipv4));
        if (datapath != nullptr) {
            datapath->add_n4u_tunnel(*teid, n4u_teid);
        }
        spdlog::info("upf: PDR {} of TEID {:#x}: packets of the SMF arrive on TEID {:#x}",
                     pdr->pdr_id,
                     *teid,
                     n4u_teid);
    }
    const auto* mod_create_far_ie =
        ies.has_value()
            ? pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreateFar))
            : nullptr;
    // ADR-0882: a tunnel for what the source gNB of a handover sends back for the target gNB. The
    // SMF asks for it in a request without other Create PDRs.
    const auto forwarding_requests = upf::n9::forwarding_requests_from(request_ies);
    for (const auto& request : forwarding_requests) {
        const std::uint32_t forwarding_teid = next_teid++;
        auto& created = created_pdrs.emplace_back();
        pfcp_core::encode_ie(created,
                             static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                             pfcp_core::encode_pdr_id(request.pdr_id));
        pfcp_core::encode_ie(created,
                             static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                             pfcp_core::encode_f_teid_allocated_ipv4(forwarding_teid, node_ipv4));
        if (datapath != nullptr) {
            datapath->forwarding().add(*teid, request.pdr_id, forwarding_teid, request.target);
        }
        spdlog::info("upf: PDR {} of TEID {:#x}: forwarding from TEID {:#x} to TEID {:#x} at "
                     "{}.{}.{}.{}",
                     request.pdr_id,
                     *teid,
                     forwarding_teid,
                     request.target.teid,
                     request.target.ipv4[0],
                     request.target.ipv4[1],
                     request.target.ipv4[2],
                     request.target.ipv4[3]);
    }
    if (!forwarding_requests.empty()) {
        mod_create_pdr_ie = nullptr;
        mod_create_far_ie = nullptr;
    }
    if (mod_create_pdr_ie != nullptr || mod_create_far_ie != nullptr) {
        std::optional<std::uint32_t> new_pdr_id;
        std::optional<std::uint32_t> new_far_id_from_pdr;
        std::optional<pfcp_core::UeIpAddress> new_ue_ip; // ADR-0645: the PDI's UE IP Address
        if (mod_create_pdr_ie != nullptr) {
            const auto new_pdr_ies = pfcp_core::decode_ies(mod_create_pdr_ie->value);
            if (const auto* pdi_ie =
                    new_pdr_ies.has_value()
                        ? pfcp_core::find_ie(*new_pdr_ies,
                                             static_cast<std::uint16_t>(pfcp_core::IeType::Pdi))
                        : nullptr;
                pdi_ie != nullptr) {
                const auto pdi_ies = pfcp_core::decode_ies(pdi_ie->value);
                const auto* ue_ip_ie =
                    pdi_ies.has_value()
                        ? pfcp_core::find_ie(
                              *pdi_ies, static_cast<std::uint16_t>(pfcp_core::IeType::UeIpAddress))
                        : nullptr;
                if (ue_ip_ie != nullptr) {
                    new_ue_ip = pfcp_core::decode_ue_ip_address(ue_ip_ie->value);
                }
            }
            const auto* pdr_id_ie =
                new_pdr_ies.has_value()
                    ? pfcp_core::find_ie(*new_pdr_ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::PdrId))
                    : nullptr;
            const auto* far_id_ie =
                new_pdr_ies.has_value()
                    ? pfcp_core::find_ie(*new_pdr_ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::FarId))
                    : nullptr;
            new_pdr_id =
                pdr_id_ie != nullptr ? pfcp_core::decode_pdr_id(pdr_id_ie->value) : std::nullopt;
            new_far_id_from_pdr =
                far_id_ie != nullptr ? pfcp_core::decode_far_id(far_id_ie->value) : std::nullopt;
        }
        std::optional<pfcp_core::OuterHeaderCreationGtpuIpv4> new_ohc;
        std::optional<std::uint32_t> new_far_id;
        if (mod_create_far_ie != nullptr) {
            const auto new_far_ies = pfcp_core::decode_ies(mod_create_far_ie->value);
            const auto* far_id_ie =
                new_far_ies.has_value()
                    ? pfcp_core::find_ie(*new_far_ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::FarId))
                    : nullptr;
            new_far_id =
                far_id_ie != nullptr ? pfcp_core::decode_far_id(far_id_ie->value) : std::nullopt;
            const auto* fwd_params_ie =
                new_far_ies.has_value()
                    ? pfcp_core::find_ie(
                          *new_far_ies,
                          static_cast<std::uint16_t>(pfcp_core::IeType::ForwardingParameters))
                    : nullptr;
            if (fwd_params_ie != nullptr) {
                const auto fwd_params_ies = pfcp_core::decode_ies(fwd_params_ie->value);
                const auto* ohc_ie =
                    fwd_params_ies.has_value()
                        ? pfcp_core::find_ie(
                              *fwd_params_ies,
                              static_cast<std::uint16_t>(pfcp_core::IeType::OuterHeaderCreation))
                        : nullptr;
                if (ohc_ie != nullptr) {
                    new_ohc = pfcp_core::decode_outer_header_creation_gtpu_ipv4(ohc_ie->value);
                }
            }
        }
        const bool create_pdr_valid = new_pdr_id.has_value() && new_far_id_from_pdr.has_value() &&
                                      new_far_id.has_value() && new_ohc.has_value();
        if (!create_pdr_valid) {
            spdlog::warn("upf: Session Modification Request's Create PDR/Create FAR for TEID "
                         "{:#x} is malformed or missing Outer Header Creation, ignoring",
                         *teid);
            failed = true;
        } else {
            // The gNB's downlink tunnel as received, logged whatever the datapath can do with it.
            spdlog::info("upf: Create PDR {} / Create FAR {} for TEID {:#x}: downlink Outer Header "
                         "Creation GTP-U/UDP/IPv4, peer TEID={:#x}, peer IPv4={}.{}.{}.{}",
                         *new_pdr_id,
                         *new_far_id,
                         *teid,
                         new_ohc->teid,
                         new_ohc->ipv4[0],
                         new_ohc->ipv4[1],
                         new_ohc->ipv4[2],
                         new_ohc->ipv4[3]);
            const auto new_ue = new_ue_ip.has_value() && new_ue_ip->destination
                                    ? upf::sdf::addresses_of(*new_ue_ip)
                                    : pfcp_core::UeAddresses{};
            if (new_ue.empty()) {
                // ADR-0645: the userspace downlink matches on the PDR's destination UE IP
                // (TS 29.244 8.2.62, S/D = 1). Without one the rule is acknowledged, as before
                // ADR-0645, but no packet can be matched to it.
                spdlog::warn("upf: Create PDR {} / Create FAR {} for TEID {:#x}: the PDI has no "
                             "destination UE IP Address, so no downlink packet is matched to it",
                             *new_pdr_id,
                             *new_far_id,
                             *teid);
            } else if (sessions_by_ue_ip.put(new_ue, *teid); datapath == nullptr) {
                // ADR-0661: the UE IP names the session for Nupf_EventExposure, with or without a
                // datapath.
                spdlog::warn(
                    "upf: accepted downlink Create PDR {} / Create FAR {} for TEID {:#x} but "
                    "NO datapath exists -- control plane only, no downlink packet is sent",
                    *new_pdr_id,
                    *new_far_id,
                    *teid);
            } else {
                datapath->set_downlink_target(*teid,
                                              new_ue,
                                              new_ohc->teid,
                                              new_ohc->ipv4,
                                              static_cast<std::uint16_t>(*new_pdr_id),
                                              *new_far_id);
                if (const auto member = upf::vn::member_downlink_from(request_ies);
                    member.has_value()) { // ADR-0929
                    datapath->vn_groups().set_member_downlink(*teid, *member);
                    spdlog::info("upf: TEID {:#x} is in 5G VN group '{}'{}",
                                 *teid,
                                 member->instance,
                                 member->from_n6 ? "" : ", and closed to N6");
                }
                spdlog::info("upf: downlink Create PDR {} / Create FAR {} for TEID {:#x}: UE "
                             "{} -> GTP-U TEID {:#x} at {}.{}.{}.{}",
                             *new_pdr_id,
                             *new_far_id,
                             *teid,
                             pfcp_core::to_string(new_ue),
                             new_ohc->teid,
                             new_ohc->ipv4[0],
                             new_ohc->ipv4[1],
                             new_ohc->ipv4[2],
                             new_ohc->ipv4[3]);
            }
        }
    }

    // ADR-0837: a call is over -- the PDR, QER and URR of its service data flow go (TS 29.244
    // V19.6.0 7.5.4.6, 7.5.4.8, 7.5.4.9), before this request's own Create PDRs, which may use the
    // same IDs again. Each removed URR's final usage goes into the response (7.5.5.2, trigger
    // TERMR). Rules of the session itself are not removed here, only its QER further below.
    if (ies.has_value() && datapath != nullptr) {
        auto rules = *ies;
        std::erase_if(rules, [&](const pfcp_core::Ie& ie) { // ADR-0882
            if (ie.type != static_cast<std::uint16_t>(pfcp_core::IeType::RemovePdr)) {
                return false;
            }
            const auto id = grouped_rule_id(ie, pfcp_core::IeType::PdrId);
            return id.has_value() &&
                   datapath->forwarding().remove(*teid, static_cast<std::uint16_t>(*id));
        });
        const auto removed = upf::sdf::remove_flow_rules(rules, *teid, datapath->sdf_classifier());
        for (const auto& error : removed.errors) {
            spdlog::warn("upf: TEID {:#x}: {}", *teid, error);
            failed = true;
        }
        if (removed.packet_still_under_way) {
            spdlog::warn("upf: TEID {:#x}: the final Usage Report may lack a packet", *teid);
        }
        for (const auto& [urr_id, usage] : removed.usage) {
            const auto report_info = teid_session_store.get_and_advance_seqn(*teid);
            auto report = final_usage_report(
                urr_id, report_info.has_value() ? report_info->second : 0, usage);
            // ADR-0806: a voice flow that goes reports its seconds too (Table 7.5.5.2-1), else
            // the last part of each call is never charged.
            for (const auto& [duration_urr_id, seconds] : removed.durations) {
                if (duration_urr_id == urr_id) {
                    pfcp_core::encode_ie(
                        report,
                        static_cast<std::uint16_t>(pfcp_core::IeType::DurationMeasurement),
                        pfcp_core::encode_seconds(seconds));
                }
            }
            removed_usage.push_back(std::move(report));
            spdlog::info("upf: removed URR {} of TEID {:#x}, final usage {} octets",
                         urr_id,
                         *teid,
                         usage.total);
        }
        session_qer_removal = removed.other_qer;
    }

    // ADR-0745: SDF PDRs in a modification -- the downlink voice PDRs the SMF adds with the
    // downlink FAR. An uplink SDF PDR here would need its own F-TEID (a CHOOSE ID only spans one
    // request), which this datapath does not support: the request is then rejected, not
    // acknowledged with the PDR missing.
    if (!mod_sdf_plan.pdrs.empty()) {
        if (install_sdf_pdrs(
                *ies, mod_sdf_plan, std::nullopt, *teid, std::nullopt, nullptr, datapath) > 0) {
            failed = true;
        }
    }

    // ADR-0745: an Update URR whose URR ID is an SDF URR re-arms that URR; the first other one
    // is the session URR's, handled as before.
    const pfcp_core::Ie* update_urr_ie = nullptr;
    if (ies.has_value()) {
        for (const auto* ie : upf::sdf::find_all(*ies, pfcp_core::IeType::UpdateUrr)) {
            const auto id = grouped_rule_id(*ie, pfcp_core::IeType::UrrId);
            if (datapath != nullptr && id.has_value() &&
                datapath->sdf_classifier().has_urr(*teid, *id)) {
                const auto limits = upf::sdf::parse_urr_limits(ie->value);
                if (!limits.has_value() || !datapath->sdf_classifier().update_urr(*teid, *limits)) {
                    spdlog::warn("upf: failed to apply Update URR {} for TEID {:#x}", *id, *teid);
                    failed = true;
                } else {
                    spdlog::info("upf: applied Update URR {} for TEID {:#x}: threshold={} quota={} "
                                 "octets",
                                 *id,
                                 *teid,
                                 limits->volume_threshold,
                                 limits->volume_quota);
                }
            } else if (update_urr_ie == nullptr) {
                update_urr_ie = ie;
            }
        }
    }
    if (update_urr_ie != nullptr) {
        const auto update_urr_ies = pfcp_core::decode_ies(update_urr_ie->value);
        const auto* threshold_ie =
            update_urr_ies.has_value()
                ? pfcp_core::find_ie(*update_urr_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::VolumeThreshold))
                : nullptr;
        const auto* quota_ie =
            update_urr_ies.has_value()
                ? pfcp_core::find_ie(*update_urr_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::VolumeQuota))
                : nullptr;
        const auto new_threshold = threshold_ie != nullptr
                                       ? pfcp_core::decode_volume_total(threshold_ie->value)
                                       : std::nullopt;
        const auto new_quota =
            quota_ie != nullptr
                ? pfcp_core::decode_volume_total(quota_ie->value).transform(upf::sdf::quota_octets)
                : std::nullopt;
        // ADR-0806: the time part, as present in the IE ("only if ... needs to be modified").
        const auto time = upf::sdf::parse_urr_limits(update_urr_ie->value);
        const bool has_time =
            time.has_value() &&
            (time->time_threshold_s.has_value() || time->time_quota_s.has_value() ||
             time->inactivity_detection_s.has_value() || time->measure_duration.value_or(false));
        const bool has_volume = threshold_ie != nullptr || quota_ie != nullptr;
        bool applied = has_volume || has_time;
        if (has_volume) {
            if (!new_threshold.has_value() || !new_quota.has_value() || datapath == nullptr ||
                !datapath->update_urr_thresholds(*teid, *new_threshold, *new_quota)) {
                applied = false;
            } else {
                spdlog::info("upf: applied Update URR for TEID {:#x}: threshold={} quota={} "
                             "octets",
                             *teid,
                             *new_threshold,
                             *new_quota);
            }
        }
        if (applied && has_time) {
            if (datapath == nullptr) {
                applied = false;
            } else if (time->measure_duration.value_or(false) &&
                       !datapath->final_duration_s(*teid).has_value()) {
                // Duration measurement turned on by this Update URR.
                applied = datapath->set_urr_time(
                    *teid,
                    upf::usage::TimeLimits{true,
                                           time->time_threshold_s.value_or(0),
                                           time->time_quota_s.value_or(0),
                                           time->inactivity_detection_s.value_or(0)});
            } else {
                applied = datapath->update_urr_time(*teid,
                                                    time->time_threshold_s,
                                                    time->time_quota_s,
                                                    time->inactivity_detection_s);
            }
            if (applied) {
                spdlog::info("upf: applied Update URR for TEID {:#x}: time threshold={} s, time "
                             "quota={} s",
                             *teid,
                             time->time_threshold_s.value_or(0),
                             time->time_quota_s.value_or(0));
            }
        }
        if (!applied) {
            spdlog::warn("upf: failed to apply Update URR for TEID {:#x}", *teid);
            failed = true;
        }
    }

    // ADR-0071: real Update QER (TS 29.244 Table 7.5.4.5-1) -- QER ID is Mandatory but, matching
    // this build's own "one QER per TEID" scope already established at Session Establishment, the
    // actual value on the wire is not cross-checked against a stored QER ID; only its presence is
    // required, same disclosed narrowing as URR ID's own handling throughout this file. Gate
    // Status/Maximum Bitrate are real Conditional -- passed through as std::optional so
    // Datapath::update_qer can do a real read-modify-write (see its own header comment for why a
    // naive full-overwrite would be a correctness bug here).
    // ADR-0745: an Update QER whose QER ID is an SDF PDR's QER updates that QER (its gates, TS
    // 29.244 8.2.7); the first other one is the session QER's, handled as before.
    const pfcp_core::Ie* update_qer_ie = nullptr;
    if (ies.has_value()) {
        for (const auto* ie : upf::sdf::find_all(*ies, pfcp_core::IeType::UpdateQer)) {
            const auto id = grouped_rule_id(*ie, pfcp_core::IeType::QerId);
            if (datapath != nullptr && id.has_value() &&
                datapath->sdf_classifier().has_qer(*teid, *id)) {
                const auto qer = upf::sdf::parse_qer(ie->value);
                if (!qer.has_value() || !datapath->sdf_classifier().update_qer(*teid, *qer)) {
                    spdlog::warn("upf: failed to apply Update QER {} for TEID {:#x}", *id, *teid);
                    failed = true;
                } else {
                    spdlog::info("upf: applied Update QER {} for TEID {:#x}{}{}",
                                 *id,
                                 *teid,
                                 qer->gate.has_value()
                                     ? std::string(": ul_gate=") +
                                           (qer->gate->ul_closed ? "CLOSED" : "OPEN") +
                                           " dl_gate=" + (qer->gate->dl_closed ? "CLOSED" : "OPEN")
                                     : std::string(),
                                 qer->mbr.has_value()
                                     ? " mbr_ul_kbps=" + std::to_string(qer->mbr->ul_kbps) +
                                           " mbr_dl_kbps=" + std::to_string(qer->mbr->dl_kbps)
                                     : std::string());
                }
            } else if (update_qer_ie == nullptr) {
                update_qer_ie = ie;
            }
        }
    }
    if (update_qer_ie != nullptr) {
        const auto update_qer_ies = pfcp_core::decode_ies(update_qer_ie->value);
        const auto* qer_id_ie =
            update_qer_ies.has_value()
                ? pfcp_core::find_ie(*update_qer_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::QerId))
                : nullptr;
        const auto* gate_status_ie =
            update_qer_ies.has_value()
                ? pfcp_core::find_ie(*update_qer_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::GateStatus))
                : nullptr;
        const auto* mbr_ie =
            update_qer_ies.has_value()
                ? pfcp_core::find_ie(*update_qer_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::Mbr))
                : nullptr;
        std::optional<bool> new_ul_gate_closed;
        std::optional<bool> new_dl_gate_closed;
        if (gate_status_ie != nullptr) {
            if (const auto gate = pfcp_core::decode_gate_status(gate_status_ie->value);
                gate.has_value()) {
                new_ul_gate_closed = gate->ul_closed;
                new_dl_gate_closed = gate->dl_closed;
            }
        }
        std::optional<std::uint32_t> new_mbr_ul_kbps;
        std::optional<std::uint64_t> new_mbr_dl_kbps; // ADR-0846
        if (mbr_ie != nullptr) {
            if (const auto mbr = pfcp_core::decode_mbr(mbr_ie->value); mbr.has_value()) {
                new_mbr_ul_kbps = static_cast<std::uint32_t>(
                    std::min<std::uint64_t>(mbr->ul_kbps, 0xFFFFFFFFULL));
                new_mbr_dl_kbps = mbr->dl_kbps;
            }
        }
        if (qer_id_ie == nullptr) {
            spdlog::warn("upf: Update QER for TEID {:#x} has no QER ID -- rejected", *teid);
            failed = true;
        } else if (datapath == nullptr) {
            // ADR-0328: no eBPF/XDP datapath on this host (the startup warning above says so).
            // Establishment already treats that as a degrade to control-plane-only operation --
            // it installs the session and skips register_qer without failing -- so rejecting a
            // MODIFICATION for the same environmental reason was incoherent: UPF would accept a
            // session it then refused to modify. The request is well-formed and the control plane
            // accepts it; what is missing is a datapath to apply it to, which is not a property of
            // the request.
            //
            // Logged at warning, not info, because the CP peer will read this acceptance as "the
            // rate changed" and on this host it did not.
            spdlog::warn("upf: accepted Update QER for TEID {:#x} but NO datapath exists to "
                         "enforce it -- control plane only, traffic is NOT rate-limited",
                         *teid);
        } else if (!datapath->update_qer(*teid,
                                         new_ul_gate_closed,
                                         new_dl_gate_closed,
                                         new_mbr_ul_kbps,
                                         new_mbr_dl_kbps)) {
            spdlog::warn("upf: failed to apply Update QER for TEID {:#x} -- no QER registered for "
                         "it, or the BPF map update failed",
                         *teid);
            failed = true;
        } else {
            spdlog::info("upf: applied Update QER for TEID {:#x}", *teid);
        }
    }

    // ADR-0328: real Create QER in a Session MODIFICATION (TS 29.244 Table 7.5.4.2-1 lists Create
    // QER there, not only in Establishment).
    //
    // This was missing, and the way it was missing is the point: an unhandled Create QER fell
    // through every branch above without setting `failed`, so UPF answered RequestAccepted and the
    // CP saw a successful modification while nothing had been registered on the datapath. SMF's
    // ADR-0328 enforcement path needs exactly this message -- it sends Create QER when a session
    // was established without one (PCF's original decision carried no parsable AMBR) -- so without
    // this branch SMF would have counted a subscriber as throttled who was still running at full
    // rate. An accepted request that does nothing is worse than a rejected one.
    // ADR-0745: a Create QER of this request's SDF PDRs was installed with them above.
    const auto* create_qer_ie = ies.has_value() ? session_rule_ie(*ies,
                                                                  pfcp_core::IeType::CreateQer,
                                                                  pfcp_core::IeType::QerId,
                                                                  mod_sdf_plan.qer_ids)
                                                : nullptr;
    if (create_qer_ie != nullptr) {
        const auto create_qer_ies = pfcp_core::decode_ies(create_qer_ie->value);
        const auto* qer_id_ie =
            create_qer_ies.has_value()
                ? pfcp_core::find_ie(*create_qer_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::QerId))
                : nullptr;
        const auto* gate_status_ie =
            create_qer_ies.has_value()
                ? pfcp_core::find_ie(*create_qer_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::GateStatus))
                : nullptr;
        const auto* mbr_ie =
            create_qer_ies.has_value()
                ? pfcp_core::find_ie(*create_qer_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::Mbr))
                : nullptr;
        // Gate Status is Mandatory in a Create QER, same as the Establishment path requires.
        const auto gate = gate_status_ie != nullptr
                              ? pfcp_core::decode_gate_status(gate_status_ie->value)
                              : std::nullopt;
        std::uint32_t new_mbr_ul_kbps = 0;
        std::uint64_t new_mbr_dl_kbps = 0; // ADR-0846
        if (mbr_ie != nullptr) {
            if (const auto mbr = pfcp_core::decode_mbr(mbr_ie->value); mbr.has_value()) {
                new_mbr_ul_kbps = static_cast<std::uint32_t>(
                    std::min<std::uint64_t>(mbr->ul_kbps, 0xFFFFFFFFULL));
                new_mbr_dl_kbps = mbr->dl_kbps;
            }
        }
        if (qer_id_ie == nullptr || !gate.has_value()) {
            spdlog::warn("upf: Create QER for TEID {:#x} is missing its Mandatory QER ID or Gate "
                         "Status -- rejected",
                         *teid);
            failed = true;
        } else if (datapath == nullptr) {
            // Same reasoning as Update QER above: well-formed request, no datapath to apply it to.
            spdlog::warn("upf: accepted Create QER for TEID {:#x} but NO datapath exists to "
                         "enforce it -- control plane only, traffic is NOT rate-limited",
                         *teid);
        } else {
            if (const auto* qfi_ie = pfcp_core::find_ie(
                    *create_qer_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Qfi));
                qfi_ie != nullptr) {
                if (const auto qfi = pfcp_core::decode_qfi(qfi_ie->value); qfi.has_value()) {
                    datapath->set_downlink_qfi(*teid, *qfi); // ADR-0645
                }
            }
            datapath->register_qer(
                *teid, gate->ul_closed, gate->dl_closed, new_mbr_ul_kbps, new_mbr_dl_kbps);
            spdlog::info("upf: applied Create QER for TEID {:#x}: ul_gate={} dl_gate={} "
                         "mbr_ul_kbps={} mbr_dl_kbps={}",
                         *teid,
                         gate->ul_closed ? "CLOSED" : "OPEN",
                         gate->dl_closed ? "CLOSED" : "OPEN",
                         new_mbr_ul_kbps,
                         new_mbr_dl_kbps);
        }
    }

    // ADR-0071: real Remove QER (TS 29.244 Table 7.5.4.9-1). Idempotent by design: if no QER is
    // currently registered (already removed, or never created), the real intent -- "no QER active
    // for this TEID" -- is already true, so this does NOT set `failed`, only logs.
    // ADR-0837: the QER of a service data flow went by its QER ID above; any other ID is the
    // session's QER, as before.
    if (session_qer_removal) {
        if (datapath->remove_qer(*teid)) {
            spdlog::info("upf: removed QER for TEID {:#x}", *teid);
        } else {
            spdlog::warn("upf: Remove QER for TEID {:#x} found no QER to remove", *teid);
        }
    }

    // ADR-0071: real Update BAR / Remove BAR (TS 29.244 Table 7.5.4.11-1/7.5.4.12-1) -- same
    // disclosed "parse/log only, no downlink datapath to apply it to" scope as Create BAR's own
    // handling in build_session_establishment_response_ies. Always a no-op success: there is no
    // stored BAR state this build could fail to find.
    const auto* update_bar_ie =
        ies.has_value()
            ? pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::UpdateBar))
            : nullptr;
    if (update_bar_ie != nullptr) {
        spdlog::info("upf: Update BAR for TEID {:#x} acknowledged (PFCP-level only, see ADR-0071)",
                     *teid);
    }
    const auto* remove_bar_ie =
        ies.has_value()
            ? pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::RemoveBar))
            : nullptr;
    if (remove_bar_ie != nullptr) {
        spdlog::info("upf: Remove BAR for TEID {:#x} acknowledged (PFCP-level only, see ADR-0071)",
                     *teid);
    }

    pfcp_core::encode_ie(result.ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(failed ? pfcp_core::Cause::RequestRejected
                                                        : pfcp_core::Cause::RequestAccepted));
    for (const auto& created : created_pdrs) {
        pfcp_core::encode_ie(
            result.ies, static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr), created);
    }
    for (const auto& report : removed_usage) {
        pfcp_core::encode_ie(
            result.ies,
            static_cast<std::uint16_t>(pfcp_core::IeType::UsageReportSessionModification),
            report);
    }
    return result;
}

struct SessionDeletionResult {
    std::vector<std::uint8_t> ies;
    std::uint64_t response_header_seid = 0;
};

// ADR-0071, gap-closure Tier 1d: real Sx Session Deletion (TS 29.244 §7.5.6/§7.5.7) -- the one
// PFCP message type this build had no handler for at all before this turn (previously fell into
// run_pfcp_lifecycle's catch-all "no handler yet, ignoring" branch, never responding).
// `request_seid` is the incoming header's own SEID, same UPF-addressed-by-CP meaning as
// build_session_modification_response_ies's own parameter of the same name.
std::optional<SessionDeletionResult>
build_session_deletion_response_ies(std::uint64_t request_seid,
                                    SeidToTeidStore& seid_to_teid_store,
                                    TeidSessionStore& teid_session_store,
                                    upf::Datapath* datapath,
                                    upf::usage_exposure::SessionByUeIp& sessions_by_ue_ip) {
    SessionDeletionResult result;
    result.response_header_seid = request_seid;

    const auto teid = seid_to_teid_store.get(request_seid);
    if (!teid.has_value()) {
        // Real spec Table 8.2.1-1 (Cause): "Session context not found... if the F-SEID included in
        // a Sx Session Modification/Deletion Request message is unknown" -- the exact real case
        // here, not the generic RequestRejected earlier PFCP work in this file used before this
        // Cause value existed.
        spdlog::warn("upf: Session Deletion Request references unknown SEID {:#x}", request_seid);
        pfcp_core::encode_ie(result.ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                             pfcp_core::encode_cause(pfcp_core::Cause::SessionContextNotFound));
        return result;
    }

    // Real spec addressing rule (same as Session Modification's own use of this pattern): the
    // response echoes the CP's own SEID for this session, known from the already-stored
    // UrrSessionInfo if this session ever provisioned a URR.
    const auto session_info = teid_session_store.get(*teid);
    if (const auto peer = teid_session_store.peer(*teid); peer.has_value()) {
        result.response_header_seid = peer->second; // ADR-0863: also without a URR
    }

    // ADR-0071: real cumulative usage, if any URR was provisioned for this session -- this also
    // tears down ALL per-TEID datapath state (teid_map/qer_map), the real, full session
    // teardown TS 29.244 §7.5.6 requires at Sx session termination. A missing/absent datapath
    // (e.g. no eBPF privileges, see datapath.hpp's own comment) just means no real total to
    // report -- PFCP-level deletion still succeeds, same "control-plane works with or without a
    // datapath" pattern this file already follows elsewhere.
    // ADR-0806: the Duration Measurements, read before the session's state goes.
    const std::optional<std::uint32_t> session_duration =
        datapath != nullptr ? datapath->final_duration_s(*teid) : std::nullopt;
    const auto sdf_durations = datapath != nullptr
                                   ? datapath->final_sdf_durations(*teid)
                                   : std::vector<std::pair<std::uint32_t, std::uint32_t>>{};
    const std::optional<upf::usage::Volumes> volumes =
        datapath != nullptr ? datapath->remove_teid(*teid) : std::nullopt;
    // ADR-0745: after remove_teid, which needs the SDF octets to correct the session URR.
    const auto sdf_volumes = datapath != nullptr
                                 ? datapath->remove_sdf(*teid)
                                 : std::vector<std::pair<std::uint32_t, upf::usage::Volumes>>{};
    sessions_by_ue_ip.remove_teid(*teid); // ADR-0661

    if (volumes.has_value() && session_info.has_value()) {
        const auto report_info = teid_session_store.get_and_advance_seqn(*teid);
        // TS 29.244 Table 7.5.7.2-1's own narrower field set (URR ID, UR-SEQN, Usage Report
        // Trigger, Volume Measurement) -- see ie.hpp's own UsageReportSessionDeletion comment for
        // why this is real IE type 79, not the 80 used in the unsolicited Session Report path
        // above.
        std::vector<std::uint8_t> usage_report;
        pfcp_core::encode_ie(usage_report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UrrId),
                             pfcp_core::encode_urr_id(session_info->urr_id));
        pfcp_core::encode_ie(
            usage_report,
            static_cast<std::uint16_t>(pfcp_core::IeType::UrSeqn),
            pfcp_core::encode_ur_seqn(report_info.has_value() ? report_info->second : 0));
        pfcp_core::encode_ie(usage_report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UsageReportTrigger),
                             pfcp_core::encode_usage_report_trigger_termr());
        // TS 29.244 5.2.2.2: all three counters, uplink and downlink (ADR-0646).
        pfcp_core::encode_ie(usage_report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::VolumeMeasurement),
                             pfcp_core::encode_volume_measurement(
                                 volumes->total, volumes->uplink, volumes->downlink));
        if (session_duration.has_value()) { // ADR-0806, Table 7.5.7.2-1
            pfcp_core::encode_ie(usage_report,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::DurationMeasurement),
                                 pfcp_core::encode_seconds(*session_duration));
        }
        pfcp_core::encode_ie(
            result.ies,
            static_cast<std::uint16_t>(pfcp_core::IeType::UsageReportSessionDeletion),
            usage_report);
        spdlog::info("upf: Session Deletion for TEID {:#x} reporting final usage: {} octets "
                     "({} uplink, {} downlink)",
                     *teid,
                     volumes->total,
                     volumes->uplink,
                     volumes->downlink);
    }
    // ADR-0745: a final Usage Report for each SDF URR too.
    if (session_info.has_value()) {
        for (const auto& [sdf_urr_id, v] : sdf_volumes) {
            const auto report_info = teid_session_store.get_and_advance_seqn(*teid);
            auto usage_report = final_usage_report(
                sdf_urr_id, report_info.has_value() ? report_info->second : 0, v);
            // ADR-0806: the SDF URR's Duration Measurement, when it measures duration.
            for (const auto& [duration_urr_id, seconds] : sdf_durations) {
                if (duration_urr_id == sdf_urr_id) {
                    pfcp_core::encode_ie(
                        usage_report,
                        static_cast<std::uint16_t>(pfcp_core::IeType::DurationMeasurement),
                        pfcp_core::encode_seconds(seconds));
                }
            }
            pfcp_core::encode_ie(
                result.ies,
                static_cast<std::uint16_t>(pfcp_core::IeType::UsageReportSessionDeletion),
                usage_report);
            spdlog::info("upf: Session Deletion for TEID {:#x} reporting SDF URR {}: {} octets",
                         *teid,
                         sdf_urr_id,
                         v.total);
        }
    }

    teid_session_store.remove(*teid);
    seid_to_teid_store.remove(request_seid);

    pfcp_core::encode_ie(result.ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                         pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    spdlog::info("upf: Sx Session deleted for TEID {:#x}", *teid);
    return result;
}

// Runs on the main thread (blocking UDP I/O, same "blocking transport gets its own thread"
// discipline ADR-0006/ADR-0030 already established). UPDATE (ADR-0357): this comment used to say
// "never returns" and "UPF has no HTTP2 server to share time with" -- both stale. ADR-0357 gave
// this loop a real stop_requested flag + shutdown UDP nudge (see this function's own body) so it
// returns cleanly on SIGTERM instead of only ending via SIGKILL; run_sbi_server (below, in main())
// is this NF's real Nupf_EventExposure/GetUEPrivateIPaddrAndIdentifiers SBI server, on its own
// thread precisely because this one blocks.
// pfcp_bind_port: every port configurable outside code (user mandate). Read in main() from
// config/upf.json (`pfcp_bind_port`, env UPF_PFCP_BIND_PORT) and passed in, rather than taken
// from pfcp_core::kPfcpPort here. 8805 stays the configured default because it is IANA-assigned
// (TS 29.244 4.2.1), but a lab running two UPFs on one host must be able to move it.
void run_pfcp_lifecycle(std::time_t start_time,
                        upf::Datapath* datapath,
                        TeidSessionStore& teid_session_store,
                        SeidToTeidStore& seid_to_teid_store,
                        upf::UpfLiPoi* li_poi,
                        upf::usage_exposure::SessionByUeIp& sessions_by_ue_ip,
                        upf::ReportSender& report_sender,
                        std::uint16_t pfcp_bind_port,
                        const std::string& pfcp_bind_address,
                        const sbi_core::Ipv4& node_ipv4,
                        std::size_t vn_max_remote_members,
                        upf::mbs::Sessions* mbs) {
    boost::asio::io_context ioc;
    // pfcp_bind_address (config/upf.json `pfcp_bind_address`, env UPF_PFCP_BIND_ADDRESS): the local
    // IPv4 PFCP listens on; 0.0.0.0 means every interface. An unparsable value is fatal at start.
    boost::system::error_code bind_ec;
    const auto pfcp_bind_ip = boost::asio::ip::make_address_v4(pfcp_bind_address, bind_ec);
    if (bind_ec) {
        spdlog::critical("upf: pfcp_bind_address '{}' is not an IPv4 address: {}",
                         pfcp_bind_address,
                         bind_ec.message());
        std::exit(1);
    }
    // ADR-0357: this is the thread main() blocks in, and it blocks in a SYNCHRONOUS receive_from
    // below, which ioc.stop() cannot interrupt -- the io_context here only constructs the socket.
    // So the shutdown callback raises a flag and sends the socket one datagram from the loopback:
    // receive_from returns, the loop sees the flag and ends, main returns, destructors run. Found
    // by watching UPF log "signal 15 received" and then sit in __skb_wait_for_more_packets until
    // SIGKILL.
    std::atomic<bool> stop_requested{false};
    sbi_core::on_shutdown_signal([&stop_requested, pfcp_bind_port, pfcp_bind_ip] {
        stop_requested.store(true);
        try {
            boost::asio::io_context nudge_ioc;
            boost::asio::ip::udp::socket nudge(nudge_ioc, boost::asio::ip::udp::v4());
            const std::uint8_t zero = 0;
            nudge.send_to(boost::asio::buffer(&zero, 1),
                          boost::asio::ip::udp::endpoint(
                              // Loopback reaches a socket bound to every interface; a socket bound
                              // to one address is only reachable at that address.
                              pfcp_bind_ip.is_unspecified()
                                  ? boost::asio::ip::make_address_v4("127.0.0.1")
                                  : pfcp_bind_ip,
                              pfcp_bind_port));
        } catch (const std::exception&) {
            // Nothing useful to do during shutdown; the flag alone ends the loop on the next
            // packet.
        }
    });
    // ADR-0654: TS 28.552 5.4.3.1.1 SM.N4SessionEstabReq, "On receipt of N4 session establishment
    // request message ... by the UPF from SMF". SM.N4SessionEstabFail (5.4.3.1.2) counts responses
    // carrying a rejection cause, and this UPF never sends one (a request it cannot decode gets no
    // response), so it is not exported.
    auto n4_estab_req_counter = sbi_core::get_meter("upf")->CreateUInt64Counter(
        "upf_sm_n4_session_estab_req_total",
        "TS 28.552 5.4.3.1.1 SM.N4SessionEstabReq -- N4 session establishment requests received");
    boost::asio::ip::udp::socket socket(
        ioc, boost::asio::ip::udp::endpoint(pfcp_bind_ip, pfcp_bind_port));
    spdlog::info("upf: listening for PFCP/N4 (UDP) on {}:{}", pfcp_bind_address, pfcp_bind_port);

    // ADR-0466: the PFCP Node ID is the address advertised to the NRF (was a hardcoded 127.0.0.1).
    const std::array<std::uint8_t, 4>& kNodeIpv4 = node_ipv4;
    std::uint64_t next_seid = 1;
    std::uint32_t next_teid = 1;
    VnGroupSessions vn_sessions; // ADR-0929
    auto& vn_table = datapath != nullptr ? datapath->vn_groups() : vn_sessions.without_datapath;
    vn_table.set_limit(vn_max_remote_members);
    std::map<std::uint64_t, VnGroupSessions::Owner> mbs_sessions; // ADR-1097, by this UPF's SEID
    PfdStore pfd_store;
    std::set<boost::asio::ip::udp::endpoint> associations; // the CP functions (ADR-0873)

    std::vector<std::uint8_t> recv_buf(2048);
    while (!stop_requested.load()) {
        boost::asio::ip::udp::endpoint sender;
        boost::system::error_code ec;
        const std::size_t n = socket.receive_from(boost::asio::buffer(recv_buf), sender, 0, ec);
        if (stop_requested.load()) {
            break; // the shutdown nudge, or a real packet that arrived at the same moment
        }
        if (ec) {
            spdlog::warn("upf: PFCP receive failed: {}", ec.message());
            continue;
        }
        const std::vector<std::uint8_t> msg(recv_buf.begin(),
                                            recv_buf.begin() + static_cast<std::ptrdiff_t>(n));

        std::size_t offset = 0;
        std::uint16_t ies_length = 0;
        const auto header = pfcp_core::decode_header(msg, offset, ies_length);
        if (!header.has_value()) {
            spdlog::warn("upf: failed to decode PFCP header from {}, ignoring",
                         sender.address().to_string());
            continue;
        }
        if (offset + ies_length > msg.size()) {
            spdlog::warn("upf: PFCP message length field overruns the datagram, ignoring");
            continue;
        }
        const std::vector<std::uint8_t> ie_bytes(
            msg.begin() + static_cast<std::ptrdiff_t>(offset),
            msg.begin() + static_cast<std::ptrdiff_t>(offset + ies_length));

        pfcp_core::Header resp_header;
        resp_header.has_seid = false;
        resp_header.sequence_number = header->sequence_number;
        std::vector<std::uint8_t> resp_ies;

        if (header->message_type == pfcp_core::MessageType::HeartbeatRequest) {
            resp_header.message_type = pfcp_core::MessageType::HeartbeatResponse;
            resp_ies = build_heartbeat_response_ies(start_time);
            spdlog::debug("upf: replying to Heartbeat Request from {}",
                          sender.address().to_string());
        } else if (header->message_type == pfcp_core::MessageType::AssociationSetupRequest) {
            resp_header.message_type = pfcp_core::MessageType::AssociationSetupResponse;
            // TS 29.244 6.2.6.2.2: a new association of a CP function that had one ends the
            // sessions of the old one (ADR-0872), unless the request asks to keep them (ADR-0873).
            // The CP function is known here by the address and port it sends from. Which of its
            // addresses to keep (CP PFCP Entity IP Address) is not looked at: it has one here.
            const auto request_ies = pfcp_core::decode_ies(ie_bytes);
            const bool known = !associations.insert(sender).second;
            const bool retain =
                known && request_ies.has_value() &&
                pfcp_core::find_ie(*request_ies,
                                   static_cast<std::uint16_t>(
                                       pfcp_core::IeType::SessionRetentionInformation)) != nullptr;
            resp_ies = build_association_setup_response_ies(
                start_time, kNodeIpv4, retain, vn_max_remote_members > 0, mbs != nullptr);
            if (retain) {
                spdlog::info("upf: Sx Association Setup accepted from {}, its sessions are kept",
                             sender.address().to_string());
            }
            for (const auto& target : teid_session_store.report_targets(sender)) {
                if (retain) {
                    report_sender.repeat_for(target);
                } else {
                    report_sender.forget(target);
                }
            }
            std::size_t ended = 0;
            if (!retain) { // ADR-0929
                ended += std::erase_if(vn_sessions.by_seid, [&](const auto& session) {
                    return session.second.smf == sender && vn_table.remove_group(session.first);
                });
                ended += std::erase_if(mbs_sessions, [&](const auto& session) { // ADR-1097
                    return session.second.smf == sender && mbs->remove(session.first).accepted;
                });
            }
            for (const auto& [seid, teid] : seid_to_teid_store.all()) {
                if (retain || !teid_session_store.belongs_to(teid, sender)) {
                    continue;
                }
                build_session_deletion_response_ies(
                    seid, seid_to_teid_store, teid_session_store, datapath, sessions_by_ue_ip);
                if (li_poi != nullptr) {
                    li_poi->on_session_deleted(seid);
                }
                ++ended;
            }
            spdlog::info("upf: Sx Association Setup accepted from {}, {} earlier session(s) ended",
                         sender.address().to_string(),
                         ended);
        } else if (header->message_type == pfcp_core::MessageType::SessionEstablishmentRequest) {
            n4_estab_req_counter->Add(1);
            if (upf::mbs::is_mbs_session(ie_bytes)) { // ADR-1097
                const auto ies = pfcp_core::decode_ies(ie_bytes);
                const auto* cp_ie =
                    pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::FSeid));
                const auto cp_f_seid =
                    cp_ie != nullptr ? pfcp_core::decode_f_seid_ipv4(cp_ie->value) : std::nullopt;
                if (!cp_f_seid.has_value()) {
                    spdlog::warn("upf: broadcast session without a usable CP F-SEID, ignoring");
                    continue;
                }
                resp_header.message_type = pfcp_core::MessageType::SessionEstablishmentResponse;
                resp_header.has_seid = true;
                resp_header.seid = cp_f_seid->seid;
                pfcp_core::encode_ie(resp_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                                     pfcp_core::encode_node_id_ipv4(kNodeIpv4));
                const std::uint64_t seid = next_seid++;
                if (mbs == nullptr) {
                    pfcp_core::encode_ie(
                        resp_ies,
                        static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                        pfcp_core::encode_cause(pfcp_core::Cause::NoResourcesAvailable));
                } else if (!associations.contains(sender)) { // 6.2.6.1: first an association
                    pfcp_core::encode_ie(
                        resp_ies,
                        static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                        pfcp_core::encode_cause(pfcp_core::Cause::NoEstablishedAssociation));
                } else {
                    const auto answer = mbs->establish(seid, ie_bytes);
                    resp_ies.insert(resp_ies.end(), answer.ies.begin(), answer.ies.end());
                    if (answer.accepted) {
                        mbs_sessions[seid] = {sender, cp_f_seid->seid};
                        pfcp_core::encode_ie(resp_ies,
                                             static_cast<std::uint16_t>(pfcp_core::IeType::FSeid),
                                             pfcp_core::encode_f_seid_ipv4({seid, kNodeIpv4}));
                    }
                }
            } else if (upf::vn::is_group_session(ie_bytes)) { // ADR-0929
                const auto ies = pfcp_core::decode_ies(ie_bytes);
                const auto* cp_ie =
                    pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::FSeid));
                const auto cp_f_seid =
                    cp_ie != nullptr ? pfcp_core::decode_f_seid_ipv4(cp_ie->value) : std::nullopt;
                if (!cp_f_seid.has_value()) {
                    spdlog::warn("upf: 5G VN group session without a usable CP F-SEID, ignoring");
                    continue;
                }
                resp_header.message_type = pfcp_core::MessageType::SessionEstablishmentResponse;
                resp_header.has_seid = true;
                resp_header.seid = cp_f_seid->seid;
                const std::uint64_t seid = next_seid++;
                const auto change = vn_max_remote_members > 0
                                        ? apply_vn_rules(vn_table, seid, ie_bytes, next_teid)
                                        : upf::vn::Table::Change{};
                pfcp_core::encode_ie(resp_ies,
                                     static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                                     pfcp_core::encode_node_id_ipv4(kNodeIpv4));
                append_vn_answer(resp_ies, change, kNodeIpv4);
                if (change.ok) {
                    vn_sessions.by_seid[seid] = {sender, cp_f_seid->seid};
                    pfcp_core::encode_ie(resp_ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::FSeid),
                                         pfcp_core::encode_f_seid_ipv4({seid, kNodeIpv4}));
                }
            } else {
                const auto result = build_session_establishment_response_ies(
                    ie_bytes, kNodeIpv4, next_seid, next_teid, datapath);
                if (!result.has_value()) {
                    spdlog::warn("upf: malformed Session Establishment Request from {}, ignoring",
                                 sender.address().to_string());
                    continue;
                }
                resp_header.message_type = pfcp_core::MessageType::SessionEstablishmentResponse;
                resp_header.has_seid = true;
                resp_header.seid = result->response_header_seid;
                resp_ies = result->ies;
                spdlog::info("upf: Sx Session established from {}", sender.address().to_string());
                // ADR-0050 Stage 2: the SMF sends every request from the socket it also listens on
                // (its PfcpPeer), so the port of `sender` is the one for the Session Reports. The
                // address is the one it gave for the session (ADR-0951).
                const auto reports_to = upf::report_target(
                    sender, boost::asio::ip::make_address_v4(result->cp_address));
                if (reports_to != sender) {
                    spdlog::info("upf: its reports go to {}, the address of the CP F-SEID",
                                 reports_to.address().to_string());
                }
                // ADR-0878: also without a URR of the session itself. Its flows may have some, now
                // or after a modification, and their usage has to be reported.
                if (result->allocated_teid.has_value()) {
                    UrrSessionInfo info;
                    info.smf_endpoint = reports_to;
                    info.cp_seid = result->response_header_seid;
                    info.urr_id = result->urr_id.value_or(0);
                    teid_session_store.put(*result->allocated_teid, info);
                }
                // ADR-0071: unconditional -- see SessionEstablishmentResult::allocated_teid's own
                // header comment for the real bug this fixes (a QER-only session with no URR used
                // to be unreachable by SEID for any later Modification/Deletion at all).
                if (result->allocated_teid.has_value()) {
                    seid_to_teid_store.put(result->up_seid, *result->allocated_teid);
                    teid_session_store.put_peer(
                        *result->allocated_teid, reports_to, result->response_header_seid, sender);
                    // CC-POI (ADR-0464): the PFCP session and its N3 uplink tunnel, so the packet
                    // tap can map a TEID to the F-SEID a warrant targets.
                    if (li_poi != nullptr) {
                        li_poi->on_session_established(result->response_header_seid,
                                                       result->cp_address,
                                                       result->up_seid,
                                                       *result->allocated_teid);
                    }
                }
            }
        } else if (const auto broadcast = mbs_sessions.find(header->seid);
                   header->has_seid && broadcast != mbs_sessions.end() &&
                   (header->message_type == pfcp_core::MessageType::SessionModificationRequest ||
                    header->message_type == pfcp_core::MessageType::SessionDeletionRequest)) {
            // ADR-1097: a multicast or broadcast session.
            resp_header.has_seid = true;
            resp_header.seid = broadcast->second.cp_seid;
            if (header->message_type == pfcp_core::MessageType::SessionModificationRequest) {
                resp_header.message_type = pfcp_core::MessageType::SessionModificationResponse;
                resp_ies = mbs->modify(header->seid, ie_bytes).ies;
            } else {
                resp_header.message_type = pfcp_core::MessageType::SessionDeletionResponse;
                resp_ies = mbs->remove(header->seid).ies;
                mbs_sessions.erase(broadcast);
            }
        } else if (const auto group = vn_sessions.by_seid.find(header->seid);
                   header->has_seid && group != vn_sessions.by_seid.end() &&
                   (header->message_type == pfcp_core::MessageType::SessionModificationRequest ||
                    header->message_type == pfcp_core::MessageType::SessionDeletionRequest)) {
            // ADR-0929: a group-level N4 session.
            resp_header.has_seid = true;
            resp_header.seid = group->second.cp_seid;
            if (header->message_type == pfcp_core::MessageType::SessionModificationRequest) {
                resp_header.message_type = pfcp_core::MessageType::SessionModificationResponse;
                append_vn_answer(resp_ies,
                                 apply_vn_rules(vn_table, header->seid, ie_bytes, next_teid),
                                 kNodeIpv4);
            } else {
                resp_header.message_type = pfcp_core::MessageType::SessionDeletionResponse;
                vn_table.remove_group(header->seid);
                vn_sessions.by_seid.erase(group);
                append_vn_answer(resp_ies, {.ok = true, .n19_teids = {}}, kNodeIpv4);
            }
        } else if (header->message_type == pfcp_core::MessageType::SessionModificationRequest) {
            const auto result = build_session_modification_response_ies(ie_bytes,
                                                                        header->seid,
                                                                        seid_to_teid_store,
                                                                        teid_session_store,
                                                                        kNodeIpv4,
                                                                        next_teid,
                                                                        datapath,
                                                                        sessions_by_ue_ip);
            if (!result.has_value()) {
                spdlog::warn("upf: malformed Session Modification Request from {}, ignoring",
                             sender.address().to_string());
                continue;
            }
            resp_header.message_type = pfcp_core::MessageType::SessionModificationResponse;
            resp_header.has_seid = true;
            resp_header.seid = result->response_header_seid;
            resp_ies = result->ies;
            spdlog::info("upf: Sx Session Modification processed from {}",
                         sender.address().to_string());
        } else if (header->message_type == pfcp_core::MessageType::SessionDeletionRequest) {
            const auto result = build_session_deletion_response_ies(
                header->seid, seid_to_teid_store, teid_session_store, datapath, sessions_by_ue_ip);
            if (!result.has_value()) {
                spdlog::warn("upf: malformed Session Deletion Request from {}, ignoring",
                             sender.address().to_string());
                continue;
            }
            if (li_poi != nullptr) {
                li_poi->on_session_deleted(header->seid);
            }
            resp_header.message_type = pfcp_core::MessageType::SessionDeletionResponse;
            resp_header.has_seid = true;
            resp_header.seid = result->response_header_seid;
            resp_ies = result->ies;
            spdlog::info("upf: Sx Session Deletion processed from {}",
                         sender.address().to_string());
        } else if (header->message_type == pfcp_core::MessageType::AssociationUpdateRequest) {
            resp_header.message_type = pfcp_core::MessageType::AssociationUpdateResponse;
            resp_ies = build_association_update_response_ies(
                kNodeIpv4, vn_max_remote_members > 0, mbs != nullptr);
            spdlog::info("upf: Sx Association Update accepted from {}",
                         sender.address().to_string());
        } else if (header->message_type == pfcp_core::MessageType::AssociationReleaseRequest) {
            resp_header.message_type = pfcp_core::MessageType::AssociationReleaseResponse;
            resp_ies = build_association_release_response_ies(kNodeIpv4);
            spdlog::info("upf: Sx Association Release accepted from {} (real, disclosed scope: "
                         "this UPF's own session state for the peer is NOT bulk-deleted as a side "
                         "effect -- see this file's own comment on Session Set Deletion)",
                         sender.address().to_string());
        } else if (header->message_type == pfcp_core::MessageType::PfdManagementRequest) {
            resp_header.message_type = pfcp_core::MessageType::PfdManagementResponse;
            resp_ies = build_pfd_management_response_ies(ie_bytes, pfd_store);
            spdlog::info("upf: Sx PFD Management processed from {}, {} Application ID(s) now "
                         "provisioned",
                         sender.address().to_string(),
                         pfd_store.application_count());
        } else {
            spdlog::warn("upf: received PFCP message type {} with no handler yet, ignoring",
                         static_cast<int>(header->message_type));
            continue;
        }

        auto resp_bytes =
            pfcp_core::encode_header(resp_header, static_cast<std::uint16_t>(resp_ies.size()));
        resp_bytes.insert(resp_bytes.end(), resp_ies.begin(), resp_ies.end());
        socket.send_to(boost::asio::buffer(resp_bytes), sender, 0, ec);
        if (ec) {
            spdlog::warn("upf: PFCP send failed: {}", ec.message());
        }
    }
}

} // namespace

namespace {

// ADR-0654: one TS 28.552 datapath measurement as an observable counter, read from the datapath's
// atomics on each metrics collection. The callback is captureless (OTel AddCallback takes a void*
// state), so the field is a template argument and the state is the Datapath, which lives as long
// as main().
template <std::uint64_t upf::meas::Snapshot::*Field>
opentelemetry::nostd::shared_ptr<opentelemetry::metrics::ObservableInstrument>
observe_measurement(opentelemetry::metrics::Meter& meter,
                    const char* name,
                    const char* description,
                    upf::Datapath* datapath) {
    auto counter = meter.CreateInt64ObservableCounter(name, description);
    counter->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            const auto value = static_cast<upf::Datapath*>(state)->measurements().*Field;
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(value));
            }
        },
        datapath);
    return counter;
}

} // namespace

int main() {
    const auto config = nf_config::load("upf", CONFIG_DIR);
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base_url =
        nf_config::require<std::string>(config, "nrf_base_url", "UPF_NRF_BASE_URL");
    // ADR-0203: UPF's first-ever real inbound SBI server port.
    const auto sbi_port = nf_config::require<unsigned short>(config, "port");
    const auto advertised_ipv4_setting =
        nf_config::require<std::string>(config, "advertised_ipv4", "UPF_ADVERTISED_IPV4");
    // ADR-0803 (ADR-0793 option B, stage 1): what Usage Reports carry. "cumulative" (default, the
    // ADR-0071 behaviour) or "since_last_report" (TS 29.244 V19.6.0 5.2.2.3.1). Must match the
    // SMF's own usage_reporting_mode, and may only be switched together with the CHF settlement
    // change (ADR-0793 stage 2): until then the CHF settles a session on its Release alone.
    const auto usage_reporting_mode_text =
        nf_config::optional<std::string>(config, "usage_reporting_mode", "UPF_USAGE_REPORTING_MODE")
            .value_or("cumulative");
    const auto usage_reporting_mode = upf::usage::parse_reporting_mode(usage_reporting_mode_text);
    if (!usage_reporting_mode.has_value()) {
        spdlog::critical("upf: FATAL: usage_reporting_mode \"{}\" is neither \"cumulative\" nor "
                         "\"since_last_report\" -- exiting",
                         usage_reporting_mode_text);
        return 1;
    }

    const auto n6 = upf::parse_n6_config(config);
    if (!n6.has_value()) {
        nf_config::fatal("upf: " + n6.error());
    }
    const auto n3_receive_buffer = upf::parse_n3_receive_buffer(config); // ADR-0866
    if (!n3_receive_buffer.has_value()) {
        nf_config::fatal("upf: " + n3_receive_buffer.error());
    }
    if (const auto checked = upf::parse_n3_bind_address(config, {}); !checked.has_value()) {
        nf_config::fatal("upf: " + checked.error());
    }
    const auto dl_buffering = upf::parse_buffer_limits(config); // ADR-0863
    if (!dl_buffering.has_value()) {
        nf_config::fatal("upf: " + dl_buffering.error());
    }

    const auto vn_max_remote_members = nf_config::require<std::size_t>( // ADR-0929
        config,
        "vn_max_remote_members",
        "UPF_VN_MAX_REMOTE_MEMBERS");

    sbi_core::init_logging("upf");
    sbi_core::init_tracing("upf");
    sbi_core::init_metrics(metrics_bind_address);

    // ADR-0851: a fixed ID when the operator sets one: prices can name this UPF (uPFID), and a new
    // ID at every start would end them.
    static const std::regex kUuid(
        "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$");
    const auto configured_id =
        nf_config::optional<std::string>(config, "nf_instance_id", "UPF_NF_INSTANCE_ID")
            .value_or("");
    if (!configured_id.empty() && !std::regex_match(configured_id, kUuid)) {
        nf_config::fatal(
            "upf: nf_instance_id must be a UUID, or empty for a new one at each start");
    }
    const std::string upf_instance_id =
        configured_id.empty() ? sbi_core::generate_uuid_v4() : configured_id;
    spdlog::info("upf: starting, nfInstanceId={}", upf_instance_id);

    // ADR-0466: what the SMF will send PFCP to. Failing here is deliberate -- a guessed address
    // (the old hardcoded 127.0.0.1) is silent: the UPF would start and the SMF would never get an
    // N4 association.
    const auto advertised_ipv4 =
        sbi_core::resolve_advertised_ipv4(advertised_ipv4_setting, nrf_base_url);
    if (!advertised_ipv4) {
        spdlog::critical("upf: FATAL: {} -- exiting", advertised_ipv4.error());
        return 1;
    }
    const std::string advertised_ipv4_str = sbi_core::ipv4_to_string(*advertised_ipv4);
    spdlog::info("upf: advertising {} (advertised_ipv4=\"{}\")",
                 advertised_ipv4_str,
                 advertised_ipv4_setting);
    spdlog::info("upf: Prometheus metrics at http://{}/metrics", metrics_bind_address);

    const std::time_t start_time = std::time(nullptr);

    // ADR-0203: outlives run_sbi_server's own thread (the process's entire lifetime, same as
    // teid_session_store below).
    // ADR-1111: what this function knows is there after a restart.
    nf_config::NfState state(
        nf_config::state_valkey(config, "UPF", "upf"),
        nf_config::optional<std::string>(config, "state_name", "UPF_STATE_NAME").value_or("upf"));
    upf::EventSubscriptionStore event_subs{state.map("event-subscriptions"), state.first_id()};
    // ADR-0661: USER_DATA_USAGE_MEASURES reporting, and the UE IP -> session map it reads.
    upf::usage_exposure::Reporter usage_reporter;
    upf::usage_exposure::SessionByUeIp sessions_by_ue_ip;

    // ADR-0050 Stage 2: outlive `datapath` below (declared here, before it, so both are still
    // alive for as long as the datapath's ring-buffer-polling thread might invoke the usage
    // report handler -- which, since this process never terminates, is the process's entire
    // lifetime) and are shared between run_pfcp_lifecycle's main thread (populates
    // teid_session_store) and the datapath's own thread (reads it, sends via report_sender).
    TeidSessionStore teid_session_store;
    // ADR-0050 Stage 5: only ever touched by run_pfcp_lifecycle's own single thread (Establishment
    // writes, Modification reads), declared here alongside teid_session_store for the same
    // "outlives everything that could touch it" reasoning, not because it's actually shared with
    // the datapath thread the way teid_session_store is.
    SeidToTeidStore seid_to_teid_store;
    // ADR-0873, TS 29.244 6.4: T1 and N1 of the Session Reports. The default covers 60 seconds
    // without the SMF.
    const auto report_retry_seconds =
        nf_config::optional<int>(config, "report_retry_seconds", "UPF_REPORT_RETRY_SECONDS")
            .value_or(3);
    const auto report_retries =
        nf_config::optional<int>(config, "report_retries", "UPF_REPORT_RETRIES").value_or(20);
    if (report_retry_seconds < 1 || report_retries < 0) {
        nf_config::fatal("upf: report_retry_seconds must be above 0 and report_retries not below");
    }
    upf::ReportSender report_sender(std::chrono::seconds(report_retry_seconds),
                                    static_cast<unsigned>(report_retries));
    // Real PFCP header Sequence Number (TS 29.244 §7.2.2.1) for messages UPF itself originates --
    // a real, node-level counter, deliberately NOT the same value as UR-SEQN (TeidSessionStore's
    // per-URR counter): the two are different real fields with different scopes/lifetimes in the
    // spec, and conflating them was considered and rejected while writing this.
    // Wraps within the 3-octet field (TS 29.244 7.2.2.3, ADR-0759).
    std::atomic<std::uint32_t> next_pfcp_sequence_number{1};

    // ADR-0745: `sdf_urr_id` is set for an SDF URR's crossing; the session URR's otherwise.
    auto send_usage_report = [&teid_session_store, &report_sender, &next_pfcp_sequence_number](
                                 std::uint32_t teid,
                                 std::optional<std::uint32_t> sdf_urr_id,
                                 const upf::usage::Crossing& crossing) {
        const upf::usage::Volumes& volumes = crossing.volumes;
        const auto info = teid_session_store.get_and_advance_seqn(teid);
        if (!info.has_value()) {
            spdlog::warn("upf: usage report fired for TEID {:#x} with no known session, dropping",
                         teid);
            return;
        }
        const auto& [session, ur_seqn] = *info;

        // TS 29.244 §7.5.8.3 Usage Report (within Session Report Request): URR ID, UR-SEQN,
        // Usage Report Trigger, Volume Measurement -- the fields Annex C.2.1.1's volume-based
        // flow needs; this project models no others (see session_ies.hpp's own file-header
        // disclosure of that scope).
        std::vector<std::uint8_t> usage_report;
        pfcp_core::encode_ie(usage_report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UrrId),
                             pfcp_core::encode_urr_id(sdf_urr_id.value_or(session.urr_id)));
        pfcp_core::encode_ie(usage_report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UrSeqn),
                             pfcp_core::encode_ur_seqn(ur_seqn));
        // ADR-0806: every trigger the crossing raised (8.2.41, "Several bits may be set").
        pfcp_core::UsageReportTriggerFlags triggers;
        triggers.volqu = crossing.quota_exhausted;
        triggers.volth = crossing.volume_threshold;
        triggers.timth = crossing.time_threshold;
        triggers.timqu = crossing.time_quota;
        if (!triggers.volqu && !triggers.volth && !triggers.timth && !triggers.timqu) {
            triggers.volth = true; // not raised by the meter; kept as the pre-ADR-0806 default
        }
        pfcp_core::encode_ie(usage_report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UsageReportTrigger),
                             pfcp_core::encode_usage_report_triggers(triggers));
        // TS 29.244 5.2.2.2: all three counters, uplink and downlink (ADR-0646).
        pfcp_core::encode_ie(
            usage_report,
            static_cast<std::uint16_t>(pfcp_core::IeType::VolumeMeasurement),
            pfcp_core::encode_volume_measurement(volumes.total, volumes.uplink, volumes.downlink));
        // ADR-0806: Table 7.5.8.3-1, "present if a duration measurement needs to be reported".
        if (crossing.duration_s.has_value()) {
            pfcp_core::encode_ie(usage_report,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::DurationMeasurement),
                                 pfcp_core::encode_seconds(*crossing.duration_s));
        }

        std::vector<std::uint8_t> ies;
        pfcp_core::encode_ie(ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::ReportType),
                             pfcp_core::encode_report_type_usage_report());
        pfcp_core::encode_ie(
            ies, static_cast<std::uint16_t>(pfcp_core::IeType::UsageReport), usage_report);

        pfcp_core::Header header;
        header.message_type = pfcp_core::MessageType::SessionReportRequest;
        // TS 29.244's addressing rule this file already relies on elsewhere (see
        // SessionEstablishmentResult's own comment): the sending entity uses the SEID value
        // provided by the corresponding receiving entity -- here, SMF's own CP F-SEID from this
        // session's Establishment Request.
        header.has_seid = true;
        header.seid = session.cp_seid;
        header.sequence_number = upf::allocate_pfcp_sequence_number(next_pfcp_sequence_number);

        auto bytes = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
        bytes.insert(bytes.end(), ies.begin(), ies.end());
        report_sender.send(session.smf_endpoint, header.sequence_number, std::move(bytes));
        spdlog::info("upf: sent Sx Session Report Request to {} for TEID {:#x}: total={} octets "
                     "(uplink={}, downlink={}), duration={}, trigger={}{}{}{}",
                     session.smf_endpoint.address().to_string(),
                     teid,
                     volumes.total,
                     volumes.uplink,
                     volumes.downlink,
                     crossing.duration_s.has_value() ? std::to_string(*crossing.duration_s) + " s"
                                                     : std::string("not measured"),
                     triggers.volqu ? "VOLQU " : "",
                     triggers.volth ? "VOLTH " : "",
                     triggers.timqu ? "TIMQU " : "",
                     triggers.timth ? "TIMTH" : "");
    };
    auto usage_report_handler = [&send_usage_report](std::uint32_t teid,
                                                     const upf::usage::Crossing& crossing) {
        send_usage_report(teid, std::nullopt, crossing);
    };

    // ADR-0863, TS 29.244 5.2.3.1 and 7.5.8.2: the first downlink packet for an idle UE.
    auto send_downlink_data_report =
        [&teid_session_store, &report_sender, &next_pfcp_sequence_number](std::uint32_t teid,
                                                                          std::uint16_t pdr_id) {
            const auto peer = teid_session_store.peer(teid);
            if (!peer.has_value()) {
                return; // deleted in between
            }
            std::vector<std::uint8_t> report;
            pfcp_core::encode_ie(report,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                                 pfcp_core::encode_pdr_id(pdr_id));
            std::vector<std::uint8_t> ies;
            pfcp_core::encode_ie(ies,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::ReportType),
                                 pfcp_core::encode_report_type_downlink_data_report());
            pfcp_core::encode_ie(
                ies, static_cast<std::uint16_t>(pfcp_core::IeType::DownlinkDataReport), report);
            pfcp_core::Header header;
            header.message_type = pfcp_core::MessageType::SessionReportRequest;
            header.has_seid = true;
            header.seid = peer->second;
            header.sequence_number = upf::allocate_pfcp_sequence_number(next_pfcp_sequence_number);
            auto bytes = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
            bytes.insert(bytes.end(), ies.begin(), ies.end());
            report_sender.send(peer->first, header.sequence_number, std::move(bytes));
            spdlog::info("upf: downlink data for idle TEID {:#x} (PDR {}), reported to {}",
                         teid,
                         pdr_id,
                         peer->first.address().to_string());
        };

    // LI CC-POI (TS 33.127 6.2.3, ADR-0464), disabled unless config/upf.json's li_poi.enabled is
    // true. Process lifetime; nullptr keeps the UPF's behaviour unchanged. Constructed BEFORE the
    // datapath below (ADR-0484) so Datapath::create()'s packet handler can already capture a live
    // li_poi pointer.
    std::unique_ptr<upf::UpfLiPoi> li_poi;
    if (config.contains("li_poi") && config.at("li_poi").value("enabled", false)) {
        const auto& lp = config.at("li_poi");
        li_poi::Config poi_cfg;
        poi_cfg.x1_bind_address = lp.at("x1_bind_address").get<std::string>();
        poi_cfg.x1_port = lp.at("x1_port").get<std::uint16_t>();
        poi_cfg.ne_identifier = lp.value("ne_identifier", std::string{"upf-poi"});
        poi_cfg.network_function_id = lp.value("network_function_id", upf_instance_id);
        poi_cfg.interception_point_id =
            lp.value("interception_point_id", std::string{"UPF-CC-POI-1"});
        // The X3 destination: the MDF3 (the runtime's "mdf2_*" is just its one delivery endpoint).
        poi_cfg.mdf2_host = lp.at("mdf3_host").get<std::string>();
        poi_cfg.mdf2_port = lp.at("mdf3_port").get<std::uint16_t>();
        poi_cfg.mdf2_sni = lp.value("mdf3_sni", std::string{});
        poi_cfg.cert_path = CERTS_DIR "/upf/cert.pem";
        poi_cfg.key_path = CERTS_DIR "/upf/key.pem";
        poi_cfg.ca_path = CERTS_DIR "/ca/ca.crt";
        poi_cfg.x1_keepalive_p1_seconds = lp.value("x1_keepalive_p1_seconds", 60);
        poi_cfg.x1_keepalive_p2_seconds = lp.value("x1_keepalive_p2_seconds", 180);
        poi_cfg.x1_keepalive_p3_seconds = lp.value("x1_keepalive_p3_seconds", 300);
        poi_cfg.x1_allow_deactivate_all = lp.value("x1_allow_deactivate_all", true);
        li_poi = std::make_unique<upf::UpfLiPoi>(std::move(poi_cfg));
        li_poi->start();
    }

    // ADR-0043: real eBPF/XDP GTP-U decapsulation datapath. Failure is disclosed and non-fatal --
    // PFCP control-plane signalling (Stages 1-3) works identically with or without it (see
    // datapath.hpp's own comment for why, and what privileges a real datapath needs).
    // ADR-0484 (LI stage 4): every decapsulated uplink T-PDU is now also handed to the CC-POI,
    // which is a cheap no-op for any TEID with no active warrant (UpfLiPoi::on_packet's own
    // session_by_teid_ lookup). Captured by raw pointer, not by value/shared_ptr: li_poi outlives
    // datapath (declared first, and main() never returns while the datapath thread runs).
    upf::UpfLiPoi* const li_poi_ptr = li_poi.get();
    auto datapath = upf::Datapath::create(
        usage_report_handler,
        [li_poi_ptr](std::uint32_t teid, std::span<const std::uint8_t> gtpu_packet) {
            if (li_poi_ptr != nullptr) {
                li_poi_ptr->on_packet(teid, upf::PacketDirection::Uplink, gtpu_packet);
            }
        });
    if (datapath.has_value()) {
        (void)upf::Datapath::configure_n6(*n6); // logs what failed; N3 and N4 work without it
        datapath->set_reporting_mode(*usage_reporting_mode); // ADR-0803
        spdlog::info("upf: usage reporting mode {}", usage_reporting_mode_text);
        datapath->set_downlink_buffering(*dl_buffering, send_downlink_data_report); // ADR-0863
        // ADR-0745: an SDF URR's threshold or quota crossing, reported with its own URR ID.
        datapath->set_sdf_usage_report_handler(
            [&send_usage_report](std::uint32_t teid, const upf::sdf::Crossing& crossing) {
                upf::usage::Crossing c{crossing.volumes, crossing.quota_exhausted};
                c.volume_threshold = crossing.volume_threshold;
                c.time_threshold = crossing.time_threshold;
                c.time_quota = crossing.time_quota;
                c.duration_s = crossing.duration_s;
                send_usage_report(teid, crossing.urr_id, c);
            });
    }
    const auto n3_bind = *upf::parse_n3_bind_address(config, *advertised_ipv4); // checked above
    if (!datapath.has_value()) {
        spdlog::warn("upf: eBPF/XDP datapath not started (see preceding error) -- PFCP "
                     "control-plane signalling still works, but no uplink packet will actually "
                     "be decapsulated/forwarded");
    } else if (!datapath->enable_downlink(n3_bind)) {
        // ADR-0645: the downlink sends from the address the UPF advertises in its F-TEIDs, or
        // from the one that address translation makes it from (ADR-0893).
        spdlog::warn("upf: userspace downlink not started (see preceding error) -- no downlink "
                     "packet will be sent to a gNB");
    }
    if (datapath.has_value() && !datapath->enable_uplink(n3_bind, *n3_receive_buffer)) {
        // ADR-0647: the gNB sends its G-PDUs to the address in the UPF's F-TEIDs, UDP 2152.
        spdlog::warn("upf: userspace N3 uplink not started (see preceding error) -- only the "
                     "XDP uplink on the lab veth decapsulates");
    }
    // ADR-0654: the TS 28.552 V19.9.0 N3 and N6 measurements (measurements.hpp). Without a
    // datapath nothing is forwarded, so nothing is exported rather than a row of zeros.
    std::vector<opentelemetry::nostd::shared_ptr<opentelemetry::metrics::ObservableInstrument>>
        measurement_instruments;
    if (datapath.has_value()) {
        using upf::meas::Snapshot;
        auto meter = sbi_core::get_meter("upf");
        auto* dp = &*datapath;
        measurement_instruments.push_back(observe_measurement<&Snapshot::n3_in_pkts>(
            *meter,
            "upf_gtp_in_data_pkt_n3_total",
            "TS 28.552 5.4.1.1 GTP.InDataPktN3UPF -- GTP data PDUs received on N3 from the (R)AN",
            dp));
        measurement_instruments.push_back(observe_measurement<&Snapshot::n3_out_pkts>(
            *meter,
            "upf_gtp_out_data_pkt_n3_total",
            "TS 28.552 5.4.1.2 GTP.OutDataPktN3UPF -- GTP data PDUs sent on N3 to the (R)AN",
            dp));
        measurement_instruments.push_back(observe_measurement<&Snapshot::dl_buffered_pkts>(
            *meter,
            "upf_dl_buffered_packets_total",
            "Downlink packets kept for a UE in CM-IDLE (ADR-0863; not a TS 28.552 measurement)",
            dp));
        measurement_instruments.push_back(observe_measurement<&Snapshot::dl_buffer_discarded_pkts>(
            *meter,
            "upf_dl_buffer_discarded_packets_total",
            "Downlink packets for a UE in CM-IDLE that were discarded: too old, no room, or the UE "
            "did not answer (ADR-0863; not a TS 28.552 measurement)",
            dp));
        measurement_instruments.push_back(observe_measurement<&Snapshot::n3_rx_dropped_pkts>(
            *meter,
            "upf_n3_receive_dropped_packets_total",
            "Datagrams lost because the N3 receive buffer was full, before any count or usage "
            "report (ADR-0866; not a TS 28.552 measurement)",
            dp));
        measurement_instruments.push_back(observe_measurement<&Snapshot::n3_in_octets>(
            *meter,
            "upf_gtp_in_data_oct_n3_total",
            "TS 28.552 5.4.1.3 GTP.InDataOctN3UPF -- octets of the GTP data packets received on "
            "N3 (GTP-U header and T-PDU)",
            dp));
        measurement_instruments.push_back(observe_measurement<&Snapshot::n3_out_octets>(
            *meter,
            "upf_gtp_out_data_oct_n3_total",
            "TS 28.552 5.4.1.4 GTP.OutDataOctN3UPF -- octets of the GTP data packets sent on N3 "
            "(GTP-U header and T-PDU)",
            dp));
        measurement_instruments.push_back(observe_measurement<&Snapshot::n6_in_octets>(
            *meter,
            "upf_ip_n6_inc_octets_total",
            "TS 28.552 5.4.2.1 IP.N6IncLinkUsage input -- IP octets received on N6 (upf-tun0); "
            "the link usage is their rate",
            dp));
        measurement_instruments.push_back(observe_measurement<&Snapshot::n6_out_octets>(
            *meter,
            "upf_ip_n6_out_octets_total",
            "TS 28.552 5.4.2.2 IP.N6OutLinkUsage input -- IP octets sent on N6 (upf-tun0); the "
            "link usage is their rate",
            dp));
    }

    // ADR-1097: the data of multicast and broadcast sessions.
    std::unique_ptr<upf::mbs::Sessions> mbs;
    std::vector<opentelemetry::nostd::shared_ptr<opentelemetry::metrics::ObservableInstrument>>
        mbs_instruments;
    if (const auto settings = config.value("mbs", json::object());
        settings.value("max_sessions", std::size_t{0}) > 0) {
        mbs = std::make_unique<upf::mbs::Sessions>(upf::mbs::Settings{
            .advertised = *advertised_ipv4,
            .bind = n3_bind,
            .first_port = settings.value("first_ingress_port", std::uint16_t{30000}),
            .most = settings.at("max_sessions").get<std::size_t>(),
            .most_stations = settings.value("max_base_stations", std::size_t{1024}),
            .receive_buffer_octets = static_cast<int>(*n3_receive_buffer)});
        auto meter = sbi_core::get_meter("upf");
        const auto observe = [&]<auto Field>(const char* name, const char* description) {
            auto counter = meter->CreateInt64ObservableCounter(name, description);
            counter->AddCallback(
                [](opentelemetry::metrics::ObserverResult result, void* state) {
                    const auto counts = static_cast<upf::mbs::Sessions*>(state)->counts();
                    if (auto one = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                            opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&result)) {
                        (*one)->Observe(static_cast<std::int64_t>(counts.*Field));
                    }
                },
                mbs.get());
            mbs_instruments.push_back(std::move(counter));
        };
        using Counts = upf::mbs::Sessions::Counts;
        observe.operator()<&Counts::octets_in>("upf_mbs_in_octets_total",
                                               "Octets of broadcast data received");
        observe.operator()<&Counts::octets_out>(
            "upf_mbs_out_octets_total", "Octets of broadcast data sent, one for each base station");
        observe.operator()<&Counts::dropped>(
            "upf_mbs_dropped_packets_total",
            "Packets of broadcast data without a rule or a base station, or over the rate");
    }

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    const Serving serving{.slices = config.value("served_slices", json::array()),
                          .tais = config.value("served_tais", json::array()),
                          .priority = config.value("priority", 0)};
    if (serving.slices.empty() && !serving.tais.empty()) {
        spdlog::critical("upf: served_tais needs served_slices (UpfInfo requires its slices)");
        return 1;
    }
    std::jthread nrf_lifecycle(run_nrf_lifecycle,
                               std::cref(serving),
                               upf_instance_id,
                               nrf_base_url,
                               advertised_ipv4_str,
                               sbi_port);
    // ADR-0394 (extended): NOT detached -- run_sbi_server holds a reference to event_subs, which
    // main() destructs on return; a detached copy of this exact bug (an unjoined thread using a
    // soon-to-be-destructed local) is what caused a real, reproduced crash in NSACF's own
    // run_periodic_reporting (see that function's own comment in nfs/nsacf/src/main.cpp) and was
    // the original AMF NGAP finding before that (nfs/amf/src/ngap_task.cpp's
    // NgapShutdownCoordinator). run_sbi_server already self-registers its own io_context for
    // SIGTERM-triggered stop via run_multi_threaded -- it just needs to be joined, not detached,
    // so main()'s own `return 0` below waits for it to actually finish first.
    // ADR-0661: declared after `datapath`, so it is stopped and joined before the datapath goes.
    std::jthread usage_reporting_thread(run_usage_reporting,
                                        std::ref(usage_reporter),
                                        std::ref(event_subs),
                                        std::cref(sessions_by_ue_ip),
                                        datapath.has_value() ? &*datapath : nullptr);
    std::thread sbi_server_thread(
        run_sbi_server,
        sbi_port,
        sbi_bind_address,
        std::ref(event_subs),
        std::ref(usage_reporter),
        std::cref(sessions_by_ue_ip),
        datapath.has_value() ? &*datapath : nullptr,
        sbi_core::read_tps_limit(config),
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "UPF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = upf_instance_id,
        });
    run_pfcp_lifecycle(
        start_time,
        datapath.has_value() ? &*datapath : nullptr,
        teid_session_store,
        seid_to_teid_store,
        li_poi.get(),
        sessions_by_ue_ip,
        report_sender,
        nf_config::require<std::uint16_t>(config, "pfcp_bind_port", "UPF_PFCP_BIND_PORT"),
        nf_config::require<std::string>(config, "pfcp_bind_address", "UPF_PFCP_BIND_ADDRESS"),
        *advertised_ipv4,
        vn_max_remote_members,
        mbs.get()); // blocks forever
    sbi_server_thread.join();
    return 0;
}
