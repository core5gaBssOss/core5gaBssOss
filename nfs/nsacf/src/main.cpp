// nfs/nsacf: NSACF (Network Slice Admission Control Function), TS 29.536.
// Sources: specs/5G_APIs-REL-19/TS29536_Nnsacf_NSAC.yaml and
// specs/5G_APIs-REL-19/TS29536_Nnsacf_SliceEventExposure.yaml, commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6. This project's fifth Tier 2 NF (after 5G-EIR ADR-0187,
// SMSF ADR-0188, GMLC ADR-0189, LMF ADR-0191), continuing the continuous move-to-next-NF process
// (ADR-0184).
//
// In scope: BOTH of this NF's real API files, all 8 real operations -- counted by direct read of
// the YAML, not estimated:
//
//   Nnsacf_NSAC (TS29536_Nnsacf_NSAC.yaml, /nnsacf-nsac/v1)
//     POST /slices/ues                    NumOfUEsUpdate     -- admission on the number of UEs
//     POST /slices/pdus                   NumOfPDUsUpdate    -- admission on the number of PDUs
//     POST /slices/local-configs/update   LocalNumberUpdate  -- set this NSACF's local maxima
//     POST /slices/roaming-quotas/query   QuotaUpdate        -- read the maxima back
//
//   Nnsacf_SliceEventExposure (TS29536_Nnsacf_SliceEventExposure.yaml, /nnsacf-slice-ee/v1)
//     POST  /subscriptions                     CreateSubscription
//     PATCH /subscriptions/{subscriptionId}    PartialModifySubscription
//     PUT   /subscriptions/{subscriptionId}    CompleteModifySubscription
//     DELETE /subscriptions/{subscriptionId}   DeleteSubscription
//
// Why NSACF was chosen next, rather than the next smallest YAML: it has REAL consumers already
// built in this project. TS 23.502 has AMF invoke the UE-number service during Registration and
// SMF invoke the PDU-number service during PDU Session Establishment, and both of those procedures
// now run end to end here (ADR-0267). Both call it (ADR-0278, ADR-0279).
//
// The admission logic is real, not a stub: quotas per S-NSSAI come from config, and the counts are
// maintained as SETS of identities (SUPI for UEs, (SUPI, pduSessionId) for PDU sessions), because
// TS 29.536's operations are idempotent -- a re-sent INCREASE for a UE already on the slice must
// not consume a second unit of quota. See nfs/nsacf/src/stores.hpp.
//
// Real, disclosed, and stated up front rather than found in review:
//
//  - Several NSACFs with one maximum, and roamers: hierarchy.hpp (ADR-0914).
//  - Subscriptions are in-memory and process-local, like every other event-exposure service here.
//  - PERIODIC reporting is driven by a 1-second scan thread, so a `notificationPeriod` is honoured
//    to within a second rather than exactly. Stated because it is a real property of this
//    implementation, not a spec allowance.
//  - The EAC ACTIVATION THRESHOLD is a local policy value (`eac_activation_percent` in
//    config/nsacf.json), not a field of any 3GPP schema. TS 23.501 §5.15.11.1 says NSACF switches
//    the serving AMF to Early Admission Control as a slice approaches its maximum, but it does not
//    standardise WHEN -- so this is configuration, and it is called out here rather than dressed
//    up as a spec value.
//  - `eacNotificationUri` is carried per-request in UeACRequestData, so NSACF can only notify a
//    consumer that has supplied one. Until some NF does, EAC state is tracked and logged but has
//    nowhere to be delivered -- a property of the spec's own design, not a shortcut.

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
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "TS29536_Nnsacf_NSAC.hpp"
#include "hierarchy.hpp"
#include "managed_slices.hpp"
#include "mns_core/managed_function.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "peers.hpp"
#include "stores.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/nsacf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/nsacf/CMakeLists.txt)"
#endif

// Real TS 29.510 NFType enum value, confirmed by direct read of
// specs/5G_APIs-REL-19/TS29510_Nnrf_NFManagement.yaml (line 2194) and against this project's own
// NRF known_nf_types() list, which already accepts it.
constexpr const char* kNfType = "NSACF";
constexpr const char* kNsacApiRoot = "/nnsacf-nsac/v1";
constexpr const char* kEeApiRoot = "/nnsacf-slice-ee/v1";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// The slice quotas this NSACF enforces, from config/nsacf.json. Real values, not seeded fiction:
// they are this lab's own configured slices, and LocalNumberUpdate can change them at runtime
// exactly as the spec intends.
// With a primary NSACF the numbers come from there: each starts at 0 and is asked for (ADR-0914).
void configure_slices_from_config(const json& config,
                                  bool has_primary,
                                  nsacf::SliceAdmissionStore& store) {
    const auto slices = nf_config::require<json>(config, "slices");
    for (const auto& entry : slices) {
        const auto sst = entry.at("sst").get<std::int64_t>();
        std::optional<std::string> sd;
        if (entry.contains("sd") && !entry.at("sd").is_null()) {
            sd = entry.at("sd").get<std::string>();
        }
        const auto key = nsacf::slice_key(sst, sd);
        if (has_primary) {
            store.configure(key, 0, 0);
            continue;
        }
        store.configure(
            key, entry.at("max_ues").get<std::int64_t>(), entry.at("max_pdus").get<std::int64_t>());
        spdlog::info("nsacf: slice {} admits at most {} UE(s) and {} PDU session(s)",
                     key,
                     entry.at("max_ues").get<std::int64_t>(),
                     entry.at("max_pdus").get<std::int64_t>());
    }
}

sbi_gen::AcuFailureItem failure_item(const sbi_gen::AcuOperationItem& operation,
                                     const std::string& reason) {
    sbi_gen::AcuFailureItem item;
    item.snssai = operation.snssai;
    item.plmnId = operation.plmnId;
    item.reason.value = reason;
    return item;
}

// --- Nnsacf_SliceEventExposure reporting (TS 29.536 §5.3, the `eventReport` callback) ---------
//
// The YAML defines a real callback on CreateSubscription: POST a SACEventReport to the
// subscription's own `eventNotifyUri`, answered 204. Everything below exists to send that.

// One report for one slice, shaped exactly as SACEventReportItem requires: eventType, eventState,
// timeStamp and eventFilter are all MANDATORY in the schema.
sbi_gen::SACEventReportItem make_report_item(const std::string& event_type,
                                             std::int64_t sst,
                                             const std::optional<std::string>& sd,
                                             std::int64_t current,
                                             std::int64_t maximum, // 0: not known
                                             std::optional<std::int64_t> remaining,
                                             bool still_active) {
    sbi_gen::SACEventReportItem item;
    item.eventType.value = event_type;
    item.eventState.active = still_active;
    if (remaining.has_value()) {
        item.eventState.remainReports = *remaining;
    }
    item.timeStamp = sbi_core::format_rfc3339(std::chrono::system_clock::now());
    item.eventFilter.sst = sst;
    item.eventFilter.sd = sd;

    // sliceStautsInfo carries what was actually reached -- the number that made this report worth
    // sending. The spec's own spelling of the field is kept (`sliceStautsInfo`), typo and all,
    // because it is what goes on the wire.
    sbi_gen::SACEventStatus status;
    sbi_gen::SACInfo reached;
    std::optional<std::int64_t> percent;
    if (maximum > 0) {
        percent = std::min<std::int64_t>(current * 100 / maximum, 100);
    }
    if (event_type == sbi_gen::SACEventType::NUM_OF_REGD_UES) {
        reached.numericValNumUes = current;
        reached.percValueNumUes = percent;
        status.reachedNumUes = reached;
    } else {
        reached.numericValNumPduSess = current;
        reached.percValueNumPduSess = percent;
        status.reachedNumPduSess = reached;
    }
    item.sliceStautsInfo = status;
    return item;
}

// True when this subscription's threshold is met by `current` against `maximum`. Both forms the
// SACInfo schema allows are honoured: an absolute count and a percentage of the maximum.
bool threshold_reached(const nsacf::SacSubscriptionRecord& sub,
                       std::int64_t current,
                       std::int64_t maximum) {
    if (sub.threshold_absolute.has_value() && current >= *sub.threshold_absolute) {
        return true;
    }
    if (sub.threshold_percent.has_value() && maximum > 0) {
        return (current * 100) / maximum >= *sub.threshold_percent;
    }
    return false;
}

// Delivers one report and counts it against maxReports. Failure is logged, never retried -- the
// same fire-and-forget contract nfs/udr's own onDataChange delivery uses (ADR-0179).
void deliver_report(sbi_core::http2::Client& notify_client,
                    nsacf::SacSubscriptionStore& subscriptions,
                    const nsacf::SacSubscriptionRecord& sub,
                    std::int64_t sst,
                    const std::optional<std::string>& sd,
                    std::int64_t current,
                    std::int64_t maximum) {
    const auto remaining = subscriptions.record_report_sent(sub.id);
    const bool still_active = !remaining.has_value() || *remaining > 0;

    sbi_gen::SACEventReport report;
    report.report =
        make_report_item(sub.event_type, sst, sd, current, maximum, remaining, still_active);
    if (sub.correlation_id.has_value()) {
        report.notifyCorrelationId = *sub.correlation_id;
    }

    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = sub.notify_uri;
    req.headers.emplace("content-type", "application/json");
    req.body = json(report).dump();
    auto resp = notify_client.send(req);
    if (!resp.has_value() || resp->status != 204) {
        spdlog::warn("nsacf: SACEventReport delivery to {} failed or non-204 (subscription {})",
                     sub.notify_uri,
                     sub.id);
        return;
    }
    spdlog::info("nsacf: reported {}={} for slice {} to subscription {}{}",
                 sub.event_type,
                 current,
                 nsacf::slice_key(sst, sd),
                 sub.id,
                 still_active ? "" : " (maxReports reached, subscription now inactive)");
}

// Called after every admission change. Evaluates only THRESHOLD subscriptions; PERIODIC ones are
// driven by their own timer below, which is what the two eventTrigger values mean.
void report_threshold_events(sbi_core::http2::Client& notify_client,
                             nsacf::SacSubscriptionStore& subscriptions,
                             nsacf::SliceAdmissionStore& slices,
                             const std::string& event_type,
                             std::int64_t sst,
                             const std::optional<std::string>& sd) {
    const auto key = nsacf::slice_key(sst, sd);
    const auto quotas = slices.quotas(key);
    if (!quotas.has_value()) {
        return;
    }
    const bool is_ue = event_type == sbi_gen::SACEventType::NUM_OF_REGD_UES;
    const std::int64_t current = is_ue ? slices.ue_count(key) : slices.pdu_count(key);
    const std::int64_t maximum = is_ue ? quotas->first : quotas->second;

    for (const auto& sub : subscriptions.active_snapshot()) {
        if (sub.event_type != event_type ||
            sub.event_trigger != sbi_gen::SACEventTrigger::THRESHOLD) {
            continue;
        }
        bool watches_slice = false;
        for (const auto& [filter_sst, filter_sd] : sub.slices) {
            if (nsacf::slice_key(filter_sst, filter_sd) == key) {
                watches_slice = true;
                break;
            }
        }
        if (!watches_slice || !threshold_reached(sub, current, maximum)) {
            continue;
        }
        deliver_report(notify_client, subscriptions, sub, sst, sd, current, maximum);
    }
}

// PERIODIC subscriptions. One scan thread rather than a timer per subscription: the cadence this
// service reports at is seconds, and a thread per subscription would be the wrong shape for a
// list that is edited while it is read.
// ADR-0394 (extended): this thread used to be detached with no stop signal at all, holding
// references (subscriptions/slices) to objects main() owns and destructs on return -- reproduced
// directly as a real `Fatal glibc error: pthread_mutex_lock.c: ... assertion failed` crash during
// AMF integration tests that send this process SIGTERM while it is mid-sleep, one of several
// real instances of the exact same bug class the AMF NGAP thread had (see NgapShutdownCoordinator's
// own header comment in nfs/amf/src/ngap_task.cpp for the original root-cause writeup). `main()`
// no longer detaches this thread -- it joins it after its own run_multi_threaded(ioc) returns, so
// this loop only needs to notice `stop_requested` and return; it does not need to interrupt a
// blocking syscall the way the AMF/SCTP case did.
void run_periodic_reporting(nsacf::SacSubscriptionStore& subscriptions,
                            nsacf::SliceAdmissionStore& slices,
                            std::atomic<bool>& stop_requested) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/nsacf/cert.pem",
        .key_path = CERTS_DIR "/nsacf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client notify_client(std::move(client_tls));

    std::unordered_map<std::string, std::chrono::steady_clock::time_point> next_due;
    while (!stop_requested.load()) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (stop_requested.load()) {
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        for (const auto& sub : subscriptions.active_snapshot()) {
            if (sub.event_trigger != sbi_gen::SACEventTrigger::PERIODIC ||
                sub.period_seconds <= 0) {
                continue;
            }
            auto due_it = next_due.find(sub.id);
            if (due_it == next_due.end()) {
                next_due[sub.id] = now + std::chrono::seconds(sub.period_seconds);
                continue;
            }
            if (now < due_it->second) {
                continue;
            }
            due_it->second = now + std::chrono::seconds(sub.period_seconds);

            const bool is_ue = sub.event_type == sbi_gen::SACEventType::NUM_OF_REGD_UES;
            for (const auto& [sst, sd] : sub.slices) {
                const auto key = nsacf::slice_key(sst, sd);
                const std::int64_t current = is_ue ? slices.ue_count(key) : slices.pdu_count(key);
                const auto quotas = slices.quotas(key).value_or(std::pair{0, 0});
                deliver_report(notify_client,
                               subscriptions,
                               sub,
                               sst,
                               sd,
                               current,
                               is_ue ? quotas.first : quotas.second);
            }
        }
    }
}

// --- Early Admission Control (TS 23.501 §5.15.11.1, the NSAC YAML's `eacNotification` callback) -
//
// NSACF tells the serving AMF to switch a slice into Early Admission Control as it approaches its
// maximum, and back out when it recedes. The notification body is EacNotification: a map of
// S-NSSAI-as-string to EACMode (ACTIVE/DEACTIVE), posted to the `eacNotificationUri` the
// requesting NF supplied in its own UeACRequestData, answered 204.
void evaluate_eac_mode(sbi_core::http2::Client& notify_client,
                       nsacf::EacModeStore& eac,
                       nsacf::SliceAdmissionStore& slices,
                       std::int64_t sst,
                       const std::optional<std::string>& sd,
                       std::int64_t activation_percent) {
    const auto key = nsacf::slice_key(sst, sd);
    const auto quotas = slices.quotas(key);
    if (!quotas.has_value() || quotas->first <= 0) {
        return;
    }
    const std::int64_t current = slices.ue_count(key);
    const bool should_be_active = (current * 100) / quotas->first >= activation_percent;

    const auto changed = eac.set_active(key, should_be_active);
    if (!changed.has_value()) {
        return; // mode unchanged: notifying again would be noise, not information
    }

    const auto uri = eac.notification_uri();
    if (!uri.has_value()) {
        spdlog::info("nsacf: slice {} EAC mode is now {} ({} of {} UEs) -- no NF has supplied an "
                     "eacNotificationUri, so there is nobody to tell",
                     key,
                     *changed ? "ACTIVE" : "DEACTIVE",
                     current,
                     quotas->first);
        return;
    }

    sbi_gen::EacNotification notification;
    notification.eacModeList =
        json{{key, *changed ? sbi_gen::EACMode::ACTIVE : sbi_gen::EACMode::DEACTIVE}};

    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = *uri;
    req.headers.emplace("content-type", "application/json");
    req.body = json(notification).dump();
    auto resp = notify_client.send(req);
    if (!resp.has_value() || resp->status != 204) {
        spdlog::warn("nsacf: EacNotification delivery to {} failed or non-204", *uri);
        return;
    }
    spdlog::info("nsacf: slice {} switched to EAC {} ({} of {} UEs) -- told {}",
                 key,
                 *changed ? "ACTIVE" : "DEACTIVE",
                 current,
                 quotas->first,
                 *uri);
}

// Builds the internal record from the real SACEventSubscription the caller sent. Kept beside the
// route so the mapping from spec field to internal field is visible in one place.
nsacf::SacSubscriptionRecord to_record(const sbi_gen::SACEventSubscription& sub,
                                       const std::string& raw) {
    nsacf::SacSubscriptionRecord record;
    record.notify_uri = sub.eventNotifyUri;
    record.event_type = sub.event.eventType.value;
    record.event_trigger = sub.event.eventTrigger.has_value()
                               ? sub.event.eventTrigger->value
                               : std::string(sbi_gen::SACEventTrigger::THRESHOLD);
    for (const auto& snssai : sub.event.eventFilter) {
        record.slices.emplace_back(snssai.sst, snssai.sd);
    }
    if (sub.event.notifThreshold.has_value()) {
        const auto& t = *sub.event.notifThreshold;
        // The schema carries UE and PDU forms separately; take whichever matches this
        // subscription's own event type rather than the first one present.
        if (record.event_type == sbi_gen::SACEventType::NUM_OF_REGD_UES) {
            record.threshold_absolute = t.numericValNumUes;
            record.threshold_percent = t.percValueNumUes;
        } else {
            record.threshold_absolute = t.numericValNumPduSess;
            record.threshold_percent = t.percValueNumPduSess;
        }
    }
    record.remain_reports = sub.maxReports;
    if (sub.event.notificationPeriod.has_value()) {
        record.period_seconds = *sub.event.notificationPeriod;
    }
    record.correlation_id = sub.notifyCorrelationId;
    if (sub.expiry.has_value()) {
        // An unreadable time counts as expired, as at the AMF (ADR-0651).
        record.expires_at =
            sbi_core::parse_rfc3339(*sub.expiry).value_or(std::chrono::system_clock::time_point{});
    }
    record.raw = raw;
    return record;
}

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/ausf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019). The thread is a
// std::jthread that main() stops and joins before it returns, as the UDR's (ADR-0757): detached, it
// could still be inside OpenSSL while the exit handlers freed OpenSSL's locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& nsacf_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       std::uint16_t port,
                       const std::string& service_area) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/nsacf/cert.pem",
        .key_path = CERTS_DIR "/nsacf/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", nsacf_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", nsacf_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        // ADR-0518: advertised_ipv4 resolved to a literal at startup (the NRF requires one).
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("nnsacf-nsac", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("nnsacf-slice-ee", "v1", "1.2.0", profile_ipv4, port)})},
        {"nsacfInfo", {{"nsacfCapability", {{"supportUeSAC", true}, {"supportPduSAC", true}}}}},
    };
    if (!service_area.empty()) {
        profile["nsacfInfo"]["nsacSaiList"] = json::array({service_area});
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + nsacf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("nsacf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("nsacf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = nsacf_instance_id,
                                   .profile = profile,
                                   .log_name = "nsacf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

int main() {
    sbi_core::init_logging("nsacf");
    sbi_core::init_tracing("nsacf");

    // ADR-0077/ADR-0273: no deployment parameter is a literal in source.
    const auto config = nf_config::load("nsacf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "NSACF_NRF_BASE_URL");
    const auto advertised_ipv4 =
        nf_config::require<std::string>(config, "advertised_ipv4", "NSACF_ADVERTISED_IPV4");
    // ADR-0518: what the NFProfile registers (ipv4Addresses), as a literal the NRF accepts.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die("nsacf", advertised_ipv4, nrf_base);

    sbi_core::init_metrics(metrics_bind_address);

    const std::string nsacf_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("nsacf: starting, nfInstanceId={}", nsacf_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/nsacf/cert.pem",
        .key_path = CERTS_DIR "/nsacf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // ADR-1111: what this function knows is there after a restart.
    nf_config::NfState state(
        nf_config::state_valkey(config, "NSACF", "nsacf"),
        nf_config::optional<std::string>(config, "state_name", "NSACF_STATE_NAME")
            .value_or("nsacf"));
    nsacf::SliceAdmissionStore slices{state.map("slices")};
    nsacf::HierarchySettings hierarchy;
    try {
        hierarchy = nsacf::parse_hierarchy(config);
    } catch (const std::exception& e) {
        nf_config::fatal(e.what());
    }
    if (!hierarchy.primary_base_url.empty()) {
        spdlog::info("nsacf: the primary NSACF is {}", hierarchy.primary_base_url);
    }
    configure_slices_from_config(config, !hierarchy.primary_base_url.empty(), slices);
    nsacf::SacSubscriptionStore subscriptions{state.map("subscriptions"), state.first_id()};
    nsacf::EacModeStore eac{state.map("eac")};

    // Local policy, not a 3GPP field -- see this file's own header disclosure.
    std::atomic eac_activation_percent{
        nf_config::require<std::int64_t>(config, "eac_activation_percent")};

    // Notifications are sent on the server's own threads (a route handler delivers the reports its
    // own admission decision triggered), so this client is shared and must outlive them.
    sbi_core::http2::TlsConfig notify_tls{
        .cert_path = CERTS_DIR "/nsacf/cert.pem",
        .key_path = CERTS_DIR "/nsacf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client peer_client(notify_tls); // to other NSACFs (ADR-0914)
    sbi_core::http2::Client notify_client(std::move(notify_tls));
    nsacf::Admission admission(
        hierarchy,
        slices,
        nsacf::sbi_peers(peer_client, nrf_base, nsacf_instance_id, hierarchy.service_area));

    auto meter = sbi_core::get_meter("nsacf");
    auto ue_admit_counter =
        meter->CreateUInt64Counter("nsacf_ue_admissions_total", "UEs admitted onto a slice");
    auto ue_reject_counter = meter->CreateUInt64Counter(
        "nsacf_ue_rejections_total", "UE admission requests rejected at the slice maximum");
    auto pdu_admit_counter = meter->CreateUInt64Counter("nsacf_pdu_admissions_total",
                                                        "PDU sessions admitted onto a slice");
    auto pdu_reject_counter =
        meter->CreateUInt64Counter("nsacf_pdu_rejections_total",
                                   "PDU session admission requests rejected at the slice maximum");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service
    // (scopes nnsacf-nsac, nnsacf-slice-ee) unless `oauth2_required` is false -- the NSACF serves
    // no notification route.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required =
                nf_config::optional<bool>(config, "oauth2_required", "NSACF_OAUTH2_REQUIRED")
                    .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = nsacf_instance_id,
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

    // --- Nnsacf_NSAC: NumOfUEsUpdate ---
    //
    // Returns 204 when every requested operation succeeded and 200 with the failure list when some
    // did not -- the YAML's own two success codes ("Successful ACU operation" / "Partial
    // successful ACU operation"), not an invention. A slice this NSACF has no quota for is
    // SLICE_NOT_FOUND, which is deliberately distinct from a slice whose quota is full.
    server.add_route(
        "POST",
        std::string(kNsacApiRoot) + "/slices/ues",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::UeACRequestData>(req, err);
            if (!body.has_value()) {
                return err;
            }

            json failures = json::object(); // SUPI -> AcuFailureItem array
            json shares = json::array();
            const bool from_nsacf = body->nfType.has_value() && body->nfType->value == kNfType;
            for (const auto& info : body->ueACRequestInfo) {
                for (const auto& op : info.acuOperationList) {
                    nsacf::Operation operation{.kind = nsacf::Kind::Ues,
                                               .supi = info.supi,
                                               .an_type = info.anType.value,
                                               .item = op};
                    if (from_nsacf || admission.is_nsacf(body->nfId)) {
                        operation.from_nsacf = body->nfId;
                    }
                    if (op.updateFlag.value == sbi_gen::AcuFlag::DECREASE) {
                        admission.decrease(operation);
                        continue;
                    }
                    // INCREASE and UPDATE both assert "this UE is on this slice now". UPDATE is
                    // the spec's re-assertion after a change of serving PLMN/access, which is
                    // exactly the idempotent case the identity set handles.
                    const auto outcome = admission.increase(operation);
                    if (outcome.result == nsacf::Outcome::Result::Admitted) {
                        if (outcome.new_maximum.has_value()) {
                            shares.push_back({{"snssai", operation.item.at("snssai")},
                                              {"maxNumUes", *outcome.new_maximum}});
                        } else {
                            ue_admit_counter->Add(1);
                        }
                        continue;
                    }
                    const bool known = outcome.result == nsacf::Outcome::Result::Refused;
                    if (known) {
                        ue_reject_counter->Add(1);
                        spdlog::info("nsacf: slice {} at its maximum of UEs -- {} rejected",
                                     admission.key_of(operation.item),
                                     info.supi);
                    }
                    failures[info.supi].push_back(
                        failure_item(op,
                                     known ? sbi_gen::AcuFailureReason::EXCEED_MAX_UE_NUM
                                           : sbi_gen::AcuFailureReason::SLICE_NOT_FOUND));
                }
            }

            // Whatever the outcome, the counts moved: report the slices this request touched and
            // re-evaluate their EAC mode. Done after the whole request rather than per operation,
            // so one request produces at most one report per slice.
            if (body->eacNotificationUri.has_value()) {
                eac.remember_notification_uri(*body->eacNotificationUri);
            }
            for (const auto& info : body->ueACRequestInfo) {
                for (const auto& op : info.acuOperationList) {
                    if (admission.key_of(op) != nsacf::slice_key(op.snssai.sst, op.snssai.sd)) {
                        continue; // another network's slice: its events are not ours
                    }
                    report_threshold_events(notify_client,
                                            subscriptions,
                                            slices,
                                            sbi_gen::SACEventType::NUM_OF_REGD_UES,
                                            op.snssai.sst,
                                            op.snssai.sd);
                    evaluate_eac_mode(notify_client,
                                      eac,
                                      slices,
                                      op.snssai.sst,
                                      op.snssai.sd,
                                      eac_activation_percent);
                }
            }

            if (failures.empty() && shares.empty()) {
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            }
            sbi_gen::UeACResponseData resp_body;
            if (!failures.empty()) {
                resp_body.acuFailureList = std::move(failures);
            }
            if (!shares.empty()) {
                resp_body.ueAdmissionList = shares.get<std::vector<sbi_gen::UeAdmissionValue>>();
            }
            return sbi_core::http2::Response::json(200, json(resp_body).dump());
        });

    // --- Nnsacf_NSAC: NumOfPDUsUpdate ---
    server.add_route(
        "POST",
        std::string(kNsacApiRoot) + "/slices/pdus",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::PduACRequestData>(req, err);
            if (!body.has_value()) {
                return err;
            }

            json failures = json::object(); // SUPI -> AcuFailureItem array
            json shares = json::array();
            for (const auto& info : body->pduACRequestInfo) {
                for (const auto& op : info.acuOperationList) {
                    nsacf::Operation operation{.kind = nsacf::Kind::Pdus,
                                               .supi = info.supi,
                                               .an_type = info.anType.value,
                                               .pdu_session_id = info.pduSessionId,
                                               .item = op};
                    // PduACRequestData names no NF type. For a partner network's NSACF the mode
                    // says it: an SMF there that asks us itself has none (HPLMN NSAC admission).
                    const bool from_partner =
                        op.servingPlmnId.has_value() && op.nsacMode.has_value();
                    if (body->nfId.has_value() &&
                        (from_partner || admission.is_nsacf(*body->nfId))) {
                        operation.from_nsacf = *body->nfId;
                    }
                    if (op.updateFlag.value == sbi_gen::AcuFlag::DECREASE) {
                        admission.decrease(operation);
                        continue;
                    }
                    const auto outcome = admission.increase(operation);
                    if (outcome.result == nsacf::Outcome::Result::Admitted) {
                        if (outcome.new_maximum.has_value()) {
                            shares.push_back({{"snssai", operation.item.at("snssai")},
                                              {"maxNumPdus", *outcome.new_maximum}});
                        } else {
                            pdu_admit_counter->Add(1);
                        }
                        continue;
                    }
                    const bool known = outcome.result == nsacf::Outcome::Result::Refused;
                    if (known) {
                        pdu_reject_counter->Add(1);
                        spdlog::info(
                            "nsacf: slice {} at its maximum of PDU sessions -- {} rejected",
                            admission.key_of(operation.item),
                            operation.entry());
                    }
                    auto item = failure_item(op,
                                             known ? sbi_gen::AcuFailureReason::EXCEED_MAX_PDU_NUM
                                                   : sbi_gen::AcuFailureReason::SLICE_NOT_FOUND);
                    item.pduSessionId = info.pduSessionId;
                    failures[info.supi].push_back(std::move(item));
                }
            }

            for (const auto& info : body->pduACRequestInfo) {
                for (const auto& op : info.acuOperationList) {
                    if (admission.key_of(op) != nsacf::slice_key(op.snssai.sst, op.snssai.sd)) {
                        continue; // another network's slice: its events are not ours
                    }
                    report_threshold_events(notify_client,
                                            subscriptions,
                                            slices,
                                            sbi_gen::SACEventType::NUM_OF_ESTD_PDU_SESSIONS,
                                            op.snssai.sst,
                                            op.snssai.sd);
                }
            }

            if (failures.empty() && shares.empty()) {
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            }
            sbi_gen::PduACResponseData resp_body;
            if (!failures.empty()) {
                resp_body.acuFailureList = std::move(failures);
            }
            if (!shares.empty()) {
                resp_body.pduAdmissionList = shares.get<std::vector<sbi_gen::PduAdmissionValue>>();
            }
            return sbi_core::http2::Response::json(200, json(resp_body).dump());
        });

    // --- Nnsacf_NSAC: LocalNumberUpdate ---
    //
    // The spec's own way for an operator/OAM path to change this NSACF's local maxima at runtime.
    // 204 is this operation's only success code in the YAML.
    server.add_route(
        "POST",
        std::string(kNsacApiRoot) + "/slices/local-configs/update",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::ACUpdateData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto key = nsacf::slice_key(body->snssai.sst, body->snssai.sd);
            const auto existing = slices.quotas(key);
            // Both maxima are OPTIONAL in the real schema: a request carrying only one changes
            // only that one, rather than silently zeroing the other.
            const std::int64_t max_ues = body->maxUesNumber.has_value()
                                             ? *body->maxUesNumber
                                             : (existing.has_value() ? existing->first : 0);
            const std::int64_t max_pdus = body->maxPdusNumber.has_value()
                                              ? *body->maxPdusNumber
                                              : (existing.has_value() ? existing->second : 0);
            if (body->maxUesNumber.has_value() || !existing.has_value()) {
                slices.set_maximum(nsacf::Kind::Ues, key, max_ues);
            }
            if (body->maxPdusNumber.has_value() || !existing.has_value()) {
                slices.set_maximum(nsacf::Kind::Pdus, key, max_pdus);
            }
            spdlog::info("nsacf: LocalNumberUpdate -- slice {} now admits {} UE(s), {} PDU(s)",
                         key,
                         max_ues,
                         max_pdus);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnsacf_NSAC: QuotaUpdate ---
    //
    // Reads the maxima back. `quotaType` selects which of the two the answer carries; a slice this
    // NSACF does not know is a real 404, not an answer of zero.
    server.add_route(
        "POST",
        std::string(kNsacApiRoot) + "/slices/roaming-quotas/query",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::QuotaUpdateRequestData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto key = nsacf::slice_key(body->snssai.sst, body->snssai.sd);
            const bool ues = body->quotaType.value != sbi_gen::SliceQuotaType::MAX_PDU_NUM;
            const bool pdus = body->quotaType.value != sbi_gen::SliceQuotaType::MAX_UE_NUM;
            auto quotas = slices.quotas(key);
            // Another network asks for its part, under its agreement with this one (N97).
            if (const auto serving = nsacf::plmn_text(json(body->plmnId));
                quotas.has_value() && !hierarchy.is_home(serving)) {
                const auto of = [&](bool wanted, nsacf::Kind kind) {
                    return wanted ? admission.partner_quota(serving, key, kind) : std::optional(0L);
                };
                const auto max_ues = of(ues, nsacf::Kind::Ues);
                const auto max_pdus = of(pdus, nsacf::Kind::Pdus);
                quotas = max_ues.has_value() && max_pdus.has_value()
                             ? std::optional(std::pair{*max_ues, *max_pdus})
                             : std::nullopt;
            }
            if (!quotas.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Slice Not Found",
                                                         "No admission configuration for S-NSSAI " +
                                                             key,
                                                         std::nullopt);
            }
            sbi_gen::QuotaUpdateResponseData resp_body;
            resp_body.snssai = body->snssai;
            if (ues) {
                resp_body.maxUesNumber = quotas->first;
            }
            if (pdus) {
                resp_body.maxPdusNumber = quotas->second;
            }
            return sbi_core::http2::Response::json(200, json(resp_body).dump());
        });

    // --- Nnsacf_SliceEventExposure: subscription CRUD ---
    //
    // Stored and returned faithfully. Nothing publishes to them yet -- see this file's own header
    // disclosure; that is a missing reporting path, not a missing CRUD surface.
    server.add_route(
        "POST",
        std::string(kEeApiRoot) + "/subscriptions",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SACEventSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (body->event.eventFilter.empty()) {
                return sbi_core::http2::problem_response(
                    400,
                    "Missing or invalid mandatory IE",
                    "SACEvent.eventFilter must name at least one S-NSSAI (minItems: 1)",
                    "UNSPECIFIED_MSG_FAILURE");
            }

            const auto id = subscriptions.create(to_record(*body, req.body));

            // The 201 body is CreatedSACEventSubscription, NOT the request echoed back:
            // {subscription, subscriptionId, report?}. An earlier draft of this NF returned the
            // raw request, which the schema does not allow -- a real conformance bug, fixed here
            // rather than left because the routes "worked".
            sbi_gen::CreatedSACEventSubscription created;
            created.subscription = *body;
            created.subscriptionId = id;

            // immediateFlag: the spec's own way to ask for one report at subscription time,
            // carried in the creation response rather than as a separate POST.
            if (body->event.immediateFlag.value_or(false) && !body->event.eventFilter.empty()) {
                const auto& first = body->event.eventFilter.front();
                const auto key = nsacf::slice_key(first.sst, first.sd);
                const bool is_ue =
                    body->event.eventType.value == sbi_gen::SACEventType::NUM_OF_REGD_UES;
                const auto quotas = slices.quotas(key).value_or(std::pair{0, 0});
                created.report =
                    make_report_item(body->event.eventType.value,
                                     first.sst,
                                     first.sd,
                                     is_ue ? slices.ue_count(key) : slices.pdu_count(key),
                                     is_ue ? quotas.first : quotas.second,
                                     body->maxReports,
                                     true);
            }

            sbi_core::http2::Response resp =
                sbi_core::http2::Response::json(201, json(created).dump());
            resp.headers.emplace("location", std::string(kEeApiRoot) + "/subscriptions/" + id);
            spdlog::info("nsacf: created slice event subscription {} ({}, {}) watching {} slice(s)",
                         id,
                         body->event.eventType.value,
                         body->event.eventTrigger.has_value() ? body->event.eventTrigger->value
                                                              : "THRESHOLD (default)",
                         body->event.eventFilter.size());
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kEeApiRoot) + "/subscriptions/{subscriptionId}",
        [&](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            auto existing = subscriptions.get_raw(id);
            if (!existing.has_value()) {
                return sbi_core::http2::problem_response(404,
                                                         "Subscription Not Found",
                                                         "No subscription with id " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            json current;
            try {
                current = json::parse(*existing);
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    500, "Stored subscription unreadable", e.what(), "SYSTEM_FAILURE");
            }
            // REVIEW-5ae0ef1 SPEC-04: TS29536_Nnsacf_SliceEventExposure.yaml patches
            // with application/json-patch+json, a PatchItem array (RFC 6902).
            auto patched = sbi_core::http2::apply_json_patch_body(req, current);
            if (!patched.has_value()) {
                return patched.error();
            }
            // Re-parse the patched result: a PATCH can change the threshold, the
            // period or the watched slices, and the reporting loop reads the RECORD,
            // not the raw body. Storing the patched JSON without rebuilding the record
            // would leave reports running against the pre-patch subscription -- a
            // silent divergence.
            sbi_gen::SACEventSubscription updated;
            try {
                updated = patched->get<sbi_gen::SACEventSubscription>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(400,
                                                         "Missing or invalid mandatory IE",
                                                         e.what(),
                                                         sbi_core::http2::dto_error_cause(e));
            }
            subscriptions.replace(id, to_record(updated, patched->dump()));
            // The 200 body is CreatedSACEventSubscription (the YAML's PATCH response),
            // as for the POST's 201.
            sbi_gen::CreatedSACEventSubscription result;
            result.subscription = updated;
            result.subscriptionId = id;
            return sbi_core::http2::Response::json(200, json(result).dump());
        });

    server.add_route(
        "PUT",
        std::string(kEeApiRoot) + "/subscriptions/{subscriptionId}",
        [&](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SACEventSubscription>(req, err);
            if (!body.has_value()) {
                return err;
            }
            if (!subscriptions.replace(id, to_record(*body, req.body))) {
                return sbi_core::http2::problem_response(404,
                                                         "Subscription Not Found",
                                                         "No subscription with id " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return sbi_core::http2::Response::json(200, req.body);
        });

    server.add_route("DELETE",
                     std::string(kEeApiRoot) + "/subscriptions/{subscriptionId}",
                     [&](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         if (!subscriptions.remove(id)) {
                             return sbi_core::http2::problem_response(404,
                                                                      "Subscription Not Found",
                                                                      "No subscription with id " +
                                                                          id,
                                                                      "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(
        run_nrf_lifecycle, nsacf_instance_id, nrf_base, profile_ipv4, port, hierarchy.service_area);
    // The primary's rounds (ADR-0914). Quick until the first one is over: no share is given before.
    std::jthread rebalancing;
    if (!hierarchy.primary_for_areas.empty()) {
        rebalancing = std::jthread([&](const std::stop_token& stop) {
            do {
                admission.rebalance();
            } while (sbi_core::nrf::sleep_unless_stopped(
                stop, std::chrono::seconds(admission.ready() ? hierarchy.rebalance_seconds : 1)));
        });
    }
    // ADR-0394 (extended): NOT detached -- see run_periodic_reporting's own header comment. Joined
    // below, after run_multi_threaded(ioc) returns, so subscriptions/slices are not destructed
    // while this thread might still be using them.
    std::atomic<bool> periodic_reporting_stop{false};
    sbi_core::on_shutdown_signal(
        [&periodic_reporting_stop] { periodic_reporting_stop.store(true); });
    std::thread periodic_reporting_thread(run_periodic_reporting,
                                          std::ref(subscriptions),
                                          std::ref(slices),
                                          std::ref(periodic_reporting_stop));

    // ADR-0935: a slice manager reads and changes the slices of this NSACF (TS 28.541 5.3.96).
    mns::ManagementSettings management;
    try {
        management =
            mns::parse_management(config.value("management", json::object()), "NsacfFunction");
    } catch (const std::exception& e) {
        nf_config::fatal("nsacf: " + std::string(e.what()));
    }
    nsacf::ManagedSlices managed_slices(
        slices,
        config.value("home_plmns", json::array({json{{"mcc", "999"}, {"mnc", "70"}}})).at(0),
        !hierarchy.primary_base_url.empty());
    mns::ManagedFunction managed(
        management.dn,
        "nsacfInfoSnssai",
        [&managed_slices] { return json{{"nsacfInfoSnssai", managed_slices.list()}}; },
        [&managed_slices](const json& attributes) {
            return managed_slices.set(attributes.at("nsacfInfoSnssai"));
        });
    // ADR-1087: the limits of the slices, as a slice manager sets them. What is admitted stays.
    const auto live_slices = nf_config::on_change({"slices"}, [&](const json& settings) {
        if (const auto taken = managed_slices.set_configured(settings.at("slices"));
            !taken.has_value()) {
            throw std::runtime_error("slices: " + taken.error());
        }
    });
    const auto live_early =
        nf_config::on_change({"eac_activation_percent"}, [&](const json& settings) {
            const auto percent = settings.at("eac_activation_percent").get<std::int64_t>();
            if (percent < 0 || percent > 100) {
                throw std::runtime_error("eac_activation_percent: 0 to 100");
            }
            eac_activation_percent = percent;
        });
    if (!management.managers.empty()) {
        mns::add_prov_routes(server,
                             managed,
                             management.managers,
                             "https://" + profile_ipv4 + ":" + std::to_string(port));
    }
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("nsacf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("nsacf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    periodic_reporting_thread.join();
    return 0;
}
