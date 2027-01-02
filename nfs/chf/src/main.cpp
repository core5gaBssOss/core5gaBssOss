// nfs/chf: CHF (Charging Function), Nchf_ConvergedCharging service (TS 32.291).
// Source: specs/5G_APIs-REL-19/TS32291_Nchf_ConvergedCharging.yaml
// (commit bca84b60a37773133bcae97e5c6c0d10a93b47b6). Phase 4's first NF (CLAUDE.md's charging
// domain).
//
// Scope, in three approved stages:
// - Stage 0/1 (ADR-0044): Nchf_ConvergedCharging_Create -- POST /chargingdata. Real request
//   parsing, real ChargingDataRef allocation, a schema-valid ChargingDataResponse. Also builds and
//   logs a TM Forum SID Individual for the subscriber (docs/CHARGING_MAPPING.md, ADR-0045).
// - ADR-0046: Nchf_ConvergedCharging_Release -- POST /chargingdata/{ChargingDataRef}/
//   release. Validates the ref is a real, still-active one (404 if not), returns 204 per spec.
// - ADR-0048: a real rating engine. CHF is now a real HTTP client of bss/product-catalog
//   (ADR-0047) -- when a request's multipleUnitUsage carries a ratingGroup, CHF looks up the
//   ProductOfferingPrice whose own real `ratingGroup` characteristic matches it (UPDATE, ADR-0072:
//   originally just picked the first Active/isSellable offering regardless of ratingGroup, a real
//   correctness gap fixed this turn -- see build_rating_grant's own comment), converts its
//   unitOfMeasure into a real GrantedUnit, and returns it in multipleUnitInformation along with
//   real quota-policy fields (validityTime/quotaHoldingTime/*QuotaThreshold) read from that same
//   price's own characteristics. See build_rating_grant's own comment for the real conversion
//   details.
//
// - ADR-0050 Stage 4: Nchf_ConvergedCharging_Update -- POST /chargingdata/{ChargingDataRef}/
//   update. Validates the ref is still active (404 if not, same convention as Release), logs the
//   real reported usage (multipleUnitUsage[].usedUnitContainer[]) SMF's Stage 3 code now genuinely
//   sends, and re-authorizes: issues a fresh GrantedUnit from the same catalog-lookup rating engine
//   Create already uses. Disclosed, real simplifications, not silently different from a real OCS:
//   no balance/wallet deduction against what was already consumed (no such store exists yet, see
//   docs/CHARGING_MAPPING.md's TMF654 gap note); does not differentiate a Volume-Threshold report
//   from a Volume-Quota-exhaustion report (SMF's own Stage 3 code doesn't yet forward that
//   distinction as a real Trigger in the request body either -- a real, disclosed gap on the SMF
//   side, not fixed by this stage).
//
// - P4.2 (CHARGING_PROMPT.md/ADR-0055), starting this turn: two real 3GPP-defined sibling
//   services, hosted under this same CHF binary --
//     * Nchf_OfflineOnlyCharging (TS 32.291): Create/Update/Release, mirroring
//       ConvergedCharging's own shape but with NO rating-engine call (its ChargingDataResponse
//       schema carries no multipleUnitInformation/grantedUnit field at all -- confirmed directly
//       against the vendored YAML, not assumed).
//     * Nchf_SpendingLimitControl (TS 29.594): Subscribe/Update/Unsubscribe
//       (POST/PUT/DELETE /subscriptions) -- CHF is the real SERVER here (PCF subscribes TO CHF,
//       confirmed directly against the YAML, correcting an initial assumption that this would be
//       a CHF-as-PCF-client integration). The real statusNotification/subscriptionTermination
//       callbacks (CHF as client, POSTing to the subscriber's notifUri) are sent: a status change
//       by the operator (ADR-0072) or by the subscriber's own spending (`policy_counters`,
//       ADR-0833), a termination when the operator removes the subscriber (ADR-0833).
//   Real, disclosed rename that came with adding OfflineOnlyCharging's YAML: it independently
//   defines its own `ChargingDataRequest`/`ChargingDataResponse`/`MultipleUnitUsage`/
//   `UsedUnitContainer`/`NFIdentification`/`NodeFunctionality` schema names, colliding with
//   ConvergedCharging's own (two real, independent 3GPP services that happen to reuse type names
//   for different shapes) -- sbi-codegen's existing collision-disambiguation (ADR-0010) suffixed
//   BOTH sides with their source service name, so every reference in this file and
//   nfs/smf/src/main.cpp changed from e.g. `sbi_gen::ChargingDataRequest` to
//   `sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging`. Mechanical, verified (full rebuild +
//   146/146 tests, including the real SMF<->CHF integration test), not a functional change.
//
// - P4.5 (ADR-0059/ADR-0060), Diameter Gy: CHF is now also a real Diameter server (RFC 6733 +
//   RFC 4006 DCC), diameter_server.cpp, listening alongside the HTTP/2 SBI server on the same
//   process. CER/CEA capability exchange (Stage 1-2), then real CCR-Initial/Update/Termination
//   dispatched to the exact same rating/reservation/CDR/audit code
//   Nchf_ConvergedCharging_Create/Update/Release below call (charging_engine.hpp's
//   charge_one_usage/finalize_subscriber_balance) -- the single-code-path property
//   CHARGING_PROMPT.md's P4.5 explicitly requires, live-verified by charging an identical usage
//   event via both protocols and confirming an identical GrantedUnit/cost/RatingDecision result.
//
// Deliberately still deferred, not dropped: the Nchf_ConvergedCharging chargingNotification
// callback (real trigger condition -- e.g. server-initiated reauthorization -- doesn't exist yet),
// and N41/N42 (AMF) wiring (AMF has no real UE Registration procedure in this codebase yet to
// trigger a charging call from -- no NGAP/NAS stack exists; a separate, much larger plan for that
// is drafted but not started). See docs/DECISIONS.md ADR-0044/ADR-0046/ADR-0048/ADR-0050/ADR-0055.
//
// Disclosed simplifications, stated up front:
// - Rating from the products a customer bought is ADR-0850 (`customer_products`, off by default).
// Off,
//   the rating engine grants from the first Active and sellable ProductOffering that matches. With
//   no match, Create still succeeds with an empty grant.
// - ChargingDataResponse's invocationSequenceNumber is set by echoing the request's own value.
//   TS32291_Nchf_ConvergedCharging.yaml carries no per-field description text distinguishing
//   "echo the request's sequence" from "CHF assigns its own independent sequence" for this field,
//   and no normative TS 32.291 prose is vendored in this repo to check -- echoing the request's
//   value is the least-invented choice (no independent CHF-side sequencing semantics assumed) and
//   disclosed here rather than picked silently.
// - Real Redis/Valkey persistence (CHARGING_PROMPT.md entity E3's "recoverable across restarts"
//   requirement, docs/DATA_MODEL.md's own persistence assignment). `OfflineChargingDataStore`
//   still only tracks active-ref existence (real, disclosed, unchanged gap: no genuine offline-
//   session content is stored). `ChargingDataStore` now DOES hold real content (P4.3/ADR-0057):
//   the session's SUPI and running reserved-balance total, both needed for the real ABMF
//   integration below -- see stores.hpp's own header comment.
// - P4.3 (ADR-0056/0057): CHF's rating engine now makes real Nchf-ConvergedCharging grants
//   contingent on a real balance reservation against bss/balance-management (ADR-0056) --
//   closing the "no balance/wallet deduction against what was already consumed" gap disclosed
//   since ADR-0048/0050. Create/Update reserve the granted price's real monetary cost against a
//   Bucket keyed by the request's SUPI (this project's own disclosed convention -- no real
//   customer-to-bucket provisioning system exists); a grant is only included in the response if
//   the reservation succeeds. Release finalizes the session's full reserved total as a real
//   permanent debit and unreserves the same amount. Disclosed, real simplification: finalization
//   is for the FULL session total, not proportional to SMF's actually-reported usage
//   (usedUnitContainer) -- a real per-usage proportional refund is deferred, not fabricated as
//   more sophisticated than it is. See build_rating_grant/reserve_subscriber_balance/
//   finalize_subscriber_balance's own comments for the full reasoning.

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
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>

// docs/DECISIONS.md ADR-0077 -- no hardcoded DB URL/deployment literal in source. This turn only
// retrofits port/metrics_bind_address/nrf_base_url/rating_database_url (the field confirmed
// actively broken this session, see ADR-0084's own disclosure) -- chf_redis_conninfo/
// chf_doris_options/CHF_AI_QUOTA_SIZING_ENABLED/CHF_QUOTA_MODEL_PATH are already
// getenv-overridable but still deferred to a later, CHF-focused sub-turn of task #109 (a real,
// disclosed, deliberately narrower scope than AMF/UDR's own full retrofit -- CHF's own config
// surface is large enough to be its own increment).
#include "nf_config/nf_config.hpp"
#include "nf_config/redis.hpp"
#include "nf_config/redis_router.hpp"

// TS29594_Nchf_SpendingLimitControl's own types now live in TS26510_CommonData_grp.hpp -- see
// stores.hpp's own comment (ADR-0072).
#include "../../../bss/balance-management/src/bill_run.hpp"
#include "TS26510_CommonData_grp.hpp"
#include "TS32291_Nchf_OfflineOnlyCharging.hpp"
#include "billing_items.hpp"
#include "bss_sid/balance.hpp"
#include "bss_sid/party.hpp"
#include "bss_sid/product.hpp"
#include "bss_sid/rating.hpp"
#include "cap_server.hpp"
#include "cdr.hpp"
#include "charging_engine.hpp"
#include "charging_information.hpp"
#include "credit_sessions.hpp"
#include "diameter_core/header.hpp"
#include "diameter_server.hpp"
#include "li_poi.hpp"
#include "one_time_event.hpp"
#include "rating_decision_store.hpp"
#include "rating_evidence.hpp"
#include "repeated_requests.hpp"
#include "spending_counters.hpp"
#include "ss7_core/m3ua_dictionary.hpp"
#include "stores.hpp"
#include "strange_use.hpp"
#include "unit_pooling.hpp"
#include "usage_settlement.hpp"
#include "visited_networks.hpp"

namespace {

// ADR-0295: one optional TPS setting, config file first then environment -- the same precedence
// nf_config::require uses per key. std::nullopt means "not configured", which is what leaves a
// ceiling off; that distinction matters, because 0 means "configured to zero" and is rejected by
// the callers' own `> 0.0` check rather than silently treated as absent.
std::optional<double>
chf_tps_setting(const nlohmann::json& config, const char* key, const char* env_name) {
    if (const char* env = std::getenv(env_name); env != nullptr && *env != '\0') {
        return std::strtod(env, nullptr);
    }
    if (config.contains(key) && !config.at(key).is_null()) {
        return config.at(key).get<double>();
    }
    return std::nullopt;
}

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/chf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/chf/CMakeLists.txt)"
#endif

// P4.5/ADR-0059 Stage 2: real Diameter (Gy) listener, real IANA-assigned port (RFC 6733 §2.1,
// diameter_core::kDiameterTcpPort). Lab-internal identity, disclosed -- no real registered DNS
// realm/enterprise number, matching the same per-NF naming convention already used for TLS cert
// CNs (scripts/gen-lab-pki.sh).
// P4.5/ADR-0061: real CAP (gsmSCF) listener, real IANA-assigned M3UA port (RFC 4666 §1.4.8,
// ss7_core::dictionary::kSctpPort) -- CHF's second, non-SBI real network listener alongside
// Diameter's, same "second real protocol on the same NF" shape.
constexpr const char* kDiameterOriginHost = "chf.5gc-r19.local";
constexpr const char* kDiameterOriginRealm = "5gc-r19.local";
constexpr const char* kNfType = "CHF";
constexpr const char* kApiRoot = "/nchf-convergedcharging/v3";

// TS 29.500 clause 5.2.8 duplicate-request detection: pull the idempotency-key this request
// carries, if any. Absent is the normal case -- the feature is optional for clients too.
std::optional<std::string> idempotency_key_of(const sbi_core::http2::Request& req) {
    // HTTP/2 transmits field names in lowercase (RFC 9113 clause 8.2.1), so a lookup keyed on the
    // specification's own mixed-case spelling never matches -- found the hard way: the first
    // version used kRequestInfo directly and silently detected no duplicates at all. Compared
    // case-insensitively so the header is honoured however the peer cased it.
    static const std::string kName = [] {
        std::string lower(sbi_core::headers::kRequestInfo);
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return lower;
    }();
    for (const auto& [name, value] : req.headers) {
        std::string lowered = name;
        std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (lowered == kName) {
            if (auto key = sbi_core::headers::request_info_idempotency_key(value);
                key.has_value()) {
                return key;
            }
        }
    }
    return std::nullopt;
}

// ADR-0880, TS 29.500 5.2.8: claims the request's key. Returns what to answer when it is a repeat:
// the first one's answer, or "ask again" while the first one is still being worked on. Otherwise
// the request has to be done, and `claim` is held meanwhile.
std::optional<sbi_core::http2::Response>
answer_to_repeat(chf::RepeatedRequests& repeats,
                 const sbi_core::http2::Request& req,
                 std::unique_ptr<chf::RepeatedRequests::Claim>& claim) {
    const auto key = idempotency_key_of(req).value_or("");
    auto arrival = repeats.arrive(key);
    if (arrival.claim) {
        claim = std::move(arrival.claim);
        return std::nullopt;
    }
    if (!arrival.answer) {
        spdlog::warn("chf: request {} came again while the first one is still being worked on",
                     key);
        auto resp = sbi_core::http2::problem_response(503,
                                                      "Service Unavailable",
                                                      "the same request is still being worked on",
                                                      "NF_CONGESTION");
        resp.headers.emplace("retry-after", "1");
        return resp;
    }
    spdlog::info("chf: request {} came again, it gets the first one's answer ({})",
                 key,
                 arrival.answer->status);
    sbi_core::http2::Response resp;
    resp.status = arrival.answer->status;
    if (!arrival.answer->location.empty()) {
        resp.headers.emplace("location", arrival.answer->location);
    }
    if (!arrival.answer->content_type.empty()) {
        resp.headers.emplace("content-type", arrival.answer->content_type);
    }
    resp.body = arrival.answer->body;
    return resp;
}

// Keeps the answer for a repeat of the request.
void keep_answer(chf::RepeatedRequests::Claim& claim, const sbi_core::http2::Response& resp) {
    const auto header = [&](const char* name) {
        const auto it = resp.headers.find(name);
        return it == resp.headers.end() ? std::string() : it->second;
    };
    claim.answered(chf::IdempotentResponse{.status = resp.status,
                                           .location = header("location"),
                                           .content_type = header("content-type"),
                                           .body = resp.body});
}

// Real basePath confirmed directly from TS32291_Nchf_OfflineOnlyCharging.yaml's own `servers`
// block (ADR-0055) -- P4.2.
constexpr const char* kOfflineApiRoot = "/nchf-offlineonlycharging/v1";
// Real basePath confirmed directly from TS29594_Nchf_SpendingLimitControl.yaml's own `servers`
// block (ADR-0055) -- P4.2.
constexpr const char* kSpendingLimitApiRoot = "/nchf-spendinglimitcontrol/v1";
// P4.5/ADR-0060 (Stage 3): kProductCatalogBase/kProductCatalogApiRoot/kBalanceManagementBase/
// kBalanceManagementApiRoot now live in charging_engine.hpp (chf:: namespace) -- shared with
// diameter_server.cpp, not duplicated here.

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Redis/Valkey connection string for CHF's stores (E3 persistence, see stores.hpp).
// ADR-0245 (task #109): the default now lives in config/chf.json, not a string literal here --
// ADR-0077's project-wide rule. CHF_REDIS_URL still overrides at deployment time, exactly as
// before, so deploy/docker/docker-compose.yml and .github/workflows/ci.yml are unaffected.
std::string chf_redis_conninfo(const nlohmann::json& config) {
    return nf_config::require<std::string>(config, "redis_url", "CHF_REDIS_URL");
}

// docs/DECISIONS.md ADR-0444: "single" (default, byte-identical behaviour, ADR-0443's own
// precedent) or "cluster" -- a real Valkey Cluster, routed by nf_config::RedisRouter (promoted
// from UDSF's own store.hpp, ADR-0443).
std::string chf_redis_mode(const nlohmann::json& config) {
    return nf_config::optional<std::string>(config, "redis_mode", "CHF_REDIS_MODE")
        .value_or("single");
}

// P4.4/ADR-0058, migrated ADR-0192: real Doris connection options for CdrWriter. ADR-0245
// (task #109): every default moved to config/chf.json, same rule and same per-key
// CHF_DORIS_* env overrides as before. The config file's shipped values match apache/doris's own
// official all-in-one Docker image (ADR-0192): FE MySQL-protocol port 9030, root user with no
// password -- a real, disclosed lab-only credential shape, same class as this project's own CHF
// PostgreSQL trust-auth precedent (ADR-0060). A real deployment overrides them; there is
// deliberately no in-source fallback if the config file omits a key.
chf::DorisOptions chf_doris_options(const nlohmann::json& config) {
    chf::DorisOptions options;
    options.host = nf_config::require<std::string>(config, "doris_host", "CHF_DORIS_HOST");
    options.port = nf_config::require<std::uint16_t>(config, "doris_port", "CHF_DORIS_PORT");
    options.user = nf_config::require<std::string>(config, "doris_user", "CHF_DORIS_USER");
    options.password =
        nf_config::require<std::string>(config, "doris_password", "CHF_DORIS_PASSWORD");
    options.database =
        nf_config::require<std::string>(config, "doris_database", "CHF_DORIS_DATABASE");
    options.load_urls = nf_config::optional<std::vector<std::string>>(
                            config, "doris_load_urls", "CHF_DORIS_LOAD_URLS")
                            .value_or(options.load_urls); // ADR-0892
    // ADR-0338, ADR-0889: CDR batching. 0 = automatic: on with a journal, off without one.
    options.batch_size =
        nf_config::optional<int>(config, "cdr_batch_size", "CHF_CDR_BATCH_SIZE").value_or(0);
    // ADR-0355: the event bus. All three default to "nothing changes"; CHF_CDR_EVENT_BUS_BROKERS
    // in the environment is the one-line way to turn it on for a lab instance.
    options.event_bus_brokers = nf_config::optional<std::string>(
                                    config, "cdr_event_bus_brokers", "CHF_CDR_EVENT_BUS_BROKERS")
                                    .value_or("");
    options.event_bus_topic =
        nf_config::optional<std::string>(config, "cdr_event_bus_topic", "CHF_CDR_EVENT_BUS_TOPIC")
            .value_or("chf.cdr");
    options.event_bus_flush_timeout_ms = nf_config::require<int>(
        config, "cdr_event_bus_flush_timeout_ms", "CHF_CDR_EVENT_BUS_FLUSH_TIMEOUT_MS");
    options.direct_insert =
        nf_config::optional<bool>(config, "cdr_direct_insert", "CHF_CDR_DIRECT_INSERT")
            .value_or(true);
    options.flush_interval_ms =
        nf_config::optional<int>(config, "cdr_flush_interval_ms", "CHF_CDR_FLUSH_INTERVAL_MS")
            .value_or(1000);
    options.outage_buffer_rows =
        nf_config::optional<int>(config, "cdr_outage_buffer_rows", "CHF_CDR_OUTAGE_BUFFER_ROWS")
            .value_or(options.outage_buffer_rows);
    if (const char* env = std::getenv("CHF_CDR_BATCH_SIZE"); env != nullptr && *env != 0) {
        options.batch_size = std::atoi(env);
    }
    options.journal_dir =
        nf_config::optional<std::string>(config, "cdr_journal_dir", "CHF_CDR_JOURNAL_DIR")
            .value_or("");
    if (options.journal_dir.empty() && options.direct_insert) {
        spdlog::warn("chf: no cdr_journal_dir -- CDRs Doris has not taken yet are lost if this "
                     "process is killed");
    }
    if (options.batch_size > 1 && options.journal_dir.empty()) {
        spdlog::warn("chf: CDR batching ENABLED (batch={}, flush={}ms) -- buffered CDRs are NOT "
                     "durable and are lost if this process is killed. Billing data, not just "
                     "throughput.",
                     options.batch_size,
                     options.flush_interval_ms);
    }
    return options;
}

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as every other
// NF's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019).
// The thread is a std::jthread that main() stops and joins before it returns, as the UDR's
// (ADR-0757): detached, it could still be inside OpenSSL while the exit handlers freed OpenSSL's
// locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& chf_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", chf_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", chf_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    // Every service with routes here, with info.version of its YAML: others find this NF by them,
    // and the NRF grants a token only for a service in the list.
    for (const auto& [name, version, full] :
         {std::array{"nchf-convergedcharging", "v3", "3.3.0"},
          std::array{"nchf-offlineonlycharging", "v1", "1.2.0"},
          std::array{"nchf-spendinglimitcontrol", "v1", "1.4.0"}}) {
        profile["nfServices"].push_back(
            sbi_core::nrf::service_entry(name, version, full, profile_ipv4, port));
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + chf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();

        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("chf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("chf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = chf_instance_id,
                                   .profile = profile,
                                   .log_name = "chf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// ADR-0446 (increment 1, step 3): keeps `chf::CatalogSnapshot` warm. Own dedicated
// `sbi_core::http2::Client` -- same "one Client per thread, never shared across threads" discipline
// `run_nrf_lifecycle` above already established; the route handlers' own `catalog_client` runs on
// the server's io_context thread and must not be touched from here. Refreshes immediately on entry
// (the real startup warm-up: by the time the first real charging request can possibly arrive, this
// thread has already had a head start fetching) and then on a bounded interval forever -- "a
// bounded refresh strategy" per ADR-0445's own plan, not an invented push/version-diff mechanism
// (no TM Forum Hub notification exists to build one against, see ADR-0446).
//
// ADR-0786: ends on a stop request instead of looping forever, so main() can join it before the
// exit handlers clean OpenSSL up (the race ADR-0757 found in the UDR). A refresh in flight
// completes.
void run_catalog_snapshot_refresh(const std::stop_token& stop,
                                  chf::CatalogSnapshot& snapshot,
                                  int interval_seconds) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client refresh_client(std::move(client_tls));
    while (!stop.stop_requested()) {
        if (snapshot.refresh(refresh_client)) {
            spdlog::info("chf: catalog snapshot refreshed (generation={})", snapshot.generation());
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(interval_seconds))) {
            return;
        }
    }
}

} // namespace

int main() {
    const auto config = nf_config::load("chf", CONFIG_DIR);
    // ADR-0339: these two keys had no env override name, so CHF could not be run more than once
    // on a host -- every instance bound the config's port and died with "Address already in use".
    // nf_config's own convention is that ANY key may be overridden by <SERVICE>_<KEY> at
    // deployment time; these were simply missing it. Horizontal instances are a real deployment
    // need (and the CDR writer serializes per process, so a second process is what adds write
    // throughput -- see ADR-0338).
    const auto port = nf_config::require<unsigned short>(config, "port", "CHF_PORT");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address", "CHF_METRICS_BIND_ADDRESS");
    chf::VisitedNetworks visited_networks; // N47, ADR-0919
    try {
        visited_networks = chf::parse_visited_networks(config);
    } catch (const std::exception& e) {
        nf_config::fatal("chf: " + std::string(e.what()));
    }
    const auto sbi_bind_address =
        nf_config::require<std::string>(config, "sbi_bind_address", "CHF_SBI_BIND_ADDRESS");
    const auto nrf_base_url =
        nf_config::require<std::string>(config, "nrf_base_url", "CHF_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "chf",
        nf_config::require<std::string>(config, "advertised_ipv4", "CHF_ADVERTISED_IPV4"),
        nrf_base_url);
    const auto rating_database_url =
        nf_config::require<std::string>(config, "rating_database_url", "CHF_RATING_DATABASE_URL");
    // TS 29.500 clause 5.2.8: "The server may consider an idempotency key as expired after an
    // operator configurable timer." 0 disables duplicate detection entirely, which is a conformant
    // choice -- the clause makes the whole feature optional for servers.
    const auto idempotency_key_ttl_seconds = nf_config::require<int>(
        config, "idempotency_key_ttl_seconds", "CHF_IDEMPOTENCY_KEY_TTL_SECONDS");

    sbi_core::init_logging("chf");
    sbi_core::init_tracing("chf");
    sbi_core::init_metrics(metrics_bind_address);

    const std::string chf_instance_id = sbi_core::generate_uuid_v4();

    // LI IRI-POI (ADR-0488), disabled unless config/chf.json's li_poi.enabled is true; nullptr
    // keeps the CHF's behaviour unchanged, the convention of every POI in this project.
    std::unique_ptr<chf::ChfLiPoi> li_poi;
    if (config.contains("li_poi") && config.at("li_poi").value("enabled", false)) {
        const auto& lp = config.at("li_poi");
        li_poi::Config poi_cfg;
        poi_cfg.x1_bind_address = lp.at("x1_bind_address").get<std::string>();
        poi_cfg.x1_port = lp.at("x1_port").get<std::uint16_t>();
        poi_cfg.ne_identifier = lp.value("ne_identifier", std::string{"chf-poi"});
        poi_cfg.network_function_id = lp.value("network_function_id", chf_instance_id);
        poi_cfg.interception_point_id =
            lp.value("interception_point_id", std::string{"CHF-IRI-POI-1"});
        poi_cfg.mdf2_host = lp.at("mdf2_host").get<std::string>();
        poi_cfg.mdf2_port = lp.at("mdf2_port").get<std::uint16_t>();
        poi_cfg.mdf2_sni = lp.value("mdf2_sni", std::string{});
        poi_cfg.cert_path = CERTS_DIR "/chf/cert.pem";
        poi_cfg.key_path = CERTS_DIR "/chf/key.pem";
        poi_cfg.ca_path = CERTS_DIR "/ca/ca.crt";
        poi_cfg.x1_keepalive_p1_seconds = lp.value("x1_keepalive_p1_seconds", 60);
        poi_cfg.x1_keepalive_p2_seconds = lp.value("x1_keepalive_p2_seconds", 180);
        poi_cfg.x1_keepalive_p3_seconds = lp.value("x1_keepalive_p3_seconds", 300);
        poi_cfg.x1_allow_deactivate_all = lp.value("x1_allow_deactivate_all", true);
        li_poi = std::make_unique<chf::ChfLiPoi>(std::move(poi_cfg));
        li_poi->start();
    }
    spdlog::info("chf: starting, nfInstanceId={}", chf_instance_id);

    // Task #109 (ADR-0274): touch both peer base URLs now so a missing/misspelled key in
    // config/chf.json fails fast at boot, with the resolved path in the message, rather than
    // throwing out of a charging request later. charging_engine caches them in a function-local
    // static, so this is the read that populates it.
    spdlog::info("chf: product catalog at {}, balance management at {}",
                 chf::product_catalog_base(),
                 chf::balance_management_base());

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // Real Redis/Valkey persistence for CHF's stores (E3's "recoverable across restarts" -- see
    // stores.hpp's own header comment). One shared client: sw::redis::Redis pools connections
    // internally and is genuinely thread-safe, confirmed by reading its own header, not the
    // per-store single-connection-behind-a-mutex pattern bss/product-catalog uses for libpqxx
    // (ADR-0054), since libpqxx::connection has no such built-in pooling.
    // sw::redis::Redis connects lazily on first command, so connect_redis_or_die PINGs now and
    // terminates the process if the store is unreachable (architecture-bonded fail-fast rule).
    //
    // docs/DECISIONS.md ADR-0444: cluster mode sizes its own connection pool explicitly (same real
    // reason UDSF's own main.cpp does, ADR-0443: ConnectionPoolOptions::size defaults to 1, which
    // would serialise a whole shard's traffic through one connection if left unset). Single mode
    // is deliberately left untouched -- no pool_size is ever appended there, so its behaviour is
    // byte-identical to before this ADR.
    const auto chf_redis_mode_value = chf_redis_mode(config);
    if (chf_redis_mode_value != "single" && chf_redis_mode_value != "cluster") {
        nf_config::fatal("chf: redis_mode must be \"single\" or \"cluster\", got \"" +
                         chf_redis_mode_value + "\"");
    }
    auto chf_redis_url = chf_redis_conninfo(config);
    std::optional<nf_config::RedisRouter> chf_redis_router_opt;
    if (chf_redis_mode_value == "cluster") {
        const auto redis_pool_size =
            nf_config::optional<int>(config, "redis_pool_size", "CHF_REDIS_POOL_SIZE").value_or(8);
        chf_redis_url += (chf_redis_url.find('?') == std::string::npos ? "?" : "&") +
                         std::string("pool_size=") + std::to_string(redis_pool_size);
        chf_redis_router_opt.emplace(nf_config::connect_redis_cluster_or_die(
            chf_redis_url, "chf", nf_config::redis_auth(config, "CHF")));
    } else {
        chf_redis_router_opt.emplace(nf_config::connect_redis_or_die(
            chf_redis_url, "chf", nf_config::redis_auth(config, "CHF")));
    }
    nf_config::RedisRouter& redis = *chf_redis_router_opt;
    chf::ChargingDataStore charging_data_store(
        redis, std::chrono::seconds(std::max(3600, idempotency_key_ttl_seconds)));
    // ADR-0804 (ADR-0793 option B, stage 2): what Release settles on. Flips together with the
    // SMF/UPF `usage_reporting_mode` (ADR-0803): "cumulative" pairs with "release_figure",
    // "since_last_report" with "sum_of_intervals". See usage_settlement.hpp.
    const auto usage_settlement_mode_value =
        nf_config::optional<std::string>(
            config, "usage_settlement_mode", "CHF_USAGE_SETTLEMENT_MODE")
            .value_or("release_figure");
    const auto parsed_usage_settlement_mode =
        chf::parse_usage_settlement_mode(usage_settlement_mode_value);
    if (!parsed_usage_settlement_mode.has_value()) {
        nf_config::fatal("chf: usage_settlement_mode must be \"release_figure\" or "
                         "\"sum_of_intervals\", got \"" +
                         usage_settlement_mode_value + "\"");
    }
    const chf::UsageSettlementMode usage_settlement_mode = *parsed_usage_settlement_mode;
    chf::UsageIntervalLedger usage_ledger(redis);
    // ADR-0955: how long units granted over Diameter are valid; a Diameter or CAP session without a
    // request for twice that is closed.
    chf::CreditSessions credit_sessions(
        redis,
        std::chrono::seconds(nf_config::optional<int>(config,
                                                      "credit_session_validity_seconds",
                                                      "CHF_CREDIT_SESSION_VALIDITY_SECONDS")
                                 .value_or(900)));
    spdlog::info("chf: usage_settlement_mode = {} (ADR-0804)", usage_settlement_mode_value);
    spdlog::info("chf: at most {} octets are granted at once (0: no limit, ADR-0970)",
                 chf::max_volume_grant());
    // ADR-0848: the rating group of a single SMS, whose request carries none (one_time_event.hpp).
    const auto sms_rating_group =
        nf_config::require<std::int64_t>(config, "sms_rating_group", "CHF_SMS_RATING_GROUP");
    chf::RepeatedRequests repeated_requests(
        redis,
        {.remember = std::chrono::seconds(idempotency_key_ttl_seconds),
         .poll = std::chrono::milliseconds(nf_config::require<int>(
             config, "idempotency_wait_poll_ms", "CHF_IDEMPOTENCY_WAIT_POLL_MS")),
         .wait = std::chrono::milliseconds(nf_config::require<int>(
             config, "idempotency_wait_max_ms", "CHF_IDEMPOTENCY_WAIT_MAX_MS")),
         .claim = std::chrono::seconds(config.value("idempotency_claim_seconds", 10))});
    spdlog::info("chf: detection of repeated requests (TS 29.500 5.2.8) {}, answers are kept {} s",
                 repeated_requests.enabled() ? "on" : "off",
                 idempotency_key_ttl_seconds);
    chf::OfflineChargingDataStore offline_charging_data_store(redis);
    chf::SpendingLimitSubscriptionStore spending_limit_store(redis);
    chf::PolicyCounterConfigStore policy_counter_config_store(redis);

    // ADR-0833: policy counters that follow the subscriber's own spending (TS 23.503 4.3.3.3).
    std::string policy_counters_error;
    auto policy_counters = chf::parse_policy_counters(config, policy_counters_error);
    if (!policy_counters.has_value()) {
        nf_config::fatal("chf: " + policy_counters_error);
    }
    chf::SpendingCounters spending_counters(redis, std::move(*policy_counters));
    policy_counter_config_store.use_spending(&spending_counters);

    // P4.4/ADR-0058: real CDF (CDR generation, TS 32.240/32.296) -- see cdr.hpp's own header for
    // the full disclosure of what this real CDR record is (and is not: not a conformant TS 32.298
    // CDR, that spec isn't vendored -- schema.doris.sql explains why). ADR-0192: CDR storage is
    // Apache Doris.
    chf::CdrWriter cdr_writer(chf_doris_options(config));

    // P14 (ADR-0283): retention-driven archival, OFF by default.
    //
    // Default off deliberately, and not out of caution alone: these are billing records, and a
    // retention window is an operator policy decision (regulatory retention periods differ by
    // jurisdiction). A default that silently deleted CDRs after N days would be this project
    // choosing someone's compliance posture for them.
    const auto cdr_retention_days =
        config.contains("cdr_retention_days") ? config.at("cdr_retention_days").get<int>() : 0;
    const auto cdr_archive_dir = config.contains("cdr_archive_dir")
                                     ? config.at("cdr_archive_dir").get<std::string>()
                                     : std::string("/var/lib/chf/cdr-archive");
    // ADR-0786: declared after cdr_writer, so main()'s return stops and joins it before cdr_writer
    // is destroyed. Detached, it could wake during teardown and call into a destroyed cdr_writer.
    std::jthread cdr_retention;
    if (cdr_retention_days > 0) {
        spdlog::info("chf: CDR retention active -- archiving rows older than {} day(s) to {}",
                     cdr_retention_days,
                     cdr_archive_dir);
        cdr_retention = std::jthread(
            [&cdr_writer, cdr_retention_days, cdr_archive_dir](const std::stop_token& stop) {
                // Hourly. A retention sweep is not time-critical -- a row living an extra hour past
                // its window is a non-event, while a tight loop against the CDR store is not.
                while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::hours(1))) {
                    cdr_writer.apply_retention(cdr_retention_days, cdr_archive_dir);
                }
            });
    }
    // Architecture-bonded rule: a persistence failure must terminate the process, never run
    // degraded (this is the exact bug -- a disconnected CDR store silently dropping writes -- the
    // rule exists to make impossible). In direct-insert mode Doris IS the CDR sink and must be
    // connected; in event-bus mode a broker must be configured as the sink.
    const bool cdr_direct_insert =
        nf_config::optional<bool>(config, "cdr_direct_insert", "CHF_CDR_DIRECT_INSERT")
            .value_or(true);
    const std::string cdr_event_bus_brokers =
        nf_config::optional<std::string>(
            config, "cdr_event_bus_brokers", "CHF_CDR_EVENT_BUS_BROKERS")
            .value_or("");
    if (cdr_direct_insert) {
        if (!cdr_writer.is_connected()) {
            nf_config::fatal("chf: direct-insert CDR mode is configured but Doris (the CDR sink) "
                             "is unreachable, or cdr_journal_dir cannot be used (see above)");
        }
        spdlog::info("chf: connected to Doris (CDF), CDRs are sent every {} ms or {} at a time",
                     cdr_writer.flush_interval().count(),
                     cdr_writer.batch_size());
    } else if (cdr_event_bus_brokers.empty()) {
        nf_config::fatal("chf: no CDR sink -- direct-insert is off and no event-bus brokers are "
                         "configured; CDRs would have nowhere to persist");
    } else {
        spdlog::info("chf: CDR sink is the event bus ({})", cdr_event_bus_brokers);
    }

    // P4.5/ADR-0060 (E5): real RatingDecision audit table -- see rating_decision_store.hpp's own
    // header for the same graceful-degradation design principle CdrWriter already established
    // (ADR-0058): a PostgreSQL outage must never crash or block real-time charging.
    chf::RatingDecisionStore rating_decision_store(
        rating_database_url,
        static_cast<std::size_t>(
            nf_config::require<int>(config, "rating_db_pool_size", "CHF_RATING_DB_POOL_SIZE")));
    if (!rating_decision_store.is_connected()) {
        nf_config::fatal("chf: PostgreSQL (RatingDecision audit store) is unreachable at startup");
    }
    spdlog::info("chf: connected to PostgreSQL (RatingDecision audit, E5)");

    // P4.8 (CHARGING_PROMPT.md Angle 1a, ADR-0074): real ONNX Runtime in-process inference for
    // predictive quota sizing. Real kill switch (CHF_AI_QUOTA_SIZING_ENABLED, default OFF until
    // proven -- see this project's own procedure-list approval) and real model path
    // (CHF_QUOTA_MODEL_PATH, produced by nfs/chf/training/train_quota_sizing.py) -- both getenv-
    // based, same never-hardcode-config precedent as chf_redis_conninfo/chf_doris_options
    // above. Only main.cpp's real HTTP Nchf_ConvergedCharging Create/Update handlers below use
    // this -- Diameter Gy and CAP gsmSCF stay deterministic-only (charging_engine.hpp's own
    // header comment explains why).
    // ADR-0245 (task #109): defaults now in config/chf.json; the same CHF_* env vars still
    // override. Real, disclosed behaviour change: the enable flag is parsed as JSON, so "true"/
    // "false" work as before but a typo now fails fast at startup instead of silently meaning
    // "disabled" -- deliberate, matching nf_config's own stated no-silent-fallback discipline.
    const bool ai_quota_sizing_enabled =
        nf_config::require<bool>(config, "ai_quota_sizing_enabled", "CHF_AI_QUOTA_SIZING_ENABLED");
    const std::string quota_model_path =
        nf_config::require<std::string>(config, "quota_model_path", "CHF_QUOTA_MODEL_PATH");
    // Real, disclosed (ADR-0150): the AI inference latency budget (50000us, raised from the
    // original 5000us after a real observed CI failure on a contended runner -- see
    // ai_inference.hpp's own header comment). ADR-0245 (task #109): the value now lives in
    // config/chf.json rather than being read from an env var against an in-source constant
    // default; CHF_AI_QUOTA_LATENCY_BUDGET_US still overrides. chf::kDefaultAiQuotaLatencyBudget
    // remains AiQuotaSizer's own library-level default for callers that construct one directly
    // (the conformance tests do) -- it is no longer this binary's deployment default.
    const std::chrono::microseconds ai_quota_latency_budget{nf_config::require<std::int64_t>(
        config, "ai_quota_latency_budget_us", "CHF_AI_QUOTA_LATENCY_BUDGET_US")};
    chf::AiQuotaSizer ai_quota_sizer(
        quota_model_path, ai_quota_sizing_enabled, ai_quota_latency_budget);
    // ADR-0528: how far the model may move a grant from its price-configured base. Operator
    // configuration (the GUI's CHF form, schema derived from config/chf.json); 0 < min <= 1 <= max.
    {
        const auto min_m = nf_config::require<double>(
            config, "ai_quota_multiplier_min", "CHF_AI_QUOTA_MULTIPLIER_MIN");
        const auto max_m = nf_config::require<double>(
            config, "ai_quota_multiplier_max", "CHF_AI_QUOTA_MULTIPLIER_MAX");
        if (!(min_m > 0.0 && min_m <= 1.0 && max_m >= 1.0)) {
            nf_config::fatal("chf: ai_quota_multiplier_min/_max must satisfy 0 < min <= 1 <= max");
        }
        ai_quota_sizer.set_multiplier_bounds(min_m, max_m);
    }
    chf::QuotaFeatureStore quota_feature_store(redis);

    // CHF's own client to bss/product-catalog (ADR-0048) -- mTLS only, no OAuth2 (product-catalog
    // has no NRF-issued token source, see ADR-0047). Only ever touched from route handlers, which
    // all run on ioc's single thread -- same "second client safe on the shared ioc thread" pattern
    // ADR-0027 established.
    sbi_core::http2::TlsConfig catalog_client_tls{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client catalog_client(std::move(catalog_client_tls));

    // ADR-0446 (increment 1, step 3): removes build_rating_grant's own N+1
    // GET /productOfferingPrice/{id} loop (ADR-0445 finding #1). Kept warm by its own dedicated
    // background thread (run_catalog_snapshot_refresh, below main()) -- never refreshed from a
    // route handler, so a slow/failed catalog fetch can never block a charging request. A not-yet-
    // ready snapshot is not a startup gate: build_rating_grant falls back to the exact pre-ADR-0446
    // live-fetch behaviour until the first refresh succeeds (see its own comment) -- deliberately
    // NOT another crash-or-503-on-startup path (COMPLIANCE_P1_P15.md blocker 0a already names this
    // class of gap).
    chf::CatalogSnapshot catalog_snapshot;
    const auto catalog_snapshot_refresh_interval_seconds =
        nf_config::optional<std::int64_t>(config,
                                          "catalog_snapshot_refresh_interval_seconds",
                                          "CHF_CATALOG_SNAPSHOT_REFRESH_INTERVAL_SECONDS")
            .value_or(30);

    // P4.3 (ADR-0056/0057): CHF's own client to bss/balance-management -- same mTLS-only, no-OAuth2
    // reasoning as catalog_client above (balance-management, like product-catalog, has no
    // NRF-issued token source).
    sbi_core::http2::TlsConfig balance_client_tls{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client balance_client(std::move(balance_client_tls));

    // ADR-0862: what the balance system did not answer is settled later, on a connection of its
    // own.
    sbi_core::http2::Client settlement_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });

    // ADR-0072 (gap-closure: real N28 end-to-end). CHF's own real client for pushing
    // statusNotification callbacks to subscribers' arbitrary notifUri targets -- same mTLS-only,
    // no-OAuth2 reasoning as catalog_client/balance_client above (the callback target is whichever
    // NF supplied notifUri, not a fixed NRF-discoverable service this project could token-source
    // for generically).
    sbi_core::http2::TlsConfig notify_client_tls{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    chf::SpendingLimitNotifier spending_limit_notifier(
        notify_client_tls, spending_limit_store, policy_counter_config_store);
    sbi_core::http2::Client notify_client(std::move(notify_client_tls));
    if (spending_counters.enabled()) {
        chf::set_spending_observer([&](const std::string& supi, double amount, double in_use) {
            // A counter that cannot be written must not fail the charging request.
            try {
                if (spending_counters.add(supi, amount, in_use)) {
                    spending_limit_notifier.status_changed(supi);
                    // ADR-1004: a price can depend on it, as "counter.<policyCounterId>".
                    for (const auto& counter : spending_counters.counters()) {
                        const auto end = chf::counter_period_end(counter, std::time(nullptr));
                        charging_data_store.facts().set(
                            supi,
                            "counter." + counter.id,
                            spending_counters.status(supi, counter.id).value_or(""),
                            end.has_value() ? std::optional(static_cast<std::int64_t>(*end) * 1000)
                                            : std::nullopt);
                    }
                }
            } catch (const std::exception& e) {
                spdlog::error("chf: policy counters of {} not updated: {}", supi, e.what());
            }
        });
    }

    // ADR-1011: a use that looks strange is stopped until the customer answers, or for a time.
    const auto strange_settings =
        chf::parse_strange_use(config.value("strange_use", json::object()));
    if (!strange_settings.has_value()) {
        nf_config::fatal("chf: strange_use: " + strange_settings.error());
    }
    std::optional<chf::StrangeUse> strange_use;
    if (strange_settings->enabled) {
        const sbi_core::http2::TlsConfig tls{.cert_path = CERTS_DIR "/chf/cert.pem",
                                             .key_path = CERTS_DIR "/chf/key.pem",
                                             .ca_path = CERTS_DIR "/ca/ca.crt"};
        strange_use.emplace(
            *strange_settings,
            charging_data_store.facts(),
            redis,
            chf::send_by_smsc(strange_settings->smsc_base_url, nrf_base_url, chf_instance_id, tls));
        chf::set_refusal_observer(
            [&](const std::string& supi, const std::string& fact, const std::string& message) {
                if (fact != chf::StrangeUse::kFact) {
                    return;
                }
                try { // that the customer is not told must not fail the charging request
                    strange_use->refused(supi, message);
                } catch (const std::exception& e) {
                    spdlog::error("chf: {} is not told: {}", supi, e.what());
                }
            });
    }

    // ADR-0850: rate each customer from the products they bought.
    std::string customer_products_error;
    auto customer_products_config = chf::parse_customer_products(config, customer_products_error);
    if (!customer_products_config.has_value()) {
        nf_config::fatal("chf: " + customer_products_error);
    }
    std::optional<chf::CustomerProducts> customer_products;
    if (customer_products_config->enabled) {
        const auto bases = chf::parse_peer_bases(nf_config::require<std::string>(
            config, "subscriber_management_base_url", "CHF_SUBSCRIBER_MANAGEMENT_BASE"));
        if (bases.empty()) {
            nf_config::fatal("chf: customer_products needs subscriber_management_base_url");
        }
        customer_products.emplace(std::move(*customer_products_config), bases);
        chf::set_customer_products(&*customer_products);
        spdlog::info("chf: customers are rated from the products they bought");
    } else {
        spdlog::info("chf: customer_products is off: every customer is rated from the first "
                     "matching price of the catalogue");
    }
    // ADR-1029. Whether customers are rated from their own products is not changed while sessions
    // run: a session would have two prices.
    const auto live_customer_products = nf_config::on_change(
        {"customer_products"}, [&customer_products](const nlohmann::json& settings) {
            std::string error;
            auto wanted = chf::parse_customer_products(settings, error);
            if (!wanted.has_value()) {
                throw std::runtime_error(error);
            }
            if (wanted->enabled != customer_products.has_value()) {
                throw nf_config::LiveSettings::NeedsRestart(
                    "customer_products.enabled is taken at a restart");
            }
            if (customer_products.has_value()) {
                customer_products->take(std::move(*wanted));
            }
        });

    auto meter = sbi_core::get_meter("chf");

    // ADR-0446: observability for the catalog snapshot -- generation proves the background refresh
    // is actually turning over, not silently frozen; age is the real staleness bound a reader can
    // compare against catalog_snapshot_refresh_interval_seconds. -1 age means no refresh has ever
    // succeeded yet (same "not ready" state build_rating_grant's own live-fetch fallback already
    // handles gracefully -- these gauges are for observability, not a readiness gate).
    auto catalog_snapshot_generation_gauge = meter->CreateInt64ObservableGauge(
        "chf_catalog_snapshot_generation",
        "Number of successful catalog/policy snapshot refreshes since startup");
    catalog_snapshot_generation_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* snapshot = static_cast<chf::CatalogSnapshot*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(snapshot->generation()));
            }
        },
        &catalog_snapshot);
    auto catalog_snapshot_age_gauge = meter->CreateDoubleObservableGauge(
        "chf_catalog_snapshot_age_seconds",
        "Seconds since the catalog/policy snapshot last refreshed successfully, -1 if never");
    catalog_snapshot_age_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* snapshot = static_cast<chf::CatalogSnapshot*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<double>>>(&observer_result)) {
                (*obs)->Observe(snapshot->age_seconds());
            }
        },
        &catalog_snapshot);

    // ADR-0450: real observability for ADR-0449's PgPool hardening -- generation/age had gauges
    // already; exhaustion/in-use never did, anywhere, before this.
    auto rating_db_pool_in_use_gauge = meter->CreateInt64ObservableGauge(
        "chf_rating_db_pool_in_use", "Connections currently leased from the rating-decision pool");
    rating_db_pool_in_use_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* store = static_cast<chf::RatingDecisionStore*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(store->pool_in_use()));
            }
        },
        &rating_decision_store);
    auto rating_db_pool_exhaustion_gauge = meter->CreateInt64ObservableGauge(
        "chf_rating_db_pool_exhaustion_total",
        "Total times the rating-decision pool had no connection free within its timeout");
    rating_db_pool_exhaustion_gauge->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            auto* store = static_cast<chf::RatingDecisionStore*>(state);
            if (auto obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                (*obs)->Observe(static_cast<std::int64_t>(store->pool_exhaustion_count()));
            }
        },
        &rating_decision_store);

    auto create_counter = meter->CreateUInt64Counter("chf_charging_data_create_total",
                                                     "Total Nchf_ConvergedCharging_Create calls");
    // P12 (ADR-0282): a business-level alarm signal, not an operational one -- each increment is a
    // charging record that never reached the CDR store for a session that has now ended.
    auto cdr_sequence_gap_counter = meter->CreateUInt64Counter(
        "chf_cdr_sequence_gap_total",
        "Missing CDR invocationSequenceNumbers detected at session release (P12 business alarm)");
    chf::CdrGapChecker cdr_gap_checker(
        cdr_writer,
        [&cdr_sequence_gap_counter](const std::string& ref,
                                    const std::vector<std::int64_t>& missing) {
            cdr_sequence_gap_counter->Add(static_cast<std::uint64_t>(missing.size()));
            std::string numbers;
            for (const auto number : missing) {
                numbers += (numbers.empty() ? "" : ",") + std::to_string(number);
            }
            spdlog::error("chf: CDR SEQUENCE GAP for ChargingDataRef={} -- missing "
                          "invocationSequenceNumber(s) {}: a charging record for this session "
                          "never reached the CDR store",
                          ref,
                          numbers);
        },
        std::max(cdr_writer.flush_interval(), std::chrono::milliseconds(1000)));
    auto release_counter = meter->CreateUInt64Counter("chf_charging_data_release_total",
                                                      "Total Nchf_ConvergedCharging_Release calls");
    auto update_counter = meter->CreateUInt64Counter("chf_charging_data_update_total",
                                                     "Total Nchf_ConvergedCharging_Update calls");
    auto grant_counter = meter->CreateUInt64Counter(
        "chf_rating_grant_total", "Total real GrantedUnit rating decisions issued");
    auto reserve_rejected_counter = meter->CreateUInt64Counter(
        "chf_balance_reserve_rejected_total",
        "Total grants withheld because the real balance reservation was rejected (P4.3/ADR-0057)");
    auto offline_create_counter = meter->CreateUInt64Counter(
        "chf_offline_charging_data_create_total", "Total Nchf_OfflineOnlyCharging_Create calls");
    auto offline_update_counter = meter->CreateUInt64Counter(
        "chf_offline_charging_data_update_total", "Total Nchf_OfflineOnlyCharging_Update calls");
    auto offline_release_counter = meter->CreateUInt64Counter(
        "chf_offline_charging_data_release_total", "Total Nchf_OfflineOnlyCharging_Release calls");
    auto spending_limit_subscribe_counter = meter->CreateUInt64Counter(
        "chf_spending_limit_subscribe_total", "Total Nchf_SpendingLimitControl Subscribe calls");
    auto spending_limit_update_counter = meter->CreateUInt64Counter(
        "chf_spending_limit_update_total", "Total Nchf_SpendingLimitControl subscription updates");
    auto spending_limit_unsubscribe_counter =
        meter->CreateUInt64Counter("chf_spending_limit_unsubscribe_total",
                                   "Total Nchf_SpendingLimitControl Unsubscribe calls");
    // P4.5/ADR-0060 Stage 3: real Diameter Gy CCR-I/U/T counters, mirroring
    // create_counter/update_counter/release_counter's own per-operation shape above -- the same
    // real charging decisions, arriving over a different real 3GPP protocol.
    auto ccr_initial_counter = meter->CreateUInt64Counter(
        "chf_diameter_ccr_initial_total", "Total real Diameter Gy CCR-Initial requests handled");
    auto ccr_update_counter = meter->CreateUInt64Counter(
        "chf_diameter_ccr_update_total", "Total real Diameter Gy CCR-Update requests handled");
    auto credit_session_timeout_counter = meter->CreateUInt64Counter(
        "chf_credit_session_timeout_total",
        "Diameter and CAP sessions closed because no request came any more (ADR-0955)");
    auto ccr_termination_counter =
        meter->CreateUInt64Counter("chf_diameter_ccr_termination_total",
                                   "Total real Diameter Gy CCR-Termination requests handled");
    // P4.5/ADR-0059 Stage 4 (Rf half): real Diameter Base Accounting ACR counters, mirroring
    // offline_create_counter/offline_update_counter/offline_release_counter's own per-operation
    // shape above -- the same real Nchf_OfflineOnlyCharging decisions, arriving over Rf instead of
    // the HTTP SBI path. EVENT_RECORD gets its own counter (a real, distinct Accounting-Record-Type
    // from START_RECORD, not folded together).
    auto acr_event_counter =
        meter->CreateUInt64Counter("chf_diameter_acr_event_total",
                                   "Total real Diameter Rf ACR (EVENT_RECORD) requests handled");
    auto acr_start_counter =
        meter->CreateUInt64Counter("chf_diameter_acr_start_total",
                                   "Total real Diameter Rf ACR (START_RECORD) requests handled");
    auto acr_interim_counter =
        meter->CreateUInt64Counter("chf_diameter_acr_interim_total",
                                   "Total real Diameter Rf ACR (INTERIM_RECORD) requests handled");
    auto acr_stop_counter = meter->CreateUInt64Counter(
        "chf_diameter_acr_stop_total", "Total real Diameter Rf ACR (STOP_RECORD) requests handled");
    // P4.5/ADR-0059 Stage 4 (Sy half): real TS 29.219 SLR/STR counters, mirroring
    // spending_limit_subscribe_counter/spending_limit_update_counter/
    // spending_limit_unsubscribe_counter's own per-operation shape above -- the same real
    // Nchf_SpendingLimitControl decisions, arriving over Sy instead of the HTTP SBI path.
    auto slr_initial_counter =
        meter->CreateUInt64Counter("chf_diameter_slr_initial_total",
                                   "Total real Diameter Sy SLR (INITIAL_REQUEST) requests handled");
    auto slr_intermediate_counter = meter->CreateUInt64Counter(
        "chf_diameter_slr_intermediate_total",
        "Total real Diameter Sy SLR (INTERMEDIATE_REQUEST) requests handled");
    auto str_counter =
        meter->CreateUInt64Counter("chf_diameter_str_total",
                                   "Total real Diameter Sy STR (Final Spending Limit Report) "
                                   "requests handled");
    // P4.5/ADR-0061: real CAP (TS 29.078) counters, mirroring the Diameter counters' own
    // per-operation shape above -- the same real charging decisions, arriving over CAP/SS7
    // instead of Diameter or the HTTP SBI path.
    auto cap_initial_dp_counter = meter->CreateUInt64Counter(
        "chf_cap_initial_dp_total", "Total real CAP InitialDP requests handled");
    auto cap_apply_charging_counter = meter->CreateUInt64Counter(
        "chf_cap_apply_charging_total", "Total real CAP ApplyCharging responses sent");

    // Issue #10 (ADR-0488): ChargingDataEvents the LI IRI-POI owed a task and withheld -- before
    // this, only a log line, so a withheld record looked like a target with no chargeable events.
    // Observable over ChfLiPoi's own tallies so both series exist at 0 from start-up: a series
    // created on its first increment starts at 1, and increase() in the ChfLiPoiRecordsWithheld
    // alert (deploy/prometheus/business_alerts.yml) would miss that first withheld record.
    // Registered whether or not li_poi is enabled, so the metric's presence does not reveal which
    // CHFs carry a POI (TS 33.126 R6.6-80); its increments do -- see ADR-0488 for that open point.
    // No task, target or XID label: those stay on the LI side.
    auto li_poi_withheld_counter = meter->CreateInt64ObservableCounter(
        "chf_li_poi_records_withheld_total",
        "LI ChargingDataEvents withheld instead of sent to the MDF2, by reason (ADR-0488)");
    li_poi_withheld_counter->AddCallback(
        [](opentelemetry::metrics::ObserverResult observer_result, void* state) {
            const auto* poi = static_cast<const chf::ChfLiPoi*>(state);
            const auto withheld = [poi](chf::ChfLiPoi::WithheldReason reason) {
                return poi == nullptr ? std::int64_t{0}
                                      : static_cast<std::int64_t>(poi->records_withheld(reason));
            };
            if (auto* obs = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&observer_result)) {
                // `field` is the TS 33.128 ASN.1 member name (NchfChargingDataRequest.roamerInOut).
                (*obs)->Observe(withheld(chf::ChfLiPoi::WithheldReason::MissingRoamerInOut),
                                {{"reason", "missing_mandatory_field"}, {"field", "roamerInOut"}});
                (*obs)->Observe(withheld(chf::ChfLiPoi::WithheldReason::TranslatedNotBuilt),
                                {{"reason", "translated_not_built"}});
            }
        },
        li_poi.get());

    // P4.5/ADR-0060 Stage 3 + ADR-0059 Stage 4: real Diameter server -- CER/CEA capability exchange
    // (Stage 2) plus real CCR-I/U/T (Stage 3, Gy) dispatched through the exact same
    // charging_engine.hpp functions Nchf_ConvergedCharging's HTTP Create/Update/Release handlers
    // below call, real ACR (Stage 4, Rf) dispatched onto the same offline_charging_data_store
    // Nchf_OfflineOnlyCharging's own HTTP handlers use, and real SLR/STR (Stage 4, Sy) dispatched
    // onto the same spending_limit_store Nchf_SpendingLimitControl's own HTTP handlers use -- the
    // single-code-path property CHARGING_PROMPT.md's P4.5 explicitly requires, for all three
    // protocols. Constructed here, after catalog_client/balance_client/the counters above all
    // exist, since its own per-connection threads need real, already-built dependencies to share
    // (see diameter_server.hpp's own header for why it builds its OWN dedicated catalog/balance
    // http2::Client pair per connection rather than reusing catalog_client/balance_client, which
    // are confined to ioc's thread).
    sbi_core::http2::TlsConfig diameter_client_tls{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    // ADR-0339: the Diameter and CAP listeners were fixed constants, so a second CHF instance on
    // one host died binding them even after the SBI and metrics ports became overridable. The
    // standard 3868/2905 values remain the DEFAULT -- these are IANA-assigned protocol ports and
    // changing them silently would be wrong -- but a lab running several instances can move them.
    // nf_config::require, not config.value: only require() consults the environment, and an
    // env-ignoring read was exactly why the extra instances kept dying on "Address already in
    // use" after the SBI port was already overridable.
    const auto diameter_port =
        nf_config::require<unsigned short>(config, "diameter_port", "CHF_DIAMETER_PORT");
    // ADR-0974: how many sessions of one peer are served at a time.
    const auto diameter_lanes = nf_config::require<std::size_t>(
        config, "diameter_lanes_per_connection", "CHF_DIAMETER_LANES_PER_CONNECTION");
    if (diameter_lanes < 1 || diameter_lanes > 256) {
        nf_config::fatal("chf: diameter_lanes_per_connection must be from 1 to 256");
    }
    const auto cap_port = nf_config::require<unsigned short>(config, "cap_port", "CHF_CAP_PORT");
    chf::DiameterServer diameter_server(diameter_port,
                                        kDiameterOriginHost,
                                        kDiameterOriginRealm,
                                        std::move(diameter_client_tls),
                                        charging_data_store,
                                        credit_sessions,
                                        cdr_writer,
                                        rating_decision_store,
                                        offline_charging_data_store,
                                        spending_limit_store,
                                        policy_counter_config_store,
                                        catalog_snapshot,
                                        grant_counter.get(),
                                        reserve_rejected_counter.get(),
                                        ccr_initial_counter.get(),
                                        ccr_update_counter.get(),
                                        ccr_termination_counter.get(),
                                        acr_event_counter.get(),
                                        acr_start_counter.get(),
                                        acr_interim_counter.get(),
                                        acr_stop_counter.get(),
                                        slr_initial_counter.get(),
                                        slr_intermediate_counter.get(),
                                        str_counter.get(),
                                        diameter_lanes);
    // P15 (ADR-0285): the Diameter front door's own TPS ceiling, separate from the SBI one --
    // "per-protocol" is what P15 asks for, and a shared budget would let an SBI storm starve Gy.
    // OFF unless `diameter_max_tps` is configured; see diameter_server.cpp's own Result-Code
    // caveat for the second reason it is off by default.
    // ADR-0295: env override, same config-file-first-then-env convention nf_config::require and
    // sbi_core::read_tps_limit's own SBI_MAX_TPS already use. It exists so the ceiling can be
    // driven from a test without a test value living in checked-in config.
    if (chf_tps_setting(config, "diameter_max_tps", "CHF_DIAMETER_MAX_TPS").has_value()) {
        const auto diameter_tps =
            *chf_tps_setting(config, "diameter_max_tps", "CHF_DIAMETER_MAX_TPS");
        if (diameter_tps > 0.0) {
            const auto diameter_burst =
                chf_tps_setting(config, "diameter_tps_burst", "CHF_DIAMETER_TPS_BURST")
                    .value_or(diameter_tps);
            diameter_server.set_tps_limit(diameter_tps, diameter_burst);
            spdlog::info("chf: Diameter TPS ceiling active: {} req/s sustained, burst {}",
                         diameter_tps,
                         diameter_burst);
        }
    }

    // ADR-0488: the IRI-POI's Rf trigger (TS 33.128 clause 7.19.3.9).
    if (li_poi) {
        diameter_server.set_acr_observer([&li_poi](const std::vector<std::uint8_t>& message,
                                                   const std::vector<diameter_core::Avp>& avps) {
            li_poi->report_rf_acr(message, avps);
        });
    }

    // Logs the port actually bound. It logged the dictionary constant before, so an instance
    // moved by CHF_DIAMETER_PORT reported 3868 while listening elsewhere.
    spdlog::info("chf: Diameter (Gy+Rf+Sy) listening on tcp://0.0.0.0:{}", diameter_port);

    // P4.5/ADR-0061: real CAP server -- CHF plays the real gsmSCF role, receiving InitialDP from
    // a real gsmSSF peer and dispatching into the exact same charge_one_usage shared code path
    // above, extending CHARGING_PROMPT.md's single-code-path property to a fourth real protocol.
    // Real, disclosed scope: only the InitialDP -> RequestReportBCSMEvent+ApplyCharging half of
    // the real call flow is implemented -- see cap_server.hpp's own header for the full real,
    // disclosed gap list (EventReportBCSM/ApplyChargingReport not yet handled).
    sbi_core::http2::TlsConfig cap_client_tls{
        .cert_path = CERTS_DIR "/chf/cert.pem",
        .key_path = CERTS_DIR "/chf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    chf::CapServer cap_server(cap_port,
                              std::move(cap_client_tls),
                              charging_data_store,
                              credit_sessions,
                              cdr_writer,
                              rating_decision_store,
                              catalog_snapshot,
                              grant_counter.get(),
                              reserve_rejected_counter.get(),
                              cap_initial_dp_counter.get(),
                              cap_apply_charging_counter.get());
    // P15 (ADR-0288): the SS7/M3UA front door's own ceiling -- the third protocol, completing
    // "per-protocol" TPS governance. Its own bucket, like Diameter's: a CAP storm and an SBI storm
    // are different failures and must not share a budget.
    if (chf_tps_setting(config, "cap_max_tps", "CHF_CAP_MAX_TPS").has_value()) {
        const auto cap_tps = *chf_tps_setting(config, "cap_max_tps", "CHF_CAP_MAX_TPS");
        if (cap_tps > 0.0) {
            const auto cap_burst =
                chf_tps_setting(config, "cap_tps_burst", "CHF_CAP_TPS_BURST").value_or(cap_tps);
            cap_server.set_tps_limit(cap_tps, cap_burst);
            spdlog::info("chf: CAP/SS7 TPS ceiling active: {} msg/s sustained, burst {}",
                         cap_tps,
                         cap_burst);
        }
    }

    spdlog::info("chf: CAP (gsmSCF) listening on sctp://0.0.0.0:{}", cap_port);

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service (the
    // apiName's scope) unless `oauth2_required` is false; the project-owned admin
    // routes (/chf-admin/v1, /internal-billing/v1) need a token with their apiName as scope.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "CHF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = chf_instance_id,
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

    // --- Nchf_ConvergedCharging ---

    // ADR-0311: the bill run, driven on demand.
    //
    // This completes the chain ADR-0310 left one step short of: rated usage -> CDR -> line items
    // -> CustomerBill. Before this, `billing::run_bill` existed and nothing produced its input.
    //
    // Disclosed placement decision: billing is BSS work, and this endpoint lives in CHF because
    // CHF owns the CDR store and `CdrRecord` is its private type. Moving the runner into `bss/`
    // properly requires CHF to expose CDRs over SBI first -- a new API surface with its own auth
    // and paging design. That is the correct end state and this is deliberately not it; putting
    // the runner here first makes the chain demonstrable and testable end to end without
    // inventing an API that would then have to be redesigned. Stated so it is a staging decision
    // on the record, not an architectural claim.
    //
    // NOT a real Nchf operation: this path is outside `kApiRoot` precisely so it cannot be
    // mistaken for one. TS 32.291 has no bill-run operation; inventing a `/nchf-.../v3/billing`
    // path would fabricate a 3GPP API.
    server.add_route(
        "POST",
        "/internal-billing/v1/runs",
        [&cdr_writer, &balance_client, &customer_products](const sbi_core::http2::Request& req) {
            json body;
            try {
                body = json::parse(req.body);
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            for (const char* required :
                 {"billingAccountId", "billNo", "periodStart", "periodEnd"}) {
                if (!body.contains(required) || !body[required].is_string()) {
                    // TS 29.500 Table 5.2.7.2-1 NOTE 1: invalidParams names the member (ADR-0630).
                    return sbi_core::http2::problem_response(
                        400,
                        "Invalid request",
                        std::string(required) + " is required",
                        "MANDATORY_IE_MISSING",
                        {sbi_core::invalid_body_ie(json::json_pointer("/" + std::string(required)),
                                                   body.contains(required) ? "must be a string"
                                                                           : "missing")});
                }
            }

            chf::CdrWriter::CdrQuery query;
            query.period_start = body["periodStart"].get<std::string>();
            query.period_end = body["periodEnd"].get<std::string>();

            // ADR-0314: which subscribers this bill covers.
            //
            // ADR-0311 shipped this endpoint taking `billingAccountId` and
            // `subscriberIdentifier` as INDEPENDENT inputs, with nothing connecting them. That is
            // correct for a single-subscriber account and quietly WRONG for a family: a shared
            // bucket (ADR-0307) has several members, and billing only the one named subscriber
            // under-bills the account by the usage of everyone else on it. Under-billing is the
            // failure mode that does not generate a complaint, so nothing would have surfaced it.
            //
            // Resolution order, most explicit first:
            //   1. an explicit `subscriberIdentifiers` array -- the operator said exactly who
            //   2. a single `subscriberIdentifier` -- unchanged from ADR-0311
            //   3. otherwise, the MEMBERS of the billing account's own shared bucket, read from
            //      balance-management (TMF654 `relatedParty`, the same membership ADR-0307's
            //      charging path already draws down against)
            //   4. if the account has no shared bucket, every subscriber in the period -- the
            //      pre-existing whole-cycle behaviour
            std::vector<std::string> subscribers;
            if (body.contains("subscriberIdentifiers") &&
                body["subscriberIdentifiers"].is_array()) {
                for (const auto& s : body["subscriberIdentifiers"]) {
                    if (s.is_string()) {
                        subscribers.push_back(s.get<std::string>());
                    }
                }
            } else if (body.contains("subscriberIdentifier") &&
                       body["subscriberIdentifier"].is_string()) {
                subscribers.push_back(body["subscriberIdentifier"].get<std::string>());
            } else {
                sbi_core::http2::ClientRequest bucket_req;
                bucket_req.method = "GET";
                bucket_req.url = chf::balance_management_base() + chf::kBalanceManagementApiRoot +
                                 "/bucket/" + body["billingAccountId"].get<std::string>();
                if (auto bucket_resp = balance_client.send(bucket_req);
                    bucket_resp.has_value() && bucket_resp->status == 200) {
                    try {
                        const auto bucket = json::parse(bucket_resp->body);
                        for (const auto& party : bucket.value("relatedParty", json::array())) {
                            if (party.contains("id") && party["id"].is_string()) {
                                subscribers.push_back(party["id"].get<std::string>());
                            }
                        }
                    } catch (const json::exception& e) {
                        spdlog::warn("chf: malformed bucket for billing account {}: {}",
                                     body["billingAccountId"].get<std::string>(),
                                     e.what());
                    }
                }
            }

            std::vector<chf::CdrRecord> cdrs;
            if (subscribers.empty()) {
                cdrs = cdr_writer.query(query);
            } else {
                // One query per member. Deliberately not a single IN(...) query: the store's
                // filter takes one subscriber, and widening it is a change to a billing query
                // that deserves its own test rather than being smuggled in here.
                for (const auto& subscriber : subscribers) {
                    auto member_query = query;
                    member_query.subscriber_identifier = subscriber;
                    const auto member_cdrs = cdr_writer.query(member_query);
                    cdrs.insert(cdrs.end(), member_cdrs.begin(), member_cdrs.end());
                }
                spdlog::info("chf: bill run covers {} subscriber(s) on account {}",
                             subscribers.size(),
                             body["billingAccountId"].get<std::string>());
            }
            const auto examined = cdrs.size();
            if (customer_products.has_value() && !subscribers.empty()) {
                const bool of_a_balance = !body.contains("subscriberIdentifiers") &&
                                          !body.contains("subscriberIdentifier");
                if (!chf::keep_what_this_bill_asks_for(
                        cdrs,
                        balance_client,
                        *customer_products,
                        of_a_balance ? body["billingAccountId"].get<std::string>() : "")) {
                    return sbi_core::http2::problem_response(503,
                                                             "Service Unavailable",
                                                             "who paid for this use is not known",
                                                             std::nullopt);
                }
            }
            auto items = chf::cdrs_to_billing_items(cdrs);
            if (customer_products.has_value()) { // ADR-0986: products with a price of their own
                for (const auto& subscriber :
                     subscribers.empty() ? std::vector<std::string>{""} : subscribers) {
                    const auto charges = customer_products->charges(
                        balance_client, subscriber, query.period_start, query.period_end);
                    if (!charges.has_value()) { // a bill without them would ask for too little
                        return sbi_core::http2::problem_response(
                            503,
                            "Service Unavailable",
                            "the products bought in this period are not known",
                            std::nullopt);
                    }
                    const auto bought = chf::purchases_to_billing_items(*charges);
                    items.insert(items.end(), bought.begin(), bought.end());
                }
            }
            const auto result =
                billing::run_bill(body["billingAccountId"].get<std::string>(),
                                  body["billNo"].get<std::string>(),
                                  sbi_core::format_rfc3339(std::chrono::system_clock::now()),
                                  query.period_start,
                                  query.period_end,
                                  body.value("paymentDueDate", std::string{}),
                                  items);

            spdlog::info("chf: bill run {} for account {} -- {} CDRs, {} line items",
                         body["billNo"].get<std::string>(),
                         body["billingAccountId"].get<std::string>(),
                         cdrs.size(),
                         result.billed_items.size());

            json out;
            out["customerBill"] = result.bill;
            out["appliedCustomerBillingRate"] = result.billed_items;
            // Reported so a caller can tell "no usage in this period" from "usage found but none
            // of it was rated" -- the two look identical in the bill itself.
            out["cdrsExamined"] = examined;
            return sbi_core::http2::Response::json(201, out.dump());
        });

    // ADR-0448 (increment 2 of ADR-0445/0446, continued): a manual trigger for the real RAR/RAA
    // mechanism diameter_server.hpp's own header documents as callable "from ANY thread -- the
    // eventual reconciliation sweep, a manual trigger, a test". No reconciliation sweep exists yet
    // (ADR-0447 scoped detection-only, staleness threshold still open) and no other internal caller
    // exists either, so without this endpoint send_reauth_request() would be dead code with no way
    // to exercise it outside a unit test that constructs DiameterServer directly -- a heavier,
    // untried pattern in this codebase (every existing Diameter-touching test drives the real
    // binary over the wire as a fake peer, never links DiameterServer into the test process
    // itself).
    //
    // NOT a real Nchf operation: TS 32.291 has no reauthorization-trigger operation, and RAR/RAA
    // themselves are RFC 6733 base-protocol Diameter, not an Nchf HTTP operation at all --
    // inventing an Nchf path for triggering one would fabricate a 3GPP API on top of fabricating
    // the operation. Placed under `/chf-admin/v1/...` and token-gated (ADR-0499) like the
    // policy-counter route above, NOT left open like /internal-billing/v1/runs: forcing a live Gy
    // session's real re-authorization is a disruptive action on a session a real PCEF/SGSN is
    // actively using, closer in risk to an operator action than to a read/aggregate reporting
    // trigger.
    server.add_route(
        "POST",
        "/chf-admin/v1/sessions/{SessionId}/reauthorize",
        [&diameter_server](const sbi_core::http2::Request& req) {
            const auto& session_id = req.path_params.at("SessionId");
            const auto result = diameter_server.send_reauth_request(session_id);
            if (!result.has_value()) {
                // send_reauth_request deliberately does not distinguish "unknown session", "peer
                // write failed", and "no RAA within timeout" (diameter_server.hpp's own disclosed
                // simplification) -- so neither does this response.
                return sbi_core::http2::problem_response(
                    504,
                    "Reauthorization request could not be completed",
                    "No RAA received for session " + session_id +
                        " -- the session may be unknown, its peer connection gone, or it did not "
                        "answer within the timeout",
                    std::nullopt);
            }
            json out;
            out["sessionId"] = session_id;
            out["resultCode"] = *result;
            return sbi_core::http2::Response::json(200, out.dump());
        });

    chf::SettlementOutbox settlement_outbox(
        redis,
        [&settlement_client](const chf::Settlement& settlement) {
            return chf::send_settlement(settlement_client, settlement);
        },
        std::chrono::seconds(nf_config::optional<int>(
                                 config, "settlement_retry_seconds", "CHF_SETTLEMENT_RETRY_SECONDS")
                                 .value_or(10)),
        // ADR-0958: the claim of a dead CHF ends, and the one that takes over does the request.
        2 * std::chrono::seconds(config.value("idempotency_claim_seconds", 10)));
    chf::set_settlement_outbox(&settlement_outbox);

    // ADR-0862: an SMS whose outcome never came. The SMSF repeats an outcome until it is taken, so
    // this is for an SMSF that is gone for good, or never learnt the session's address.
    const std::chrono::seconds sms_session_timeout(
        nf_config::optional<int>(
            config, "sms_session_timeout_seconds", "CHF_SMS_SESSION_TIMEOUT_SECONDS")
            .value_or(3600));
    std::jthread sms_session_reaper;
    if (sms_session_timeout.count() > 0) {
        sms_session_reaper = std::jthread([&, sms_session_timeout](const std::stop_token& stop) {
            const auto pause = std::clamp(
                sms_session_timeout / 4, std::chrono::seconds(1), std::chrono::seconds(60));
            while (sbi_core::nrf::sleep_unless_stopped(stop, pause)) {
                try {
                    for (const auto& ref :
                         charging_data_store.open_sms_older_than(sms_session_timeout)) {
                        if (stop.stop_requested()) {
                            break;
                        }
                        if (!charging_data_store.is_active(ref)) {
                            charging_data_store.remove_open_sms(ref);
                            continue;
                        }
                        if (!charging_data_store.lock_for_release(ref)) {
                            continue;
                        }
                        const auto supi = charging_data_store.get_supi(ref).value_or("");
                        spdlog::warn("chf: no outcome for the SMS of {} ({}) in {} s: what was "
                                     "held goes back, nothing is charged",
                                     supi,
                                     ref,
                                     sms_session_timeout.count());
                        chf::finalize_subscriber_balance(
                            settlement_client,
                            supi,
                            charging_data_store.get_reserved_total(ref),
                            0.0,
                            "SMS session timeout " + ref,
                            ref,
                            charging_data_store.is_postpaid(ref),
                            charging_data_store.get_counted(ref));
                        chf::settle_included(settlement_client,
                                             charging_data_store.get_grants(ref),
                                             supi,
                                             ref,
                                             "SMS session timeout " + ref,
                                             {});
                        chf::CdrRecord cdr{};
                        cdr.charging_data_ref = ref;
                        cdr.invocation_sequence_number = 2; // after the Initial
                        cdr.service_type = "ConvergedCharging";
                        cdr.operation = "Release";
                        cdr.subscriber_identifier = supi;
                        cdr.nf_consumer_node_functionality = "SMSF";
                        cdr.recording_network_function_id = chf_instance_id;
                        cdr.rating_group = sms_rating_group;
                        cdr.invocation_time_stamp = std::time(nullptr);
                        cdr_writer.write(cdr);
                        charging_data_store.release(ref);
                        charging_data_store.remove_open_sms(ref);
                    }
                } catch (const std::exception& e) {
                    spdlog::warn("chf: open SMS sessions not checked: {}", e.what());
                }
            }
        });
    }

    // ADR-0955: its own connection to the balance system, a round can take long when that is slow.
    std::jthread credit_session_reaper;
    if (credit_sessions.validity().count() > 0) {
        credit_session_reaper = std::jthread([&](const std::stop_token& stop) {
            sbi_core::http2::Client balance(sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/chf/cert.pem",
                .key_path = CERTS_DIR "/chf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
            const auto pause = std::clamp(
                credit_sessions.validity() / 4, std::chrono::seconds(1), std::chrono::seconds(30));
            while (sbi_core::nrf::sleep_unless_stopped(stop, pause)) {
                try {
                    credit_session_timeout_counter->Add(
                        chf::close_expired_sessions(credit_sessions,
                                                    balance,
                                                    charging_data_store,
                                                    cdr_writer,
                                                    rating_decision_store,
                                                    stop));
                } catch (const std::exception& e) {
                    spdlog::warn("chf: open credit sessions not checked: {}", e.what());
                }
            }
        });
    }

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/chargingdata",
        [&li_poi,
         &charging_data_store,
         &repeated_requests,
         &create_counter,
         &catalog_client,
         &catalog_snapshot,
         &balance_client,
         &grant_counter,
         &reserve_rejected_counter,
         &cdr_writer,
         &rating_decision_store,
         &ai_quota_sizer,
         &quota_feature_store,
         sms_rating_group,
         &chf_instance_id](const sbi_core::http2::Request& req) {
            // TS 33.128 clause 7.19.3.1: the CHF "receives a ChargingDataRequest over the Nchf
            // interface for a target" (ADR-0488).
            if (li_poi) {
                li_poi->report_charging_data_request(req.body, /*offline=*/false);
            }
            std::unique_ptr<chf::RepeatedRequests::Claim> claim;
            if (auto repeat = answer_to_repeat(repeated_requests, req, claim)) {
                return *std::move(repeat);
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>(req, err);
            if (!body.has_value()) {
                return err;
            }
            chf::complete(*body);

            const auto event = chf::event_kind(*body);
            if (!event.has_value()) {
                return sbi_core::http2::problem_response(
                    400, "Bad Request", event.error(), "OPTIONAL_IE_INCORRECT");
            }
            const bool one_time = *event != chf::EventKind::None;
            const bool single_sms = chf::add_single_sms_usage(
                *body, sms_rating_group, one_time ? chf::SmsPhase::Event : chf::SmsPhase::Initial);

            const auto supi = body->subscriberIdentifier.value_or("");
            const auto ref = charging_data_store.create(supi, idempotency_key_of(req).value_or(""));
            if (single_sms && !one_time) {
                charging_data_store.add_open_sms(ref); // ADR-0862
            }

            // docs/CHARGING_MAPPING.md's resolved mapping: build the TM Forum SID record for the
            // subscriber this charging event is for. Logged, not yet persisted or exposed via a
            // real TMF632 REST surface (no Party-management store exists in this codebase yet) --
            // this demonstrates CHF's internal charging record is genuinely SID-shaped, which is
            // as much of the mapping as has a real, unambiguous 3GPP field to build it from today
            // (see the mapping doc's own scope section for why every other field is deferred).
            if (body->subscriberIdentifier.has_value()) {
                const auto individual =
                    bss_sid::map_supi_to_individual(*body->subscriberIdentifier);
                spdlog::info("chf: mapped subscriberIdentifier to TM Forum SID Individual: {}",
                             nlohmann::json(individual).dump());
            }

            sbi_gen::ChargingDataResponse_Nchf_ConvergedCharging response{};
            response.invocationTimeStamp =
                sbi_core::format_rfc3339(std::chrono::system_clock::now());
            // See file header for why this echoes the request's value rather than assigning an
            // independent CHF-side sequence.
            response.invocationSequenceNumber = body->invocationSequenceNumber;

            // ADR-0048/ADR-0057: the real rating engine. Only runs if the request actually asked
            // for units (a real MultipleUnitUsage entry, mandatory ratingGroup) -- SMF's own call
            // always sends exactly one (see nfs/smf/src/main.cpp), but this handler doesn't
            // assume that, it reads what's actually there. ADR-0057: a grant is only actually
            // included in the response if its real monetary cost was successfully reserved
            // against the subscriber's real balance (bss/balance-management) -- real prepaid
            // enforcement, closing this project's long-disclosed "no balance/wallet deduction"
            // gap.
            bool refused = false;
            bool service_denied = false; // ADR-0876
            bool reserve_failed = false;
            std::vector<chf::Share> shares; // ADR-1001
            if (body->multipleUnitUsage.has_value()) {
                std::vector<sbi_gen::MultipleUnitInformation> granted;
                for (const auto& usage : *body->multipleUnitUsage) {
                    sbi_gen::MultipleUnitInformation info{};
                    info.ratingGroup = usage.ratingGroup;
                    const auto charged = chf::charge_one_usage(
                        catalog_client,
                        balance_client,
                        cdr_writer,
                        rating_decision_store,
                        charging_data_store,
                        grant_counter.get(),
                        reserve_rejected_counter.get(),
                        ref,
                        one_time ? "Event" : "Create",
                        supi,
                        body->nfConsumerIdentification.nodeFunctionality.value,
                        chf_instance_id,
                        body->invocationSequenceNumber,
                        usage,
                        &ai_quota_sizer,
                        &quota_feature_store,
                        sbi_core::parse_rfc3339_to_time_t(body->invocationTimeStamp),
                        // ADR-0303: the request's own attributes, so an offering scoped to a
                        // slice, a UPF, a DNN or a visited PLMN can be matched or skipped.
                        chf::collect_charging_attributes(*body, usage),
                        &catalog_snapshot,
                        one_time     ? chf::event_service_units(usage)
                        : single_sms ? std::optional<std::uint64_t>(1)
                                     : chf::asked_service_units(usage));
                    refused = refused || charged.balance_refused;
                    service_denied = service_denied || charged.service_denied;
                    reserve_failed =
                        reserve_failed || (!charged.reserved && !charged.balance_refused);
                    if (one_time && charged.reserved && charged.rating.cost.has_value() &&
                        !charged.rating.share_to.empty()) {
                        shares.push_back({.person = charged.rating.share_to,
                                          .amount = charged.rating.cost->value.value_or(0.0) *
                                                    charged.rating.share});
                    }
                    if (charged.reserved && charged.rating.grant.has_value()) {
                        info.grantedUnit = charged.rating.grant;
                        // ADR-0072 (gap-closure: real N40 product-configurability): real
                        // quota-policy fields, populated from the matched ProductOfferingPrice's
                        // own real characteristics -- see build_rating_grant's own comment.
                        info.validityTime = charged.rating.validityTimeSec;
                        info.quotaHoldingTime = charged.rating.quotaHoldingTimeSec;
                        info.volumeQuotaThreshold = charged.rating.volumeQuotaThreshold;
                        info.timeQuotaThreshold = charged.rating.timeQuotaThreshold;
                        info.unitQuotaThreshold = charged.rating.unitQuotaThreshold;
                    } else if (charged.service_denied) { // ADR-0876
                        info.resultCode.emplace().value =
                            sbi_gen::ResultCode_Nchf_ConvergedCharging::END_USER_SERVICE_DENIED;
                    } else if (charged.balance_refused) { // ADR-0830
                        info.resultCode.emplace().value =
                            sbi_gen::ResultCode_Nchf_ConvergedCharging::QUOTA_LIMIT_REACHED;
                    }
                    granted.push_back(info);
                }
                // The caller of a single SMS named no rating group: the status code is its answer.
                if (!single_sms) {
                    response.multipleUnitInformation = std::move(granted);
                }
            }

            if (one_time &&
                (!body->multipleUnitUsage.has_value() || body->multipleUnitUsage->empty())) {
                chf::write_unrated_event_cdr(cdr_writer, ref, chf_instance_id, *body);
            } else if (body->roamingQBCInformation.has_value() &&
                       !body->multipleUnitUsage.has_value()) { // ADR-0919
                chf::write_unrated_event_cdr(cdr_writer, ref, chf_instance_id, *body, "Create");
            }

            // ADR-0848: an event is over at once, and a refused SMS never starts. Either way there
            // is no resource left to update or release.
            const bool deny = (refused || reserve_failed) &&
                              (*event == chf::EventKind::Iec || (single_sms && !one_time));
            if (one_time || deny) {
                const auto reserved_total = charging_data_store.get_reserved_total(ref);
                if (deny) {
                    shares.clear();
                }
                chf::finalize_subscriber_balance(balance_client,
                                                 supi,
                                                 reserved_total,
                                                 deny ? 0.0 : reserved_total,
                                                 "Nchf_ConvergedCharging_Event " + ref,
                                                 ref,
                                                 charging_data_store.is_postpaid(ref),
                                                 charging_data_store.get_counted(ref),
                                                 shares);
                const auto held = charging_data_store.get_grants(ref); // ADR-1006
                chf::settle_included(balance_client,
                                     held,
                                     supi,
                                     ref,
                                     "Nchf_ConvergedCharging_Event " + ref,
                                     deny ? std::vector<chf::SettlementInputs>{}
                                          : chf::all_included_used(held));
                charging_data_store.release(ref);
                if (single_sms && !one_time) {
                    charging_data_store.remove_open_sms(ref);
                }
            }
            if (deny) {
                create_counter->Add(1);
                // TS 32.291 table 6.1.7.3-1; an unanswered balance system is not an empty account
                // (ADR-0830).
                if (service_denied) {
                    return sbi_core::http2::problem_response(403,
                                                             "Forbidden",
                                                             "the service of " + supi +
                                                                 " is suspended or terminated",
                                                             "END_USER_REQUEST_DENIED");
                }
                return refused ? sbi_core::http2::problem_response(
                                     403,
                                     "Forbidden",
                                     "the account of " + supi + " does not cover the service",
                                     "QUOTA_LIMIT_REACHED")
                               : sbi_core::http2::problem_response(500,
                                                                   "Internal Server Error",
                                                                   "the balance of " + supi +
                                                                       " could not be reserved",
                                                                   "SYSTEM_FAILURE");
            }

            create_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location", std::string(kApiRoot) + "/chargingdata/" + ref);
            json j = response;
            resp.body = j.dump();
            keep_answer(*claim, resp);
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/chargingdata/{ChargingDataRef}/update",
        [&li_poi,
         &charging_data_store,
         &repeated_requests,
         &update_counter,
         &catalog_client,
         &catalog_snapshot,
         &balance_client,
         &grant_counter,
         &reserve_rejected_counter,
         &cdr_writer,
         &rating_decision_store,
         &ai_quota_sizer,
         &quota_feature_store,
         &usage_ledger,
         usage_settlement_mode,
         &chf_instance_id](const sbi_core::http2::Request& req) {
            // TS 33.128 clause 7.19.3.1: the CHF "receives a ChargingDataRequest over the Nchf
            // interface for a target" (ADR-0488).
            if (li_poi) {
                li_poi->report_charging_data_request(req.body, /*offline=*/false);
            }
            std::unique_ptr<chf::RepeatedRequests::Claim> claim;
            if (auto repeat = answer_to_repeat(repeated_requests, req, claim)) {
                return *std::move(repeat);
            }
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>(req, err);
            if (!body.has_value()) {
                return err;
            }
            chf::complete(*body);

            const auto ref = req.path_params.at("ChargingDataRef");
            if (!charging_data_store.is_active(ref)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No active charging data resource " + ref, std::nullopt);
            }
            const auto supi = charging_data_store.get_supi(ref).value_or("");

            // ADR-0050 Stage 4: log the real reported usage this call carries -- SMF's Stage 3
            // Nchf_ConvergedCharging_Update, itself built from UPF's real Stage 2 Usage Report.
            // This is CHF's real evidence that consumption tracking closed the loop, not a
            // fabricated placeholder.
            if (body->multipleUnitUsage.has_value()) {
                for (const auto& usage : *body->multipleUnitUsage) {
                    if (usage.usedUnitContainer.has_value()) {
                        for (const auto& used : *usage.usedUnitContainer) {
                            spdlog::info(
                                "chf: Update for ChargingDataRef={} reports ratingGroup={} "
                                "used {} octets (localSequenceNumber={})",
                                ref,
                                usage.ratingGroup,
                                used.totalVolume.value_or(0),
                                used.localSequenceNumber);
                        }
                    }
                }
            }

            // ADR-0804: in sum_of_intervals mode this Update's interval joins the session's running
            // sum, once per invocationSequenceNumber. A retransmission (the SMF resends a timed-out
            // Update with the same number and retransmissionIndicator=true; v0.3.2 saw 1,526) is
            // not added again, and does not shift the quota-feature history a second time either.
            bool interval_is_new = true;
            if (chf::settlement_mode_of(usage_settlement_mode, *body) ==
                chf::UsageSettlementMode::kSumOfIntervals) {
                interval_is_new = usage_ledger.add_interval(
                    ref, body->invocationSequenceNumber, chf::sum_used_units(*body));
                if (!interval_is_new) {
                    spdlog::info("chf: Update for ChargingDataRef={} repeats "
                                 "invocationSequenceNumber={} (retransmissionIndicator={}) -- its "
                                 "usage is already in the session's sum and is not added again",
                                 ref,
                                 body->invocationSequenceNumber,
                                 body->retransmissionIndicator.value_or(false));
                }
            }

            sbi_gen::ChargingDataResponse_Nchf_ConvergedCharging response{};
            response.invocationTimeStamp =
                sbi_core::format_rfc3339(std::chrono::system_clock::now());
            response.invocationSequenceNumber = body->invocationSequenceNumber;

            // Real re-authorization: a fresh grant for continued usage, from the same rating
            // engine Create already uses -- ADR-0057: a real reservation against the subscriber's
            // balance is attempted for each fresh grant too, same prepaid-enforcement point as
            // Create. Still disclosed, real simplification carried forward: no differentiation
            // between a Volume-Threshold report and a Volume-Quota-exhaustion one (see this
            // file's own header comment for why), and no proportional finalize against what was
            // actually reported used this call (see finalize_subscriber_balance's own comment --
            // Release finalizes the full session total, not incrementally per Update).
            if (body->multipleUnitUsage.has_value()) {
                std::vector<sbi_gen::MultipleUnitInformation> granted;
                for (const auto& usage : *body->multipleUnitUsage) {
                    sbi_gen::MultipleUnitInformation info{};
                    info.ratingGroup = usage.ratingGroup;
                    const auto charged = chf::charge_one_usage(
                        catalog_client,
                        balance_client,
                        cdr_writer,
                        rating_decision_store,
                        charging_data_store,
                        grant_counter.get(),
                        reserve_rejected_counter.get(),
                        ref,
                        "Update",
                        supi,
                        body->nfConsumerIdentification.nodeFunctionality.value,
                        chf_instance_id,
                        body->invocationSequenceNumber,
                        usage,
                        &ai_quota_sizer,
                        interval_is_new ? &quota_feature_store : nullptr,
                        sbi_core::parse_rfc3339_to_time_t(body->invocationTimeStamp),
                        // ADR-0303: the request's own attributes, so an offering scoped to a
                        // slice, a UPF, a DNN or a visited PLMN can be matched or skipped.
                        chf::collect_charging_attributes(*body, usage),
                        &catalog_snapshot,
                        chf::asked_service_units(usage),
                        chf::settlement_mode_of(usage_settlement_mode, *body) ==
                            chf::UsageSettlementMode::kSumOfIntervals);
                    if (charged.reserved && charged.rating.grant.has_value()) {
                        info.grantedUnit = charged.rating.grant;
                        // ADR-0072 (gap-closure: real N40 product-configurability): real
                        // quota-policy fields, populated from the matched ProductOfferingPrice's
                        // own real characteristics -- see build_rating_grant's own comment.
                        info.validityTime = charged.rating.validityTimeSec;
                        info.quotaHoldingTime = charged.rating.quotaHoldingTimeSec;
                        info.volumeQuotaThreshold = charged.rating.volumeQuotaThreshold;
                        info.timeQuotaThreshold = charged.rating.timeQuotaThreshold;
                        info.unitQuotaThreshold = charged.rating.unitQuotaThreshold;
                    } else if (charged.service_denied) { // ADR-0876
                        info.resultCode.emplace().value =
                            sbi_gen::ResultCode_Nchf_ConvergedCharging::END_USER_SERVICE_DENIED;
                    } else if (charged.balance_refused) { // ADR-0830
                        info.resultCode.emplace().value =
                            sbi_gen::ResultCode_Nchf_ConvergedCharging::QUOTA_LIMIT_REACHED;
                    }
                    granted.push_back(info);
                }
                response.multipleUnitInformation = std::move(granted);
            }

            // ADR-0668: no gap check here any more. Run on every Update it read the session's whole
            // sequence history from Doris while holding the CDR writer's lock, so every CDR write
            // waited behind a query that grows with the session (quadratic per session), and it
            // flagged Updates that were only still in flight or unflushed as missing. Release
            // checks once, after flushing (CdrWriter::detect_gaps), when the session's numbers
            // must be contiguous.
            update_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", "application/json");
            json j = response;
            resp.body = j.dump();
            keep_answer(*claim, resp);
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/chargingdata/{ChargingDataRef}/release",
        [&li_poi,
         &charging_data_store,
         &repeated_requests,
         &release_counter,
         &balance_client,
         &cdr_writer,
         &cdr_gap_checker,
         &rating_decision_store,
         &usage_ledger,
         usage_settlement_mode,
         sms_rating_group,
         &chf_instance_id](const sbi_core::http2::Request& req) {
            // TS 33.128 clause 7.19.3.1: the CHF "receives a ChargingDataRequest over the Nchf
            // interface for a target" (ADR-0488).
            if (li_poi) {
                li_poi->report_charging_data_request(req.body, /*offline=*/false);
            }
            std::unique_ptr<chf::RepeatedRequests::Claim> claim;
            if (auto repeat = answer_to_repeat(repeated_requests, req, claim)) {
                return *std::move(repeat);
            }
            // Real spec shape (requestBody required: true, schema ChargingDataRequest) -- parsed
            // for validation/mandatory-field-checking parity with Create.
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<
                sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>(req, err);
            if (!body.has_value()) {
                return err;
            }
            chf::complete(*body);

            const bool single_sms = chf::add_single_sms_usage(
                *body, sms_rating_group, chf::SmsPhase::Termination); // ADR-0848
            const auto ref = req.path_params.at("ChargingDataRef");
            // ADR-0057: finalize (real permanent debit + unreserve) whatever this session
            // reserved, BEFORE releasing the ref -- get_supi/get_reserved_total read
            // chf:cdr:content:{ref}, which release() keeps only for a while (ADR-0957).
            const auto supi = charging_data_store.get_supi(ref);
            const auto reserved_total = charging_data_store.get_reserved_total(ref);
            // ADR-0297: what was granted across this session, to proportion the debit against.
            const auto grants = charging_data_store.get_grants(ref);
            const auto request_key = idempotency_key_of(req).value_or("");
            if (!charging_data_store.is_active(ref)) {
                if (charging_data_store.ended_by(ref, request_key)) { // ADR-0888
                    sbi_core::http2::Response done;
                    done.status = 204;
                    keep_answer(*claim, done);
                    return done;
                }
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No active charging data resource " + ref, std::nullopt);
            }
            // ADR-0862: the session ends (release() below) after it is settled and its CDR is
            // written. It was the other way round, and a CHF that died in between left the money
            // held and no final CDR, with nothing to repeat.
            if (!charging_data_store.lock_for_release(ref, request_key)) {
                return sbi_core::http2::problem_response(503,
                                                         "Service Unavailable",
                                                         "another request is ending " + ref,
                                                         "SYSTEM_FAILURE");
            }
            // ADR-0297: what the consumer actually reported used, summed across every
            // usedUnitContainer of every rating group -- the real TS 32.291 figure that was
            // previously decoded, written to the CDR, and then ignored when charging.
            // ADR-0804: in release_figure mode (the default) that is this Release's figure alone;
            // in sum_of_intervals mode it is every Update's interval plus this Release's, each
            // invocationSequenceNumber counted once.
            const auto settled = chf::settlement_units(
                chf::settlement_mode_of(usage_settlement_mode, *body), usage_ledger, ref, *body);
            // ADR-0890: each rating group at its own price.
            const auto parts = chf::settlement_parts(grants, settled);
            const auto amount_to_debit = chf::settlement_amount(parts);
            if (supi.has_value() && !supi->empty()) {
                spdlog::info("chf: Release finalize for {} -- reserved {}, debiting {} "
                             "(used {} of {} octets, {} of {} service units, {} of {} s, {} rating "
                             "group(s))",
                             ref,
                             reserved_total,
                             amount_to_debit,
                             settled.volume,
                             grants.total.granted_volume,
                             settled.service_units,
                             grants.total.granted_service_units,
                             settled.time,
                             grants.total.granted_time,
                             parts.size());
                chf::finalize_subscriber_balance(balance_client,
                                                 *supi,
                                                 reserved_total,
                                                 amount_to_debit,
                                                 "Nchf_ConvergedCharging_Release " + ref,
                                                 ref,
                                                 charging_data_store.is_postpaid(ref),
                                                 charging_data_store.get_counted(ref),
                                                 chf::shares_of(parts));
            }
            const bool included = std::any_of(grants.groups.begin(),
                                              grants.groups.end(),
                                              [](const auto& g) { return g.included > 0.0; });
            if (included) { // ADR-1006
                chf::settle_included(balance_client,
                                     grants,
                                     supi.value_or(""),
                                     ref,
                                     "Nchf_ConvergedCharging_Release " + ref,
                                     parts);
            }
            if (reserved_total > 0.0 || included) { // ADR-0867
                rating_decision_store.record(
                    chf::settlement_decision(ref,
                                             supi.value_or(""),
                                             parts,
                                             amount_to_debit,
                                             charging_data_store.get_reserved_currency(ref)));
            }
            // P4.4/ADR-0058: a real, final CDR row for this session -- reserved_cost here is the
            // session's TOTAL committed cost (finalize_subscriber_balance's own real amount). Since
            // ADR-0949 it is divided over the rating groups before it is written.
            try {
                chf::CdrRecord cdr{};
                cdr.charging_data_ref = ref;
                cdr.invocation_sequence_number = body->invocationSequenceNumber;
                cdr.service_type = "ConvergedCharging";
                cdr.operation = "Release";
                cdr.subscriber_identifier = supi.value_or("");
                cdr.nf_consumer_node_functionality =
                    body->nfConsumerIdentification.nodeFunctionality.value;
                cdr.recording_network_function_id = chf_instance_id;
                if (single_sms) {
                    cdr.rating_group = sms_rating_group; // ADR-0848
                } else {
                    // ADR-0853: the rating group, when the session had one; what was used in all.
                    cdr.rating_group = chf::only_rating_group(*body);
                    if (settled.volume > 0) {
                        cdr.used_total_volume = settled.volume;
                    } else if (const auto carried = chf::qos_flow_volume(*body); carried > 0) {
                        cdr.used_total_volume = carried; // ADR-0919
                    }
                }
                chf::set_serving_network(
                    cdr,
                    chf::collect_charging_attributes(
                        *body, sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging{}));
                // ADR-0849: what the session cost, not what was held for it: a bill is made from
                // this row. Nothing used (or an undelivered SMS) costs nothing.
                if (amount_to_debit > 0.0) {
                    cdr.reserved_cost = amount_to_debit;
                    cdr.reserved_cost_currency = charging_data_store.get_reserved_currency(ref);
                }
                // Real TS 32.291 `invocationTimeStamp` from the Release request itself, falling
                // back to write time only if the peer sent something unparseable (see
                // write_converged_charging_cdr's own header for why this is not now()).
                cdr.invocation_time_stamp =
                    sbi_core::parse_rfc3339_to_time_t(body->invocationTimeStamp)
                        .value_or(
                            std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
                // ADR-0349 fixed "detected then dropped" for Create and Update, which both reach
                // the CDR through write_converged_charging_cdr(). Release does not -- it builds its
                // record by hand right here -- so it kept dropping the charging type even though
                // the Release request carries the very same TS 32.291 block. Every Release row in
                // the previous 1.9M-CDR run has an empty charging_information_type as a result,
                // which is 20% of the corpus unusable for per-service analytics.
                if (const auto detected = chf::detect_charging_information(*body);
                    detected.present()) {
                    cdr.charging_information_type = detected.type;
                    cdr.service_charging_information = detected.payload.dump();
                }
                // ADR-0949: one for each service, as an Update has it (ADR-0892): a bill and a
                // check of the charges need to know which one the money is for. An SMS is one
                // already.
                for (const auto& each :
                     chf::closing_cdrs(cdr,
                                       single_sms ? std::vector<chf::ClosingShare>{}
                                                  : chf::closing_shares(parts, settled))) {
                    cdr_writer.write(each);
                }

                // P12 (ADR-0282): CDR sequence-gap detection, raised as a business alarm.
                //
                // docs/DATA_MODEL.md's E4 says a gap "is itself a P12 business-level alarm
                // condition, not just a log line". CdrWriter::detect_gaps has existed since
                // ADR-0058 and was never called by anything -- the detection was built, the alarm
                // was not. Release is the right moment: the session is over, so its sequence
                // numbers should be contiguous, and a hole means a charging record for this
                // session never reached the CDR store. That is lost revenue, not a diagnostic.
                // ADR-0858: checked in the background, so the consumer does not wait for Doris.
                cdr_gap_checker.check(ref);
            } catch (const std::exception& e) {
                spdlog::warn(
                    "chf: CDR write to Doris failed for ChargingDataRef={}: {}", ref, e.what());
            }
            if (chf::settlement_mode_of(usage_settlement_mode, *body) ==
                chf::UsageSettlementMode::kSumOfIntervals) {
                usage_ledger.erase(ref); // settled: the sum is not needed again (ADR-0804)
            }
            charging_data_store.release(ref, request_key);
            charging_data_store.remove_open_sms(ref);

            release_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 204;
            keep_answer(*claim, resp);
            return resp;
        });

    // --- Nchf_OfflineOnlyCharging (TS 32.291, P4.2/ADR-0055) ---
    //
    // Real spec shape confirmed directly against TS32291_Nchf_OfflineOnlyCharging.yaml: unlike
    // ConvergedCharging, ChargingDataResponse_Nchf_OfflineOnlyCharging carries no
    // multipleUnitInformation/grantedUnit field at all -- offline charging (e.g. bulk SMS,
    // delayed-CDR events) records usage for later billing, it does not grant real-time online
    // quota. So this handler set does NOT call the rating engine (build_rating_grant) at all,
    // unlike Create/Update above -- a real, spec-driven difference, not an oversight.

    server.add_route("POST",
                     std::string(kOfflineApiRoot) + "/offlinechargingdata",
                     [&li_poi, &offline_charging_data_store, &offline_create_counter](
                         const sbi_core::http2::Request& req) {
                         // TS 33.128 clause 7.19.3.1: the CHF "receives a ChargingDataRequest over
                         // the Nchf interface for a target" (ADR-0488).
                         if (li_poi) {
                             li_poi->report_charging_data_request(req.body, /*offline=*/true);
                         }
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<
                             sbi_gen::ChargingDataRequest_Nchf_OfflineOnlyCharging>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }

                         const auto ref = offline_charging_data_store.create();

                         sbi_gen::ChargingDataResponse_Nchf_OfflineOnlyCharging response{};
                         response.invocationTimeStamp =
                             sbi_core::format_rfc3339(std::chrono::system_clock::now());
                         response.invocationSequenceNumber = body->invocationSequenceNumber;

                         offline_create_counter->Add(1);

                         sbi_core::http2::Response resp;
                         resp.status = 201;
                         resp.headers.emplace("content-type", "application/json");
                         resp.headers.emplace("location",
                                              std::string(kOfflineApiRoot) +
                                                  "/offlinechargingdata/" + ref);
                         json j = response;
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route("POST",
                     std::string(kOfflineApiRoot) +
                         "/offlinechargingdata/{OfflineChargingDataRef}/update",
                     [&li_poi, &offline_charging_data_store, &offline_update_counter](
                         const sbi_core::http2::Request& req) {
                         // TS 33.128 clause 7.19.3.1: the CHF "receives a ChargingDataRequest over
                         // the Nchf interface for a target" (ADR-0488).
                         if (li_poi) {
                             li_poi->report_charging_data_request(req.body, /*offline=*/true);
                         }
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<
                             sbi_gen::ChargingDataRequest_Nchf_OfflineOnlyCharging>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }

                         const auto ref = req.path_params.at("OfflineChargingDataRef");
                         if (!offline_charging_data_store.is_active(ref)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No active offline charging data resource " + ref,
                                 std::nullopt);
                         }

                         sbi_gen::ChargingDataResponse_Nchf_OfflineOnlyCharging response{};
                         response.invocationTimeStamp =
                             sbi_core::format_rfc3339(std::chrono::system_clock::now());
                         response.invocationSequenceNumber = body->invocationSequenceNumber;

                         offline_update_counter->Add(1);

                         sbi_core::http2::Response resp;
                         resp.status = 200;
                         resp.headers.emplace("content-type", "application/json");
                         json j = response;
                         resp.body = j.dump();
                         return resp;
                     });

    server.add_route("POST",
                     std::string(kOfflineApiRoot) +
                         "/offlinechargingdata/{OfflineChargingDataRef}/release",
                     [&li_poi, &offline_charging_data_store, &offline_release_counter](
                         const sbi_core::http2::Request& req) {
                         // TS 33.128 clause 7.19.3.1: the CHF "receives a ChargingDataRequest over
                         // the Nchf interface for a target" (ADR-0488).
                         if (li_poi) {
                             li_poi->report_charging_data_request(req.body, /*offline=*/true);
                         }
                         sbi_core::http2::Response err;
                         auto body = sbi_core::http2::parse_json_body<
                             sbi_gen::ChargingDataRequest_Nchf_OfflineOnlyCharging>(req, err);
                         if (!body.has_value()) {
                             return err;
                         }

                         const auto ref = req.path_params.at("OfflineChargingDataRef");
                         if (!offline_charging_data_store.release(ref)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No active offline charging data resource " + ref,
                                 std::nullopt);
                         }
                         offline_release_counter->Add(1);

                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // --- Nchf_SpendingLimitControl (TS 29.594, P4.2/ADR-0055) ---
    //
    // Real spec shape confirmed directly against TS29594_Nchf_SpendingLimitControl.yaml: CHF is
    // the SERVER for this service (PCF subscribes TO CHF), unlike the "N28 wiring" phrase in
    // CHARGING_PROMPT.md's P4.2 prompt might suggest at a glance -- see ADR-0055 for the full
    // finding. Subscribe/Update/Unsubscribe below are real, live resource CRUD.
    //
    // UPDATE (ADR-0072, gap-closure: real N28 end-to-end): `currentStatus` is no longer a
    // hardcoded "unknown" -- it's a real, configurable value (PolicyCounterConfigStore, Redis-
    // backed) set via this project's own `/chf-admin/v1/policy-counters/{policyCounterId}` PUT
    // endpoint (NOT a 3GPP-defined resource -- real, disclosed, this project's own operator/GUI
    // config surface, since the spec itself leaves the actual status values operator-defined). The
    // real statusNotification callback (CHF as client, POSTing `{notifUri}/notify`) is now
    // implemented too, triggered by that same admin endpoint -- every active subscription naming
    // the changed policyCounterId gets a real push. UPDATE (ADR-0833): a counter configured in
    // `policy_counters` follows the subscriber's own spending instead, and pushes by itself.

    server.add_route(
        "POST",
        std::string(kSpendingLimitApiRoot) + "/subscriptions",
        [&spending_limit_store, &policy_counter_config_store, &spending_limit_subscribe_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SpendingLimitContext>(req, err);
            if (!body.has_value()) {
                return err;
            }

            const auto status =
                chf::build_spending_limit_status(*body, policy_counter_config_store);
            const auto id = spending_limit_store.create(*body);
            spending_limit_subscribe_counter->Add(1);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 std::string(kSpendingLimitApiRoot) + "/subscriptions/" + id);
            json j = status;
            resp.body = j.dump();
            return resp;
        });

    server.add_route(
        "PUT",
        std::string(kSpendingLimitApiRoot) + "/subscriptions/{subscriptionId}",
        [&spending_limit_store, &policy_counter_config_store, &spending_limit_update_counter](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::SpendingLimitContext>(req, err);
            if (!body.has_value()) {
                return err;
            }

            const auto id = req.path_params.at("subscriptionId");
            if (!spending_limit_store.update(id, *body)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No active spending limit subscription " +
                                                             id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            spending_limit_update_counter->Add(1);

            const auto status =
                chf::build_spending_limit_status(*body, policy_counter_config_store);
            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", "application/json");
            json j = status;
            resp.body = j.dump();
            return resp;
        });

    server.add_route("DELETE",
                     std::string(kSpendingLimitApiRoot) + "/subscriptions/{subscriptionId}",
                     [&spending_limit_store,
                      &spending_limit_unsubscribe_counter](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         if (!spending_limit_store.remove(id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "No active spending limit subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         spending_limit_unsubscribe_counter->Add(1);

                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // ADR-0072 (gap-closure: real N28 end-to-end). Real, THIS-PROJECT-OWNED operator/GUI config
    // endpoint -- NOT a 3GPP-defined resource (no such path exists in TS29594; PolicyCounterInfo.
    // currentStatus is explicitly operator-defined per that spec's own text, see stores.hpp's own
    // PolicyCounterConfigStore comment). Setting a status here is also the real trigger this
    // project's own statusNotification push now has: every currently-active subscription that
    // named this policyCounterId gets a real POST to `{notifUri}/notify` with the freshly-rebuilt
    // SpendingLimitStatus, closing the loop the file's own original header comment disclosed as
    // not-yet-implemented ("no real policy-counter-breach-detection engine exists yet to trigger
    // them from" -- this admin endpoint IS that trigger, operator/GUI-driven rather than
    // usage-driven, a real and disclosed choice given no real balance-threshold-crossing engine
    // exists in this codebase to trigger it automatically instead).
    server.add_route(
        "PUT",
        "/chf-admin/v1/policy-counters/{policyCounterId}",
        [&policy_counter_config_store, &spending_limit_store, &notify_client, &spending_counters](
            const sbi_core::http2::Request& req) {
            json body;
            try {
                body = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            if (!body.contains("currentStatus") || !body["currentStatus"].is_string()) {
                // TS 29.500 Table 5.2.7.2-1 NOTE 1: invalidParams names the member (ADR-0630).
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "body must be {\"currentStatus\": \"<string>\"}",
                    "MANDATORY_IE_INCORRECT",
                    {sbi_core::invalid_body_ie(json::json_pointer("/currentStatus"),
                                               body.contains("currentStatus") ? "must be a string"
                                                                              : "missing")});
            }
            const auto policy_counter_id = req.path_params.at("policyCounterId");
            if (spending_counters.manages(policy_counter_id)) {
                return sbi_core::http2::problem_response(
                    403,
                    "Forbidden",
                    "policy counter " + policy_counter_id +
                        " follows each subscriber's spending (policy_counters); its status cannot "
                        "be set by hand",
                    "MODIFICATION_NOT_ALLOWED");
            }
            const std::string new_status = body["currentStatus"].get<std::string>();
            policy_counter_config_store.set_status(policy_counter_id, new_status);

            std::size_t notified = 0;
            for (auto& [subscription_id, context] : spending_limit_store.list_all()) {
                if (!context.notifUri.has_value() || !context.policyCounterIds.has_value() ||
                    std::find(context.policyCounterIds->begin(),
                              context.policyCounterIds->end(),
                              policy_counter_id) == context.policyCounterIds->end()) {
                    continue;
                }
                const auto status =
                    chf::build_spending_limit_status(context, policy_counter_config_store);
                sbi_core::http2::ClientRequest notify_req;
                notify_req.method = "POST";
                notify_req.url = *context.notifUri + "/notify";
                notify_req.headers.emplace(sbi_core::headers::kCallback,
                                           "Nchf_SpendingLimitControl_statusNotification");
                notify_req.headers.emplace("content-type", "application/json");
                json j = status;
                notify_req.body = j.dump();
                auto notify_resp = notify_client.send(notify_req);
                if (!notify_resp.has_value() || notify_resp->status != 204) {
                    spdlog::warn("chf: statusNotification push to {} failed for subscription {}",
                                 *context.notifUri,
                                 subscription_id);
                } else {
                    ++notified;
                }
            }
            spdlog::info("chf: policy counter {} set to '{}', pushed to {} subscription(s)",
                         policy_counter_id,
                         new_status,
                         notified);

            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-1003: a fact that prices depend on. {"value": true|false|number|string|null, "until"?,
    // "since"?}. Not a 3GPP resource, as the routes above.
    server.add_route(
        "PUT",
        "/chf-admin/v1/facts/{subject}/{fact}",
        [&charging_data_store, &strange_use](const sbi_core::http2::Request& req) {
            const auto refuse = [](const std::string& why) {
                return sbi_core::http2::problem_response(400, "Bad Request", why, std::nullopt);
            };
            const auto body = json::parse(req.body, nullptr, false);
            const auto& subject = req.path_params.at("subject");
            const auto& fact = req.path_params.at("fact");
            if (!chf::Facts::is_subject(subject) || !chf::Facts::is_fact(fact)) {
                return refuse("the name of the subject or of the fact is not possible");
            }
            if (!body.is_object() || !body.contains("value") || body.at("value").is_structured() ||
                body.at("value").dump().size() > 256 ||
                body.size() != 1U + body.count("until") + body.count("since")) {
                return refuse(
                    R"(body must be {"value": one value, "until"?: a time, "since"?: a time})");
            }
            std::optional<std::int64_t> since;
            if (body.contains("since")) {
                const auto time = body.at("since").is_string()
                                      ? sbi_core::parse_rfc3339(body.at("since").get<std::string>())
                                      : std::nullopt;
                if (!time.has_value()) {
                    return refuse("since must be a time");
                }
                since =
                    std::chrono::duration_cast<std::chrono::milliseconds>(time->time_since_epoch())
                        .count();
            }
            std::optional<std::int64_t> until;
            if (body.contains("until")) {
                const auto time =
                    body.at("until").is_string()
                        ? sbi_core::parse_rfc3339_to_time_t(body.at("until").get<std::string>())
                        : std::nullopt;
                if (!time.has_value() || *time * 1000 <= chf::unix_ms()) {
                    return refuse("until must be a time to come");
                }
                until = static_cast<std::int64_t>(*time) * 1000;
            }
            charging_data_store.facts().set(subject, fact, body.at("value"), until, since);
            if (strange_use.has_value() && fact == chf::StrangeUse::kSeen &&
                body.at("value") == true) {
                strange_use->seen(subject);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    server.add_route(
        "GET",
        "/chf-admin/v1/facts/{subject}",
        [&charging_data_store](const sbi_core::http2::Request& req) {
            return sbi_core::http2::Response::json(
                200, charging_data_store.facts().now({req.path_params.at("subject")}).dump());
        });

    // ADR-1011: what a customer answers, from the SMSC or from an app of the operator:
    // {"supi", "text"}. Not a 3GPP resource, as the routes above.
    server.add_route(
        "POST",
        "/chf-admin/v1/strange-use/answers",
        [&strange_use](const sbi_core::http2::Request& req) {
            const auto body = json::parse(req.body, nullptr, false);
            if (!body.is_object() || !body.contains("supi") || !body.at("supi").is_string() ||
                !chf::Facts::is_subject(body.at("supi").get<std::string>()) ||
                !body.contains("text") || !body.at("text").is_string()) {
                return sbi_core::http2::problem_response(
                    400, "Bad Request", R"(body must be {"supi", "text"})", std::nullopt);
            }
            const auto supi = body.at("supi").get<std::string>();
            const auto how = strange_use.has_value()
                                 ? strange_use->answer(supi, body.at("text").get<std::string>())
                                 : chf::StrangeUse::Answer::NotAsked;
            if (how == chf::StrangeUse::Answer::NotAsked) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "nothing was asked of this customer", std::nullopt);
            }
            if (how == chf::StrangeUse::Answer::NotUnderstood) {
                return sbi_core::http2::problem_response(
                    400, "Bad Request", "neither of the two answers", std::nullopt);
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0867: how the charge of a session came about, and the same calculated again from what was
    // stored then, whatever the catalogue says now. Not a 3GPP resource, as the route above.
    server.add_route("GET",
                     "/chf-admin/v1/charges/{chargingDataRef}",
                     [&rating_decision_store](const sbi_core::http2::Request& req) {
                         const auto& ref = req.path_params.at("chargingDataRef");
                         const auto decisions =
                             rating_decision_store.find_by_charging_data_ref(ref);
                         if (decisions.empty()) {
                             return sbi_core::http2::problem_response(
                                 404, "Not Found", "No rating decision for " + ref, std::nullopt);
                         }
                         json out{{"chargingDataRef", ref}, {"decisions", decisions}};
                         if (const auto again = chf::rate_again(decisions); again.has_value()) {
                             out["calculatedAgain"] = *again;
                         }
                         return sbi_core::http2::Response::json(200, out.dump());
                     });

    // ADR-0833: the operator removed a subscriber. Every subscription for them ends with
    // TS 29.594's subscriptionTermination, and their counters go. Not a 3GPP resource, as the route
    // above.
    server.add_route(
        "DELETE",
        "/chf-admin/v1/subscribers/{supi}",
        [&spending_limit_store, &spending_counters, &notify_client](
            const sbi_core::http2::Request& req) {
            const auto supi = req.path_params.at("supi");
            for (const auto& [subscription_id, context] : spending_limit_store.list_for(supi)) {
                spending_limit_store.remove(subscription_id);
                if (!context.notifUri.has_value()) {
                    continue;
                }
                sbi_gen::SubscriptionTerminationInfo info{};
                info.supi = supi;
                info.notifId = context.notifId;
                info.termCause = json("REMOVED_SUBSCRIBER")
                                     .get<sbi_gen::TerminationCause_Nchf_SpendingLimitControl>();
                sbi_core::http2::ClientRequest term;
                term.method = "POST";
                term.url = *context.notifUri + "/terminate";
                term.headers.emplace(sbi_core::headers::kCallback,
                                     "Nchf_SpendingLimitControl_subscriptionTermination");
                term.headers.emplace("content-type", "application/json");
                term.body = json(info).dump();
                const auto resp = notify_client.send(term);
                if (!resp.has_value() || resp->status != 204) {
                    spdlog::warn("chf: {} was not told that subscription {} ended (status {})",
                                 *context.notifUri,
                                 subscription_id,
                                 resp.has_value() ? resp->status : -1);
                }
            }
            spending_counters.forget(supi);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(
        run_nrf_lifecycle, chf_instance_id, nrf_base_url, profile_ipv4, port);
    // ADR-0786: joined (after a stop request) when main() returns, before catalog_snapshot goes and
    // before the exit handlers run.
    std::jthread catalog_snapshot_refresh(
        run_catalog_snapshot_refresh,
        std::ref(catalog_snapshot),
        static_cast<int>(catalog_snapshot_refresh_interval_seconds));

    const chf::PartnerAccess partner_access(
        std::move(visited_networks),
        [&charging_data_store](const std::string& ref, const std::string& network) {
            charging_data_store.set_visited_network(ref, network);
        },
        [&charging_data_store](const std::string& ref) {
            return charging_data_store.visited_network(ref);
        });
    server.set_interceptor([&partner_access](const auto& req, const auto& route, const auto& next) {
        return partner_access.handle(req, route, std::string(kApiRoot) + "/chargingdata", next);
    });

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("chf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("chf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);

    // ADR-0353: flush billing data HERE, not in ~CdrWriter.
    //
    // run_multi_threaded returns once SIGTERM stops the io_context, and the obvious place to
    // flush is CdrWriter's destructor -- which ADR-0338 wrote for exactly this. It is never
    // reached. DiameterServer and CapServer are declared after cdr_writer, so they are destroyed
    // BEFORE it, and their destructors hang: each closes its listener and joins an accept thread
    // that is blocked in accept()/sctp_accept(), and closing a socket from another thread does not
    // reliably wake a blocked accept on Linux. Confirmed from the live thread stacks of a hung
    // shutdown (inet_csk_accept, sctp_accept, and main in futex_do_wait joining them), not guessed.
    //
    // So the flush is explicit and happens before any destructor runs. An orderly `docker stop` or
    // Kubernetes eviction then keeps its CDRs even though teardown afterwards is still ugly.
    //
    // The hang itself is fixed too (shutdown(2) before close in both server destructors, same
    // ADR), so this exits 0 rather than waiting for the grace period's SIGKILL. The explicit flush
    // stays regardless: billing data should not depend on teardown order surviving a future edit.
    if (const auto flushed = cdr_writer.flush(); flushed > 0) {
        spdlog::info("chf: flushed {} buffered CDR(s) before exit", flushed);
    }
    return 0;
}
