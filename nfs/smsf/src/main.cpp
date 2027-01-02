// nfs/smsf: SMSF (SMS Function), Nsmsf_SMService. Source:
// specs/5G_APIs-REL-19/TS29540_Nsmsf_SMService.yaml (v2.4.0), commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6. This project's fourteenth NF, second Tier 2 NF built
// under the continuous move-to-next-NF process (docs/DECISIONS.md ADR-0184), following 5G-EIR
// (ADR-0187). All 5 real operations implemented -- SMSF's entire real spec surface is 1 file, so
// this is another real, COMPLETE NF, not a disclosed partial slice:
//   PUT    {apiRoot}/ue-contexts/{supi}              SMServiceActivation
//   PATCH  {apiRoot}/ue-contexts/{supi}              SMSServiceParameterUpdate
//   DELETE {apiRoot}/ue-contexts/{supi}              SMServiceDeactivation
//   POST   {apiRoot}/ue-contexts/{supi}/sendsms      SendSMS
//   POST   {apiRoot}/ue-contexts/{supi}/send-mt-sms  SendMtSMS
//
// `SendSMS`/`SendMtSMS` use real `multipart/related` bodies (RFC 2046/2387, a JSON part plus an
// opaque binary SMS-payload part) -- built on the existing `sbi_core::multipart` codec already
// used by nfs/amf and nfs/smf (see libs/sbi-core/include/sbi_core/multipart.hpp), not new
// infrastructure. `SendMtSMS`'s own JSON schemas (`SmsData`/`SmsDeliveryData`) are a real
// cross-file $ref into `specs/5G_APIs-REL-19/TS29577_Nipsmgw_SMService.yaml` (IP-SM-GW's own
// service) -- only those two schemas are used here; IP-SM-GW's own `put`/`post` operations are
// out of scope for this NF and not implemented.
//
// `SendSMS` is the stage-3 form of stage-2 Nsmsf_SMService_UplinkSMS (the YAML's own SmsRecordData
// description). Since ADR-0486 it implements TS 23.502 clause 4.13.3.3's MO SMS over NAS at the
// SMSF: the binary part is decoded as TS 24.011 CP/RP and TS 23.040 TPDU (libs/sms-core,
// sms_procedures.hpp), and the CP-ACK (step 2c) and the RP reply (steps 6a-6b) go back to the UE
// via Namf_Communication_N1N2MessageTransfer (n1n2_sender.hpp). The SMSF's LI IRI-POI (li_poi.hpp,
// TS 33.128 clause 6.2.5.3) reports SMSMessage and SMSReport for a target UE.
//
// `SendMtSMS` is the stage-3 form of Nsmsf_SMService_MtForwardSm (TS 23.540 clause 6.4.2.2). Since
// ADR-0486 increment 4 it implements TS 23.502 clauses 4.13.3.6-4.13.3.7 (MT SMS over NAS, SMSF
// side): Namf_MT_EnableUEReachability, the CP-DATA(RP-DATA) to the UE via N1N2MessageTransfer, the
// UE's CP-ACK and delivery report back through UplinkSMS, the closing CP-ACK, and the delivery
// report in the 200 response (mt_sms.hpp, which also lists its disclosed interpretations).
//
// ADR-0843: an SMS-SUBMIT goes to the SMS-IWMSC found through the NRF
// (Niwmsc_SMService_MoForwardSm, iwmsc_forwarder.hpp) and its delivery report becomes the RP reply.
// With no SMS-IWMSC (none registered, discovery failed, or mo_sms.iwmsc.enabled false) it is
// answered with an RP-ERROR + SMS-SUBMIT-REPORT (configurable causes, config/smsf.json `mo_sms`),
// never an RP-ACK that would claim a Service Centre took it. `SendSMS` answers
// SMS_DELIVERY_SMSF_ACCEPTED either way ("accepted for further processing", not "delivered").
// The SMSC (ADR-0844) calls `SendMtSMS`. The AMF address is configuration (`amf_base_url`), not
// UeSmsContextData.amfId.
//
// ADR-0845 (N21): SMServiceActivation registers the SMSF at the UDM for each new access type, reads
// the SMS Management Subscription data and authorizes the user (TS 23.502 4.13.3.1 steps 7a-7c,
// TS 29.540 5.2.2.2.2); SMServiceDeactivation deregisters it (4.13.3.2). The subscription also
// decides each MO SMS (RP-ERROR) and MT SMS (403 SERVICE_NOT_ALLOWED). udm_client.hpp and
// sms_subscription.hpp list what is not done.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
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
#include "sbi_core/problem_details.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

#include "TS29518_Namf_MT.hpp"
#include "TS29540_Nsmsf_SMService.hpp"
#include "TS29577_Nipsmgw_SMService.hpp"
#include "iwmsc_forwarder.hpp"
#include "li_poi.hpp"
#include "message_types.hpp"
#include "mt_sms.hpp"
#include "n1n2_sender.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/table_copy.hpp"
#include "nf_config/valkey_state.hpp"
#include "sms_charging.hpp"
#include "sms_procedures.hpp"
#include "sms_subscription.hpp"
#include "stores.hpp"
#include "udm_client.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/smsf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/smsf/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "SMSF";
constexpr const char* kApiRoot = "/nsmsf-sms/v2";
// ADR-0845: the longest an MT SMS waits for the user's Activate / Deactivate in progress.
constexpr std::chrono::seconds kActivationWait{5};

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// ProblemDetails with an application error `cause` (TS 29.540 table 6.1.7.3-1, TS 29.500 table
// 5.2.7.2-1).
sbi_core::http2::Response problem_with_cause(int status,
                                             const std::string& title,
                                             const std::string& detail,
                                             const std::string& cause) {
    sbi_core::http2::Response r;
    r.status = status;
    r.headers.emplace("content-type", "application/problem+json");
    r.body = json(sbi_core::make_problem_details(status, title, detail, cause)).dump();
    return r;
}

// ADR-0848: RP causes (TS 24.011 table 8.4) for an SMS that got no RP answer from the phone.
constexpr std::uint8_t kDestinationOutOfOrder = 27;
constexpr std::uint8_t kCongestion = 42;

// The cause in an RP-ERROR; nullopt for an RP-ACK.
std::optional<std::uint8_t> rp_failure(const sms_core::RpMessage& rp) {
    if (rp.mti == sms_core::RpMti::AckNetworkToMs || rp.mti == sms_core::RpMti::AckMsToNetwork) {
        return std::nullopt;
    }
    return rp.cause.value_or(111); // Protocol error, unspecified
}

// What the UE SMS context knows for an SMS's charging request.
smsf::ChargedSms charged_sms(const std::string& supi, const json& ue_context, bool originated) {
    smsf::ChargedSms sms;
    sms.mobile_originated = originated;
    sms.supi = supi;
    const auto text = [&](const char* key) {
        const auto it = ue_context.find(key);
        return it != ue_context.end() && it->is_string()
                   ? std::optional<std::string>(it->get<std::string>())
                   : std::nullopt;
    };
    sms.gpsi = text("gpsi");
    sms.pei = text("pei");
    sms.ue_time_zone = text("ueTimeZone");
    sms.rat_type = text("ratType");
    if (const auto it = ue_context.find("ueLocation"); it != ue_context.end()) {
        sms.user_location = *it;
    }
    return sms;
}

// LI identities for a UE: the SUPI, and pei/gpsi from the request if it has them, else from the
// UE SMS context the AMF activated.
smsf::LiIdentities li_identities(const std::string& supi,
                                 const json& ue_context,
                                 std::optional<std::string> pei,
                                 std::optional<std::string> gpsi) {
    const auto ctx_str = [&](const char* key) -> std::optional<std::string> {
        if (ue_context.contains(key) && ue_context.at(key).is_string()) {
            return ue_context.at(key).get<std::string>();
        }
        return std::nullopt;
    };
    smsf::LiIdentities ids;
    ids.supi = supi;
    ids.pei = pei ? pei : ctx_str("pei");
    ids.gpsi = gpsi ? gpsi : ctx_str("gpsi");
    return ids;
}

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/ausf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019). The thread is a
// std::jthread that main() stops and joins before it returns, as the UDR's (ADR-0757): detached, it
// could still be inside OpenSSL while the exit handlers freed OpenSSL's locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& smsf_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       std::uint16_t port) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/smsf/cert.pem",
        .key_path = CERTS_DIR "/smsf/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", smsf_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", smsf_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        // ADR-1106: the SMS router and the IP-SM-GW find it here.
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("nsmsf-sms", "v2", "2.4.0", profile_ipv4, port)})},
    };

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + smsf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("smsf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("smsf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = smsf_instance_id,
                                   .profile = profile,
                                   .log_name = "smsf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

int main() {
    sbi_core::init_logging("smsf");
    sbi_core::init_tracing("smsf");

    // ADR-0077 (user-directed, mandatory, project-wide): no DB URL/connection/deployment
    // parameter may be a hardcoded literal default in source -- real values live in the
    // checked-in config/smsf.json, with an env var override per key still available.
    const auto config = nf_config::load("smsf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "SMSF_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "smsf",
        nf_config::require<std::string>(config, "advertised_ipv4", "SMSF_ADVERTISED_IPV4"),
        nrf_base);

    sbi_core::init_metrics(metrics_bind_address);

    const std::string smsf_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("smsf: starting, nfInstanceId={}", smsf_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/smsf/cert.pem",
        .key_path = CERTS_DIR "/smsf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // ADR-1111: what this function knows is there after a restart.
    nf_config::NfState state(
        nf_config::state_valkey(config, "SMSF", "smsf"),
        nf_config::optional<std::string>(config, "state_name", "SMSF_STATE_NAME").value_or("smsf"));
    smsf::UeSmsContextStore contexts{state.map("contexts")};
    smsf::ActivationGate activation_gate;

    // ADR-0845: the UDM on N21. Off only where there is no UDM (tests of the SMSF alone): then
    // nobody can route an MT SMS to this SMSF and no subscription is checked.
    std::unique_ptr<smsf::UdmClient> udm;
    if (nf_config::optional<bool>(
            config, "udm_registration_enabled", "SMSF_UDM_REGISTRATION_ENABLED")
            .value_or(true)) {
        udm = std::make_unique<smsf::UdmClient>(
            smsf::UdmClientConfig{
                .base_url =
                    nf_config::require<std::string>(config, "udm_base_url", "SMSF_UDM_BASE_URL"),
                .smsf_instance_id = smsf_instance_id,
                .plmn_id = config.at("plmn_id"),
            },
            sbi_core::http2::TlsConfig{
                .cert_path = CERTS_DIR "/smsf/cert.pem",
                .key_path = CERTS_DIR "/smsf/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
            });
    } else {
        spdlog::warn("smsf: udm_registration_enabled is false: not registering at the UDM and not "
                     "checking SMS subscriptions");
    }
    const bool allow_without_subscription =
        nf_config::optional<bool>(config,
                                  "allow_without_sms_subscription_data",
                                  "SMSF_ALLOW_WITHOUT_SMS_SUBSCRIPTION_DATA")
            .value_or(false);

    // ADR-0486: MO SMS over NAS. RP-Cause / TP-FCS for the "no SMS-IWMSC" reply are configuration
    // (sms_procedures.hpp explains why the reply is an RP-ERROR, never an RP-ACK).
    smsf::MoSmsPolicy mo_sms_policy;
    if (config.contains("mo_sms")) {
        const auto& mo = config.at("mo_sms");
        mo_sms_policy.no_iwmsc_rp_cause =
            mo.value("no_iwmsc_rp_cause", mo_sms_policy.no_iwmsc_rp_cause);
        mo_sms_policy.no_iwmsc_tp_failure_cause =
            mo.value("no_iwmsc_tp_failure_cause", mo_sms_policy.no_iwmsc_tp_failure_cause);
    }
    // ADR-0843: MO SMS to the SMS-IWMSC over Niwmsc_SMService (iwmsc_forwarder.hpp), on unless
    // config/smsf.json's mo_sms.iwmsc.enabled is false.
    smsf::IwmscPolicy iwmsc_policy;
    mo_sms_policy.forward_to_iwmsc = true;
    if (config.contains("mo_sms") && config.at("mo_sms").contains("iwmsc")) {
        const auto& iw = config.at("mo_sms").at("iwmsc");
        mo_sms_policy.forward_to_iwmsc = iw.value("enabled", true);
        if (iw.contains("base_url") && !iw.at("base_url").get<std::string>().empty()) {
            iwmsc_policy.base_url = iw.at("base_url").get<std::string>();
        }
        iwmsc_policy.discovery_cache =
            std::chrono::seconds(iw.value("discovery_cache_seconds", 60));
        iwmsc_policy.workers = iw.value("workers", iwmsc_policy.workers);
        iwmsc_policy.max_queued = iw.value("max_queued", iwmsc_policy.max_queued);
    }
    // ADR-0486 increment 4: MT SMS (mt_sms.hpp). TR1N and the in-flight cap are configuration.
    smsf::MtSmsPolicy mt_sms_policy;
    if (config.contains("mt_sms")) {
        const auto& mt = config.at("mt_sms");
        mt_sms_policy.tr1n = std::chrono::milliseconds(
            static_cast<long long>(mt.value("tr1n_seconds", 40.0) * 1000.0));
        mt_sms_policy.max_concurrent = mt.value("max_concurrent", mt_sms_policy.max_concurrent);
        mt_sms_policy.repeats = mt.value("repeats", mt_sms_policy.repeats);
        mt_sms_policy.repeat_after =
            std::chrono::seconds(mt.value("repeat_after_seconds", std::int64_t{10}));
        mt_sms_policy.kept_for_urgent = mt.value("kept_for_urgent", mt_sms_policy.kept_for_urgent);
    }
    // ADR-1113: the message types that the operator enters on the console. Until they are read
    // once, every SMS is treated as without them: an SMS that arrives is worth more than a barring.
    std::atomic<std::shared_ptr<const smsf::MessageTypes>> message_types{
        std::make_shared<const smsf::MessageTypes>()};
    smsf::MessageLimits message_limits;
    std::optional<nf_config::TableCopy> message_type_table;
    if (const auto database =
            nf_config::optional<std::string>(config, "database_url", "SMSF_DATABASE_URL")
                .value_or("");
        !database.empty()) {
        message_type_table.emplace(
            database, "smsf", "message_type", [&message_types](const std::vector<json>& rows) {
                message_types.store(std::make_shared<const smsf::MessageTypes>(rows));
            });
    }
    smsf::MtTransactions mt_transactions(mt_sms_policy);
    // LI IRI-POI (ADR-0486), disabled unless config/smsf.json's li_poi.enabled is true; nullptr
    // keeps the SMSF's behaviour unchanged, the convention of every POI in this project.
    std::unique_ptr<smsf::SmsfLiPoi> li_poi;
    if (config.contains("li_poi") && config.at("li_poi").value("enabled", false)) {
        const auto& lp = config.at("li_poi");
        li_poi::Config poi_cfg;
        poi_cfg.x1_bind_address = lp.at("x1_bind_address").get<std::string>();
        poi_cfg.x1_port = lp.at("x1_port").get<std::uint16_t>();
        poi_cfg.ne_identifier = lp.value("ne_identifier", std::string{"smsf-poi"});
        poi_cfg.network_function_id = lp.value("network_function_id", smsf_instance_id);
        poi_cfg.interception_point_id =
            lp.value("interception_point_id", std::string{"SMSF-IRI-POI-1"});
        poi_cfg.mdf2_host = lp.at("mdf2_host").get<std::string>();
        poi_cfg.mdf2_port = lp.at("mdf2_port").get<std::uint16_t>();
        poi_cfg.mdf2_sni = lp.value("mdf2_sni", std::string{});
        poi_cfg.cert_path = CERTS_DIR "/smsf/cert.pem";
        poi_cfg.key_path = CERTS_DIR "/smsf/key.pem";
        poi_cfg.ca_path = CERTS_DIR "/ca/ca.crt";
        poi_cfg.x1_keepalive_p1_seconds = lp.value("x1_keepalive_p1_seconds", 60);
        poi_cfg.x1_keepalive_p2_seconds = lp.value("x1_keepalive_p2_seconds", 180);
        poi_cfg.x1_keepalive_p3_seconds = lp.value("x1_keepalive_p3_seconds", 300);
        poi_cfg.x1_allow_deactivate_all = lp.value("x1_allow_deactivate_all", true);
        li_poi = std::make_unique<smsf::SmsfLiPoi>(std::move(poi_cfg));
        li_poi->start();
    }

    // ADR-1013: the CHF is told whether an SMS came late, before its charge is closed.
    const auto charging_facts =
        sbi_core::make_charging_facts(config,
                                      "smsf",
                                      smsf_instance_id,
                                      nrf_base,
                                      sbi_core::http2::TlsConfig{
                                          .cert_path = CERTS_DIR "/smsf/cert.pem",
                                          .key_path = CERTS_DIR "/smsf/key.pem",
                                          .ca_path = CERTS_DIR "/ca/ca.crt",
                                      });
    const std::chrono::seconds late_after(
        nf_config::require<std::uint32_t>(config.at("mt_sms"), "late_after_seconds"));

    // ADR-0848: N46. Declared before the workers that report SMS outcomes to it.
    std::unique_ptr<smsf::SmsCharging> sms_charging;
    if (config.contains("sms_charging") && config.at("sms_charging").value("enabled", true)) {
        const auto& ch = config.at("sms_charging");
        smsf::ChargingPolicy policy;
        const auto mode = ch.at("mode").get<std::string>();
        const auto parsed = event_charging::parse_mode(mode);
        if (!parsed) {
            nf_config::fatal("smsf: sms_charging.mode must be ECUR, IEC or PEC, not \"" + mode +
                             "\"");
        }
        policy.mode = *parsed;
        policy.client.log_name = "smsf";
        policy.client.what = "SMS";
        policy.client.chf_base_url = ch.at("chf_base_url").get<std::string>();
        policy.charge_mo = ch.value("charge_mo", policy.charge_mo);
        policy.charge_mt = ch.value("charge_mt", policy.charge_mt);
        policy.client.continue_on_chf_failure =
            ch.value("continue_on_chf_failure", policy.client.continue_on_chf_failure);
        policy.refused_rp_cause = ch.value("refused_rp_cause", policy.refused_rp_cause);
        policy.chf_failure_rp_cause = ch.value("chf_failure_rp_cause", policy.chf_failure_rp_cause);
        policy.client.timeout = std::chrono::milliseconds(ch.value("timeout_ms", 3000));
        policy.client.report_attempts = ch.value("report_attempts", policy.client.report_attempts);
        policy.client.retry_interval =
            std::chrono::milliseconds(ch.value("retry_interval_ms", 2000));
        policy.client.retry_later = std::chrono::milliseconds(ch.value("retry_later_ms", 30000));
        policy.client.spool_dir =
            nf_config::optional<std::string>(ch, "spool_dir", "SMSF_SMS_CHARGING_SPOOL_DIR")
                .value_or("");
        if (policy.client.spool_dir.empty()) {
            spdlog::warn(
                "smsf: no sms_charging.spool_dir -- SMS outcomes the CHF has not taken are "
                "lost at a restart");
        }
        policy.client.workers = ch.value("workers", policy.client.workers);
        policy.client.max_queued = ch.value("max_queued", policy.client.max_queued);
        sms_charging =
            std::make_unique<smsf::SmsCharging>(std::move(policy),
                                                smsf_instance_id,
                                                config.value("plmn_id", json{}),
                                                sbi_core::http2::TlsConfig{
                                                    .cert_path = CERTS_DIR "/smsf/cert.pem",
                                                    .key_path = CERTS_DIR "/smsf/key.pem",
                                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                                });
        spdlog::info("smsf: SMS charging on N46, mode {}", mode);
    } else {
        spdlog::warn("smsf: SMS charging is off: no SMS is charged");
    }

    // Declared after li_poi so its worker (which may call li_poi) is joined first on teardown.
    const auto amf_base_url =
        nf_config::require<std::string>(config, "amf_base_url", "SMSF_AMF_BASE_URL");
    smsf::N1n2Sender n1n2_sender(amf_base_url,
                                 nrf_base,
                                 smsf_instance_id,
                                 sbi_core::http2::TlsConfig{
                                     .cert_path = CERTS_DIR "/smsf/cert.pem",
                                     .key_path = CERTS_DIR "/smsf/key.pem",
                                     .ca_path = CERTS_DIR "/ca/ca.crt",
                                 });

    // Declared after n1n2_sender: its workers hand replies to it, so they are joined first.
    smsf::IwmscForwarder iwmsc_forwarder(iwmsc_policy,
                                         nrf_base,
                                         smsf_instance_id,
                                         sbi_core::http2::TlsConfig{
                                             .cert_path = CERTS_DIR "/smsf/cert.pem",
                                             .key_path = CERTS_DIR "/smsf/key.pem",
                                             .ca_path = CERTS_DIR "/ca/ca.crt",
                                         });

    auto meter = sbi_core::get_meter("smsf");
    auto activation_counter = meter->CreateUInt64Counter("smsf_sm_service_activation_total",
                                                         "Total SMServiceActivation calls");
    auto param_update_counter = meter->CreateUInt64Counter(
        "smsf_sms_service_parameter_update_total", "Total SMSServiceParameterUpdate calls");
    auto deactivation_counter = meter->CreateUInt64Counter("smsf_sm_service_deactivation_total",
                                                           "Total SMServiceDeactivation calls");
    auto send_sms_counter =
        meter->CreateUInt64Counter("smsf_send_sms_total", "Total SendSMS calls");
    auto send_mt_sms_counter =
        meter->CreateUInt64Counter("smsf_send_mt_sms_total", "Total SendMtSMS calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service
    // (scope nsmsf-sms) unless `oauth2_required` is false -- the SMSF serves no notification route.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "SMSF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = smsf_instance_id,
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

    // --- Nsmsf_SMService: ue-contexts ---

    server.add_route(
        "PUT",
        std::string(kApiRoot) + "/ue-contexts/{supi}",
        [&contexts, &activation_gate, &udm, allow_without_subscription, &activation_counter](
            const sbi_core::http2::Request& req) {
            const auto supi = req.path_params.at("supi");
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::UeSmsContextData>(req, err);
            if (!body.has_value()) {
                return err;
            }

            activation_counter->Add(1);
            const json requested = *body;
            const auto turn = activation_gate.enter(supi);
            const auto current = contexts.get(supi);
            const auto plan = smsf::plan_access(current, requested);
            std::optional<smsf::SmsAuthorization> authorization;
            if (udm && !plan.to_register.empty()) {
                // Step 7a: register for each access type new to this context. On any failure
                // below, what this request registered is taken back.
                std::vector<std::string> registered;
                const auto refuse = [&](const smsf::UdmRefusal& r) {
                    spdlog::warn("smsf: SMS not activated for {}: {} {}", supi, r.cause, r.detail);
                    for (const auto& access : registered) {
                        udm->deregister_smsf(supi, access);
                    }
                    return problem_with_cause(
                        r.status, "SMS service not activated", r.detail, r.cause);
                };
                for (const auto& access : plan.to_register) {
                    if (const auto done = udm->register_smsf(supi, access); !done) {
                        return refuse(done.error());
                    }
                    registered.push_back(access);
                }
                // Steps 7b-7c and the service authorization of TS 29.540 5.2.2.2.2.
                const auto data = udm->sms_management_data(supi);
                if (!data) {
                    return refuse(data.error());
                }
                if (!data->has_value() && !allow_without_subscription) {
                    return refuse({403,
                                   "SERVICE_NOT_ALLOWED",
                                   "the UDM has no SMS Management Subscription data for " + supi});
                }
                authorization =
                    data->has_value() ? smsf::authorize_sms(**data) : smsf::SmsAuthorization{};
                if (!authorization->service_allowed()) {
                    return refuse({403,
                                   "SERVICE_NOT_ALLOWED",
                                   "the subscription of " + supi + " allows no SMS"});
                }
            }

            std::string etag;
            const bool created = contexts.put(supi, requested, etag);
            if (authorization) {
                contexts.set_authorization(supi, *authorization);
            }
            if (udm) {
                // TS 29.540 5.2.2.3.3 step 2a: an access type the AMF no longer lists.
                for (const auto& access : plan.to_deregister) {
                    udm->deregister_smsf(supi, access);
                }
                if (!plan.to_register.empty()) {
                    contexts.set_mt_missed(supi, false);
                } else if (contexts.mt_missed(supi)) {
                    // The UE is back and an MT SMS missed it. Registering again is how the UDM
                    // learns it is reachable for SMS (TS 23.540 5.1.8 step 2); the context
                    // already exists, so a failure here only leaves the SC its retry timer.
                    bool told = true;
                    for (const auto& access : smsf::access_types(requested)) {
                        if (const auto done = udm->register_smsf(supi, access); !done) {
                            spdlog::warn("smsf: UDM not told that {} is reachable for SMS: {}",
                                         supi,
                                         done.error().detail);
                            told = false;
                        }
                    }
                    contexts.set_mt_missed(supi, !told);
                }
            }

            if (created) {
                sbi_core::http2::Response resp;
                resp.status = 201;
                resp.headers.emplace("content-type", "application/json");
                resp.headers.emplace("location", std::string(kApiRoot) + "/ue-contexts/" + supi);
                resp.headers.emplace("etag", etag);
                resp.body = json(*body).dump();
                return resp;
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            resp.headers.emplace("etag", etag);
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kApiRoot) + "/ue-contexts/{supi}",
        [&contexts, &param_update_counter](const sbi_core::http2::Request& req) {
            const auto supi = req.path_params.at("supi");
            json patch_ops;
            try {
                patch_ops = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            auto patched = contexts.patch(supi, patch_ops);
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No UE SMS context for supi " + supi, "CONTEXT_NOT_FOUND");
            }
            param_update_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kApiRoot) + "/ue-contexts/{supi}",
        [&contexts, &activation_gate, &udm, &deactivation_counter](
            const sbi_core::http2::Request& req) {
            const auto supi = req.path_params.at("supi");
            // Real, disclosed: the YAML documents an optional `If-Match` precondition
            // header on this operation but declares no `412` response for a mismatch
            // -- accepted but not enforced, a real spec gap, not a shortcut (same
            // class as 5G-EIR's own disclosed structural gaps, ADR-0187).
            const auto turn = activation_gate.enter(supi);
            const auto context = contexts.get(supi);
            if (!contexts.remove(supi)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No UE SMS context for supi " + supi, "CONTEXT_NOT_FOUND");
            }
            if (udm && context) {
                // TS 23.502 4.13.3.2: Nudm_UECM_Deregistration for the impacted access types. The
                // context is gone either way, so a UDM failure is logged, not returned.
                for (const auto& access : smsf::access_types(*context)) {
                    udm->deregister_smsf(supi, access);
                }
            }
            deactivation_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-contexts/{supi}/sendsms",
        [&contexts,
         &send_sms_counter,
         &mo_sms_policy,
         &message_types,
         &message_limits,
         &mt_transactions,
         &n1n2_sender,
         &iwmsc_forwarder,
         &sms_charging,
         &li_poi](const sbi_core::http2::Request& req) {
            const auto supi = req.path_params.at("supi");
            const auto ue_context = contexts.get(supi);
            if (!ue_context.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No UE SMS context for supi " + supi, "CONTEXT_NOT_FOUND");
            }
            const auto content_type_it = req.headers.find("content-type");
            if (content_type_it == req.headers.end()) {
                // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0632): name the missing header.
                return sbi_core::http2::problem_response(
                    400,
                    "Invalid Service Request",
                    "Content-Type header is required",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_header("Content-Type", "missing")});
            }
            auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
            if (!parts.has_value() || parts->empty()) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "Malformed multipart/related body",
                                                         "MANDATORY_IE_INCORRECT");
            }
            sbi_gen::SmsRecordData jsonData;
            try {
                jsonData = json::parse((*parts)[0].body).get<sbi_gen::SmsRecordData>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Invalid Service Request", e.what(), sbi_core::http2::dto_error_cause(e));
            }
            const sbi_core::multipart::Part* payload_part = nullptr;
            for (const auto& part : *parts) {
                if (part.content_id.has_value() &&
                    *part.content_id == jsonData.smsPayload.contentId) {
                    payload_part = &part;
                    break;
                }
            }
            if (payload_part == nullptr) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "smsPayload binary part not found",
                                                         "UNSPECIFIED_MSG_FAILURE");
            }

            // ADR-0486: TS 24.011 CP/RP and TS 23.040 TPDU handling (sms_procedures.hpp).
            const std::vector<std::uint8_t> payload(payload_part->body.begin(),
                                                    payload_part->body.end());
            // ADR-0845, TS 23.502 4.13.3.3 steps 3-5: the subscription decides an MO SMS.
            auto policy = mo_sms_policy;
            policy.refuse_mo_rp_cause = contexts.authorization(supi).mo_refusal_rp_cause;
            auto outcome =
                smsf::process_uplink_sms(payload, policy, std::chrono::system_clock::now());
            if (!outcome) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "smsPayload is not an SM-CP message: " +
                                                             outcome.error(),
                                                         "UNSPECIFIED_MSG_FAILURE");
            }
            if (outcome->rp_error) {
                spdlog::warn("smsf: CP-DATA from {} acknowledged, {}", supi, *outcome->rp_error);
            }
            send_sms_counter->Add(1);

            const auto refuse = [&outcome](std::uint8_t cause) {
                outcome->forward = false;
                sms_core::RpMessage reply;
                reply.mti = sms_core::RpMti::ErrorNetworkToMs;
                reply.message_reference = outcome->rp->message_reference;
                reply.cause = cause;
                outcome->downlink.push_back(smsf::rp_reply_payload(outcome->cp, reply));
                outcome->rp_reply = std::move(reply);
            };
            // ADR-1113: the operator's message types, before anything is charged.
            if (outcome->forward && outcome->rp && outcome->rp->user_data && outcome->tpdu &&
                outcome->tpdu->type == sms_core::TpduType::Submit) {
                const auto types = message_types.load();
                const auto facts = smsf::facts_of(*outcome->rp->user_data, /*submit=*/true);
                const auto* const type = facts ? types->of(*facts) : nullptr;
                if (type != nullptr && type->refused) {
                    spdlog::info("smsf: an SMS from {} is refused, type {}", supi, type->name);
                    refuse(type->cause);
                } else if (type != nullptr && !message_limits.take(*type, supi)) {
                    spdlog::info("smsf: an SMS from {} is over the limit of {}", supi, type->name);
                    refuse(kCongestion);
                }
            }

            // ADR-0848, TS 32.274 5.4.2.2 / 5.4.2.4 step 2ch: the CHF is asked before the SMS is
            // accepted. A refused SMS is answered RP-ERROR and goes nowhere.
            smsf::ChargingTicket charging;
            if (sms_charging && outcome->forward && outcome->rp && outcome->tpdu &&
                outcome->tpdu->type == sms_core::TpduType::Submit) {
                auto sms = charged_sms(supi, *ue_context, true);
                if (jsonData.gpsi) {
                    sms.gpsi = json(*jsonData.gpsi).get<std::string>();
                }
                if (jsonData.pei) {
                    sms.pei = json(*jsonData.pei).get<std::string>();
                }
                if (jsonData.ueLocation) {
                    sms.user_location = json(*jsonData.ueLocation);
                }
                if (jsonData.ueTimeZone) {
                    sms.ue_time_zone = json(*jsonData.ueTimeZone).get<std::string>();
                }
                sms.service_centre = outcome->rp->destination_address;
                sms.other_party = outcome->tpdu->destination;
                sms.message_reference = outcome->tpdu->message_reference;
                sms.data_coding_scheme =
                    smsf::data_coding_scheme_of(*outcome->rp->user_data, /*submit=*/true);
                auto verdict = sms_charging->authorize(sms);
                if (verdict) {
                    charging = std::move(*verdict);
                } else {
                    refuse(verdict.error() == smsf::ChargingRefusal::NotCovered
                               ? sms_charging->policy().refused_rp_cause
                               : sms_charging->policy().chf_failure_rp_cause);
                }
            }

            // TS 33.128 6.2.5.3: SMSMessage on CP-DATA_RP-DATA [SMS-SUBMIT, SMS-COMMAND] from a
            // target UE. Identities: the request's own pei/gpsi, else the UE SMS context's.
            std::optional<json> location;
            if (jsonData.ueLocation) {
                location = json(*jsonData.ueLocation);
            }
            std::vector<li_poi::Match> li_matches;
            if (li_poi && outcome->rp && outcome->tpdu) {
                const auto ids = li_identities(
                    supi,
                    *ue_context,
                    jsonData.pei
                        ? std::optional<std::string>(json(*jsonData.pei).get<std::string>())
                        : std::nullopt,
                    jsonData.gpsi
                        ? std::optional<std::string>(json(*jsonData.gpsi).get<std::string>())
                        : std::nullopt);
                li_matches =
                    li_poi->report_mo_sms_message(ids, *outcome->rp, *outcome->tpdu, location);
            }

            // TS 23.502 4.13.3.6 steps 5c-6b: the UE's CP-ACK / delivery report for an MT SMS
            // (TI flag 1 -- a network-originated TI). The delivery report's CP-ACK is the last
            // message of the transfer (step 6c).
            bool mt_delivery_report = false;
            if (outcome->cp.ti_flag &&
                mt_transactions.on_uplink(
                    supi, outcome->cp, outcome->rp, location ? location->dump() : std::string{})) {
                mt_delivery_report = outcome->cp.type == sms_core::CpMessageType::Data;
            }

            // The SMSReport IRI for the RP reply (TS 33.128 6.2.5.3), once the AMF has taken it.
            auto report_reply = [&li_poi](std::vector<li_poi::Match> matches,
                                          sms_core::RpMessage reply,
                                          std::size_t reply_index) {
                return
                    [&li_poi, matches = std::move(matches), reply = std::move(reply), reply_index](
                        std::size_t index, bool accepted) {
                        // SMSReport: "the SMSF sends ... CP-DATA_RP-ERROR [SMS-SUBMIT-REPORT]"
                        // -- reported once the AMF has taken it, not before.
                        if (index == reply_index && accepted && li_poi) {
                            li_poi->report_sms_report(matches, reply);
                        }
                    };
            };

            // TS 23.502 4.13.3.3 steps 2c and 6a: CP-ACK, then the RP reply, to the UE via the AMF.
            if (!outcome->downlink.empty()) {
                smsf::N1n2Sender::Job job;
                job.supi = supi;
                job.payloads = std::move(outcome->downlink);
                job.last_is_final =
                    (outcome->rp_reply.has_value() && !outcome->forward) || mt_delivery_report;
                if (outcome->rp_reply && !outcome->forward && !li_matches.empty()) {
                    job.on_sent = report_reply(
                        std::move(li_matches), *outcome->rp_reply, job.payloads.size() - 1);
                }
                n1n2_sender.enqueue(std::move(job));
            }

            // ADR-0843, TS 23.540 5.2.2 steps 2-6: the SMS-SUBMIT goes to the SMS-IWMSC; its
            // delivery report (or the fallback RP-ERROR) follows the CP-ACK to the UE.
            if (outcome->forward && outcome->rp && outcome->rp_reply) {
                smsf::IwmscForwarder::Job fwd;
                fwd.supi = supi;
                fwd.payload = payload;
                fwd.message_reference = outcome->rp->message_reference;
                fwd.fallback = *outcome->rp_reply;
                fwd.done = [&n1n2_sender,
                            report_reply,
                            supi,
                            &sms_charging,
                            charging = std::move(charging),
                            cp = outcome->cp,
                            matches =
                                std::move(li_matches)](const sms_core::RpMessage& reply) mutable {
                    smsf::N1n2Sender::Job job;
                    job.supi = supi;
                    job.payloads.push_back(smsf::rp_reply_payload(cp, reply));
                    job.last_is_final = true;
                    if (!matches.empty()) {
                        job.on_sent = report_reply(std::move(matches), reply, 0);
                    }
                    n1n2_sender.enqueue(std::move(job));
                    if (sms_charging) {
                        sms_charging->report(charging, rp_failure(reply));
                    }
                };
                iwmsc_forwarder.submit(std::move(fwd));
            }

            // SMSF_ACCEPTED: the SMSF took the message for further processing -- never a
            // fabricated "delivered" status (the SC's report reaches the UE in the RP reply).
            sbi_gen::SmsRecordDeliveryData resp_body;
            resp_body.smsRecordId = jsonData.smsRecordId;
            resp_body.deliveryStatus.value = sbi_gen::SmsDeliveryStatus::SMS_DELIVERY_SMSF_ACCEPTED;
            return sbi_core::http2::Response::json(200, json(resp_body).dump());
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/ue-contexts/{supi}/send-mt-sms",
        [&contexts,
         &charging_facts,
         late_after,
         &activation_gate,
         &send_mt_sms_counter,
         &message_types,
         &message_limits,
         &mt_transactions,
         &n1n2_sender,
         &sms_charging,
         &li_poi](const sbi_core::http2::Request& req) {
            const auto supi = req.path_params.at("supi");
            // ADR-0845: the UDM's alert can bring this request before the activation is complete.
            activation_gate.wait_idle(supi, kActivationWait);
            const auto ue_context = contexts.get(supi);
            if (!ue_context.has_value()) {
                return problem_with_cause(
                    404, "Not Found", "No UE SMS context for supi " + supi, "CONTEXT_NOT_FOUND");
            }
            const auto content_type_it = req.headers.find("content-type");
            if (content_type_it == req.headers.end()) {
                // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0632): name the missing header.
                return sbi_core::http2::problem_response(
                    400,
                    "Invalid Service Request",
                    "Content-Type header is required",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_header("Content-Type", "missing")});
            }
            auto parts = sbi_core::multipart::parse(content_type_it->second, req.body);
            if (!parts.has_value() || parts->empty()) {
                return sbi_core::http2::problem_response(400,
                                                         "Invalid Service Request",
                                                         "Malformed multipart/related body",
                                                         "MANDATORY_IE_INCORRECT");
            }
            sbi_gen::SmsData_Nipsmgw_SMService jsonData;
            try {
                jsonData = json::parse((*parts)[0].body).get<sbi_gen::SmsData_Nipsmgw_SMService>();
            } catch (const json::exception& e) {
                return sbi_core::http2::problem_response(
                    400, "Invalid Service Request", e.what(), sbi_core::http2::dto_error_cause(e));
            }
            const sbi_core::multipart::Part* payload_part = nullptr;
            for (const auto& part : *parts) {
                if (part.content_id.has_value() &&
                    *part.content_id == jsonData.smsPayload.contentId) {
                    payload_part = &part;
                    break;
                }
            }
            if (payload_part == nullptr) {
                return problem_with_cause(400,
                                          "Invalid Service Request",
                                          "smsPayload binary part not found",
                                          "SMS_PAYLOAD_MISSING");
            }
            const std::vector<std::uint8_t> payload(payload_part->body.begin(),
                                                    payload_part->body.end());
            auto request = smsf::parse_mt_forward_payload(payload);
            if (!request) {
                return problem_with_cause(
                    400, "Invalid Service Request", request.error(), "SMS_PAYLOAD_ERROR");
            }
            send_mt_sms_counter->Add(1);
            // ADR-0845, TS 23.502 4.13.3.6: the SMS management subscription data check.
            if (!contexts.authorization(supi).mt_allowed) {
                return problem_with_cause(403,
                                          "Forbidden",
                                          "the subscription of " + supi + " allows no MT SMS",
                                          "SERVICE_NOT_ALLOWED");
            }

            // ADR-1113: the operator's message types, before anything is charged.
            smsf::MtOptions delivery;
            if (request->tpdu.type == sms_core::TpduType::Deliver) {
                const auto types = message_types.load();
                const auto facts = smsf::facts_of(*request->rp.user_data, /*submit=*/false);
                const auto* const type = facts ? types->of(*facts) : nullptr;
                if (type != nullptr && type->refused) {
                    return problem_with_cause(403,
                                              "Forbidden",
                                              "SMS of the type " + type->name + " are refused",
                                              "SERVICE_NOT_ALLOWED");
                }
                if (type != nullptr && !message_limits.take(*type, supi)) {
                    return problem_with_cause(503,
                                              "Service Unavailable",
                                              "too many SMS of the type " + type->name,
                                              "NF_CONGESTION");
                }
                if (type != nullptr) {
                    delivery = type->delivery();
                }
            }

            // ADR-0848, TS 32.274 5.4.2.3 / 5.4.2.4a: the CHF is asked for an SMS-DELIVER; the
            // SMS-STATUS-REPORT of an SMS already charged is free.
            smsf::ChargingTicket charging;
            if (sms_charging && request->tpdu.type == sms_core::TpduType::Deliver) {
                auto sms = charged_sms(supi, *ue_context, false);
                sms.service_centre = request->rp.originator_address;
                sms.other_party = request->tpdu.originating;
                sms.data_coding_scheme =
                    smsf::data_coding_scheme_of(*request->rp.user_data, /*submit=*/false);
                auto verdict = sms_charging->authorize(sms);
                if (!verdict) {
                    return verdict.error() == smsf::ChargingRefusal::NotCovered
                               ? problem_with_cause(403,
                                                    "Forbidden",
                                                    "the CHF refused the MT SMS for " + supi,
                                                    "SERVICE_NOT_ALLOWED")
                               : problem_with_cause(500,
                                                    "Internal Server Error",
                                                    "no charging verdict for " + supi,
                                                    "SYSTEM_FAILURE");
                }
                charging = std::move(*verdict);
            }
            const auto report_charging = [&](std::optional<std::uint8_t> failure) {
                if (sms_charging) {
                    sms_charging->report(charging, failure);
                }
            };

            const auto ids = li_identities(supi, *ue_context, std::nullopt, std::nullopt);
            // TS 33.128 6.2.5.3: an SMSMessage whenever delivery to a target UE was attempted,
            // with linkTransferStatus per NOTE 5.
            const auto report_failed_attempt = [&] {
                if (li_poi) {
                    li_poi->report_mt_sms_message(ids, request->rp, request->tpdu, false);
                }
            };
            // TS 29.540 table 6.1.7.3-1 has no application error for an undeliverable MT SMS
            // (TS 23.540 clause 5.1.5 step 7 only says "with error cause"), so these failures are
            // a 504 ProblemDetails WITHOUT a cause -- disclosed, never an invented cause value.
            const auto not_delivered = [&](const std::string& why) {
                spdlog::warn("smsf: MT SMS for {} not delivered: {}", supi, why);
                contexts.set_mt_missed(supi, true);
                report_charging(kDestinationOutOfOrder);
                report_failed_attempt();
                return sbi_core::http2::problem_response(504,
                                                         "MT SMS not delivered",
                                                         "MT SMS for " + supi +
                                                             " not delivered: " + why,
                                                         std::nullopt);
            };

            // Step 4: Namf_MT_EnableUEReachability.
            const auto reachability = n1n2_sender.enable_ue_reachability(supi);
            if (!reachability) {
                return not_delivered("Namf_MT_EnableUEReachability failed: " +
                                     reachability.error());
            }
            if (*reachability != sbi_gen::UeReachability::REACHABLE) {
                return not_delivered("the AMF reports the UE " + *reachability);
            }

            // Steps 5a-6b: CP-DATA to the UE; wait for its delivery report (TR1N).
            const auto send_cp_data = [&](std::uint8_t ti) {
                smsf::N1n2Sender::Job job;
                job.supi = supi;
                job.payloads.push_back(smsf::make_mt_cp_data(*request, ti));
                job.on_sent = [&mt_transactions, supi, ti](std::size_t, bool accepted) {
                    mt_transactions.downlink_result(supi, ti, accepted);
                };
                n1n2_sender.enqueue(std::move(job));
            };
            auto outcome = mt_transactions.run(supi, send_cp_data, delivery);
            if (!outcome) {
                switch (outcome.error()) {
                    case smsf::MtFailure::Congestion:
                        report_charging(kCongestion);
                        return problem_with_cause(503,
                                                  "Service Unavailable",
                                                  "MT SMS transactions in flight at the limit",
                                                  "NF_CONGESTION");
                    case smsf::MtFailure::NotDelivered:
                        return not_delivered("the AMF did not accept the downlink CP-DATA");
                    case smsf::MtFailure::CpError:
                        return not_delivered("the UE answered CP-ERROR");
                    case smsf::MtFailure::Timeout:
                        return not_delivered("TR1N expired without a delivery report");
                }
                return not_delivered("unrecognised MT failure");
            }

            const auto failure = rp_failure(outcome->rp);
            if (charging_facts != nullptr && charging.sms && !failure) {
                if (const auto sent = sms_core::service_centre_time(*request->rp.user_data)) {
                    charging_facts->tell(
                        supi, "late", std::chrono::system_clock::now() - *sent > late_after);
                    if (!charging_facts->taken(std::chrono::milliseconds(1000))) {
                        spdlog::warn("smsf: the SMS for {} is charged before the CHF knows whether "
                                     "it was late",
                                     supi);
                    }
                }
            }
            report_charging(failure);

            // Step 7: the delivery report (RP-ACK or RP-ERROR from the UE) in the 200 response.
            if (li_poi) {
                const auto matches =
                    li_poi->report_mt_sms_message(ids, request->rp, request->tpdu, true);
                std::optional<json> location;
                if (!outcome->ue_location_json.empty()) {
                    location = json::parse(outcome->ue_location_json, nullptr, false);
                }
                li_poi->report_sms_report(matches, outcome->rp, location);
            }
            sbi_gen::SmsDeliveryData_Nipsmgw_SMService resp_json;
            resp_json.smsPayload.contentId = "smsPayload";
            sbi_core::multipart::Part json_part;
            json_part.content_type = "application/json";
            json_part.body = json(resp_json).dump();
            sbi_core::multipart::Part bin_part;
            bin_part.content_type = "application/vnd.3gpp.sms";
            bin_part.content_id = "smsPayload";
            const auto report = smsf::make_delivery_report_payload(*request, outcome->rpdu);
            bin_part.body.assign(report.begin(), report.end());
            const auto encoded = sbi_core::multipart::encode({json_part, bin_part});

            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", encoded.content_type_header);
            resp.body = encoded.body;
            return resp;
        });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle, smsf_instance_id, nrf_base, profile_ipv4, port);

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("smsf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("smsf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
