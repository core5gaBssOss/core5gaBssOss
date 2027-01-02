// nfs/smsc: the SMSC -- SMS-IWMSC, SMS-SC and SMS-GMSC in one process, over SBI only (ADR-0844).
//
// Stage 2: TS 23.540 V19.2.0 5.2.2 / 5.2.3 (MO: the SMS-IWMSC takes Niwmsc_SMService_MoForwardSm
// and the SC answers), 5.1.2 / 5.1.5 (MT: the SMS-GMSC asks the UDM where the recipient is and
// forwards to its SMSF), 5.1.8 (alert); TS 23.040 (the SC's store and forward, TPDUs).
// Stage 3: specs/5G_APIs-REL-19/TS29579_Niwmsc_SMService.yaml (v1.2.0, produced here),
// TS29503_Nudm_UECM.yaml SendRoutingInfoSm, TS29503_Nudm_SDM.yaml id-translation-result,
// TS29503_Nudm_EE.yaml ee-subscriptions, TS29540_Nsmsf_SMService.yaml send-mt-sms (consumed),
// 5G_APIs commit bca84b60a37773133bcae97e5c6c0d10a93b47b6.
//
//   POST {apiRoot}/niwmsc-smservice/v1/mo-sm-infos/{supi}/sendsms   MoForwardSm (SendSMS)
//   POST {callback}/smsc-callbacks/v1/ue-sms-events/{gpsi}         Nudm_EE notification
//
// MO: the UE's CP-DATA(RP-DATA [SMS-SUBMIT]) is decoded (sc.hpp), the originator's MSISDN is read
// from the UDM (TP-OA), the SMS-DELIVER is queued in PostgreSQL (store.hpp) and only then the SC's
// RP-ACK [SMS-SUBMIT-REPORT] goes back in the 200. MT: worker threads deliver the queue
// (gmsc.hpp). The process registers at the NRF as one NF instance, NFType SMS_IWMSC with the
// niwmsc-smservice service: its SMS-GMSC role consumes services only and needs no registration of
// its own. Disclosed items are listed in sc.hpp, gmsc.hpp and ADR-0844.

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
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <charconv>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

#include "TS26510_CommonData_grp.hpp"   // IdTranslationResult, MonitoringReport (TS 29.503)
#include "TS29579_Niwmsc_SMService.hpp" // SmsData / SmsDeliveryData (TS 29.579)
#include "gmsc.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/pg_pool.hpp"
#include "sc.hpp"
#include "store.hpp"
#include "text.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/smsc/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/smsc/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "SMS_IWMSC";
constexpr const char* kService = "niwmsc-smservice";
constexpr const char* kApiRoot = "/niwmsc-smservice/v1";
constexpr const char* kApiFullVersion = "1.2.0"; // TS29579_Niwmsc_SMService.yaml info.version
// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kPayloadId = "report";

http2::TlsConfig smsc_tls() {
    http2::TlsConfig tls;
    tls.cert_path = CERTS_DIR "/smsc/cert.pem";
    tls.key_path = CERTS_DIR "/smsc/key.pem";
    tls.ca_path = CERTS_DIR "/ca/ca.crt";
    return tls;
}

void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port) {
    http2::Client http_client(smsc_tls());
    for (int attempt = 0; attempt < 300; ++attempt) {
        http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = nrf_base + "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000000";
        if (http_client.send(probe).has_value()) {
            break;
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            return;
        }
    }
    // ADR-0499 phase 3: every client of this NF (the UDM and SMSF calls) sends each API's token.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);
    constexpr int kHeartbeatSeconds = 30;
    // TS 23.540 5.2.2 step 0: the SMS-IWMSC registers its Niwmsc_SMService. ipEndPoints carries
    // the port so an SMSF can reach it from the discovery answer alone.
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        {"nfServices",
         json::array(
             {json{{"serviceInstanceId", kService},
                   {"serviceName", kService},
                   {"versions",
                    json::array(
                        {json{{"apiVersionInUri", "v1"}, {"apiFullVersion", kApiFullVersion}}})},
                   {"scheme", "https"},
                   {"nfServiceStatus", "REGISTERED"},
                   {"ipEndPoints",
                    json::array({json{{"ipv4Address", profile_ipv4}, {"port", port}}})}},
              // ADR-1011, our own: texts of the operator
              sbi_core::nrf::service_entry("smsc-admin", "v1", "1.0.0", profile_ipv4, port)})},
    };
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "smsc",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!stop.stop_requested()) {
        if (sbi_core::nrf::register_instance(http_client, reg)) {
            spdlog::info("smsc: registered with NRF as {}", kNfType);
            break;
        }
        spdlog::warn("smsc: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(
        http_client, reg, std::chrono::seconds(kHeartbeatSeconds / 2), stop);
}

http2::Response refusal(const smsc::MoRefusal& r) {
    static const auto title = [](int status) {
        switch (status) {
            case 400:
                return "Bad Request";
            case 403:
                return "Forbidden";
            case 504:
                return "Gateway Timeout";
            default:
                return "Internal Server Error";
        }
    };
    return http2::problem_response(r.status, title(r.status), r.detail, r.cause);
}

// The originator's MSISDN for TP-OA: Nudm_SDM GetSupiOrGpsi (id-translation-result).
tl::expected<std::string, smsc::MoRefusal>
originator_gpsi(http2::Client& client, const std::string& udm_base, const std::string& supi) {
    http2::ClientRequest req;
    req.method = "GET";
    req.url =
        udm_base + "/nudm-sdm/v2/" + supi + "/id-translation-result?requested-gpsi-type=MSISDN";
    const auto resp = client.send(req);
    if (!resp) {
        return tl::unexpected(
            smsc::MoRefusal{500, "SYSTEM_FAILURE", "the UDM did not answer: " + resp.error()});
    }
    if (resp->status == 404) {
        return tl::unexpected(
            smsc::MoRefusal{403, "USER_NOT_SERVICE_CENTER", "the UDM knows no subscriber " + supi});
    }
    if (resp->status != 200) {
        return tl::unexpected(
            smsc::MoRefusal{500,
                            "SYSTEM_FAILURE",
                            "id-translation-result answered " + std::to_string(resp->status)});
    }
    std::optional<std::string> gpsi;
    try {
        gpsi = json::parse(resp->body).get<sbi_gen::IdTranslationResult>().gpsi;
    } catch (const json::exception& e) {
        return tl::unexpected(smsc::MoRefusal{500, "SYSTEM_FAILURE", e.what()});
    }
    if (!gpsi || !smsc::msisdn_digits(*gpsi)) {
        // No MSISDN, no TP-OA: the subscriber cannot use this SC (TS 29.579 table 6.1.7.3-1).
        return tl::unexpected(smsc::MoRefusal{
            403, "USER_NOT_SERVICE_CENTER", "subscriber " + supi + " has no MSISDN"});
    }
    return *gpsi;
}

} // namespace

int main() {
    sbi_core::init_logging("smsc");
    sbi_core::init_tracing("smsc");

    const auto config = nf_config::load("smsc", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "SMSC_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "smsc",
        nf_config::require<std::string>(config, "advertised_ipv4", "SMSC_ADVERTISED_IPV4"),
        nrf_base);
    const auto database_url =
        nf_config::require<std::string>(config, "database_url", "SMSC_DATABASE_URL");
    const auto pool_size = nf_config::require<std::size_t>(config, "db_pool_size");
    const auto udm_base =
        nf_config::require<std::string>(config, "udm_base_url", "SMSC_UDM_BASE_URL");
    const auto& delivery = config.at("delivery");
    const auto& validity = config.at("validity");
    smsc::GmscConfig gmsc_config{
        .nrf_base_url = nrf_base,
        .udm_base_url = udm_base,
        .smsf_base_url =
            nf_config::require<std::string>(config, "smsf_base_url", "SMSC_SMSF_BASE_URL"),
        .sc_address = nf_config::require<std::string>(config, "sc_address"),
        // Not advertised_ipv4: the UDM verifies this name against the SMSC's certificate.
        .callback_base_url =
            nf_config::require<std::string>(config, "self_base_url", "SMSC_SELF_BASE_URL"),
        .workers = nf_config::require<std::size_t>(delivery, "workers"),
        .poll_interval = std::chrono::milliseconds(
            nf_config::require<std::uint32_t>(delivery, "poll_interval_ms")),
        .lease = std::chrono::seconds(nf_config::require<std::uint32_t>(delivery, "lease_seconds")),
        .retry = std::chrono::seconds(nf_config::require<std::uint32_t>(delivery, "retry_seconds")),
        .transient_retry = std::chrono::seconds(
            nf_config::require<std::uint32_t>(delivery, "transient_retry_seconds")),
        .retention =
            std::chrono::seconds(nf_config::require<std::uint32_t>(delivery, "retention_seconds"))};
    if (!smsc::msisdn_digits("msisdn-" + gmsc_config.sc_address)) {
        nf_config::fatal("smsc: sc_address must be E.164 digits");
    }
    const smsc::ValidityPolicy validity_policy{
        .default_validity =
            std::chrono::seconds(nf_config::require<std::uint32_t>(validity, "default_seconds")),
        .max_validity =
            std::chrono::seconds(nf_config::require<std::uint32_t>(validity, "max_seconds"))};

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("smsc");
    auto mo_accepted = meter->CreateUInt64Counter("smsc_mo_accepted_total",
                                                  "MO SMS taken by the SC (queued, RP-ACK sent)");
    auto mo_refused = meter->CreateUInt64Counter("smsc_mo_refused_total",
                                                 "MoForwardSm answered with ProblemDetails");
    auto alerts = meter->CreateUInt64Counter("smsc_alerts_total",
                                             "UDM notifications that the recipient can take SMS");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("smsc: starting, nfInstanceId={}", instance_id);

    // ADR-0844: the store-and-forward queue, the SMSC's own PostgreSQL.
    nf_config::PgPool pool(database_url, pool_size);
    smsc::SmsStore store(pool);
    store.ensure_schema(); // fail fast: an SC that cannot store must not take messages
    smsc::Gmsc gmsc(store, gmsc_config, smsc_tls());
    http2::Client udm_client(smsc_tls());

    boost::asio::io_context ioc;
    http2::Server server(ioc, sbi_bind_address, port, smsc_tls());
    server.set_authorizer(std::make_shared<const http2::Authorizer>(
        http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "SMSC_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }

    // ADR-1011: texts of the operator to a customer, and what the customer answers to the number
    // they come from.
    const auto operator_messages =
        nf_config::optional<json>(config, "operator_messages").value_or(json::object());
    const bool texts = operator_messages.value("enabled", false);
    const auto own_number = operator_messages.value("number", "");
    const auto answers_url = operator_messages.value("answers_url", "");
    if (texts &&
        (!smsc::msisdn_digits("msisdn-" + own_number) || !answers_url.starts_with("https://"))) {
        nf_config::fatal("smsc: operator_messages needs a number and an answers_url");
    }
    // ADR-1107: numbers of applications. An SMS to one goes to its URL, and texts can come from it.
    std::map<std::string, std::string> application_numbers;
    for (const auto& one : nf_config::require<json>(config, "application_numbers")) {
        const auto number = one.at("number").get<std::string>();
        const auto url = one.at("url").get<std::string>();
        if (!smsc::msisdn_digits("msisdn-" + number) || !url.starts_with("https://") ||
            number == own_number || !application_numbers.emplace(number, url).second) {
            nf_config::fatal("smsc: application_numbers: each needs a number of its own, other "
                             "than that of operator_messages, and an https url");
        }
    }
    http2::Client applications_client(smsc_tls());
    applications_client.set_timeouts(std::chrono::seconds(3), std::chrono::seconds(10));
    // False: the application could not take it now. The address has no token: the receiver knows
    // this SMS centre by its certificate.
    const auto pass_to_application = [&](const std::string& url, const json& body) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = url;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = applications_client.send(req);
        if (!resp.has_value() || resp->status != 204) {
            spdlog::warn("smsc: an SMS to the application at {} is not taken: {}",
                         url,
                         resp.has_value() ? std::to_string(resp->status) : resp.error());
            return false;
        }
        return true;
    };
    http2::Client answers_client(smsc_tls());
    answers_client.set_timeouts(std::chrono::seconds(3), std::chrono::seconds(3));
    sbi_core::OAuth2Client answers_oauth(
        answers_client, nrf_base + "/oauth2/token", instance_id, "chf-admin", "CHF");
    // False: the CHF could not take it now.
    const auto pass_on = [&](const std::string& supi, const std::string& text) {
        const auto token = answers_oauth.get_bearer_token();
        http2::ClientRequest req;
        req.method = "POST";
        req.url = answers_url;
        req.headers.emplace("content-type", "application/json");
        if (token.has_value()) {
            req.headers.emplace("authorization", "Bearer " + *token);
        }
        req.body = json{{"supi", supi}, {"text", text}}.dump();
        const auto resp = answers_client.send(req);
        spdlog::info("smsc: the answer of {} is passed on: {}",
                     supi,
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
        return resp.has_value() &&
               (resp->status == 204 || resp->status == 400 || resp->status == 404);
    };
    server.add_route("POST", "/smsc-admin/v1/messages", [&](const http2::Request& req) {
        const auto body = json::parse(req.body, nullptr, false);
        const auto wrong = [](const std::string& why) {
            return http2::problem_response(400, "Bad Request", why, std::nullopt);
        };
        const auto has = [&body](const char* name) {
            return body.is_object() && body.contains(name) && body.at(name).is_string();
        };
        // ADR-1107: "from" is the number of an application; without it, it is the operator's.
        const auto from = has("from") ? body.at("from").get<std::string>() : own_number;
        if (has("from") ? !application_numbers.contains(from) : !texts) {
            return http2::problem_response(403,
                                           "Forbidden",
                                           has("from") ? "no application has this number"
                                                       : "operator_messages is not enabled",
                                           std::nullopt);
        }
        if (has("supi") == has("gpsi") || !has("text")) {
            return wrong(R"(body must be {"supi" or "gpsi", "text"})");
        }
        const auto text = smsc::encode_text(body.at("text").get<std::string>());
        if (!text.has_value()) {
            return wrong("the text must have 1 to 160 characters of the GSM 7 bit alphabet");
        }
        const auto gpsi =
            has("gpsi") ? tl::expected<std::string, smsc::MoRefusal>(body.at("gpsi"))
                        : originator_gpsi(udm_client, udm_base, body.at("supi").get<std::string>());
        if (!gpsi) {
            return refusal(gpsi.error());
        }
        if (!smsc::msisdn_digits(*gpsi)) {
            return wrong("gpsi must be a number, msisdn-<digits>");
        }
        smsc::ParsedMo message;
        message.submit.destination_digits = *smsc::msisdn_digits(*gpsi);
        message.submit.user_data_length = text->septets;
        message.submit.user_data = text->user_data;
        std::int64_t id = 0;
        try {
            id = store.enqueue(smsc::queued_message(
                message, "", "msisdn-" + from, std::chrono::system_clock::now(), validity_policy));
            spdlog::info("smsc: a text of the operator to {} is queued as {}", *gpsi, id);
        } catch (const std::exception& e) {
            return http2::problem_response(500, "Internal Server Error", e.what(), std::nullopt);
        }
        gmsc.nudge();
        return http2::Response::json(202, json{{"id", std::to_string(id)}}.dump());
    });
    // ADR-1107: whether the phone has it. "pending", "delivered", "failed" or "expired".
    server.add_route("GET", "/smsc-admin/v1/messages/{id}", [&](const http2::Request& req) {
        const auto& text = req.path_params.at("id");
        std::int64_t id = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
        try {
            const auto state = error == std::errc{} && end == text.data() + text.size()
                                   ? store.state_of(id)
                                   : std::string{};
            return state.empty()
                       ? http2::problem_response(404, "Not Found", "no such message", std::nullopt)
                       : http2::Response::json(200, json{{"id", text}, {"state", state}}.dump());
        } catch (const std::exception& e) {
            return http2::problem_response(500, "Internal Server Error", e.what(), std::nullopt);
        }
    });

    // TS 29.579 5.2.2.2.2 SendSMS (stage 2 Niwmsc_SMService_MoForwardSm).
    server.add_route(
        "POST",
        std::string(kApiRoot) + "/mo-sm-infos/{supi}/sendsms",
        [&](const http2::Request& req) {
            const auto supi = req.path_params.at("supi");
            const auto refuse = [&](const smsc::MoRefusal& r) {
                mo_refused->Add(1);
                spdlog::info(
                    "smsc: MO SMS from {} refused {} {}: {}", supi, r.status, r.cause, r.detail);
                return refusal(r);
            };
            const auto ct = req.headers.find("content-type");
            if (ct == req.headers.end()) {
                return refuse({400, "SMS_PAYLOAD_MISSING", "no content-type"});
            }
            const auto parts = sbi_core::multipart::parse(ct->second, req.body);
            if (!parts || parts->empty()) {
                return refuse({400, "SMS_PAYLOAD_MISSING", "the body is not multipart/related"});
            }
            std::string content_id;
            try {
                content_id = json::parse((*parts)[0].body)
                                 .get<sbi_gen::SmsData_Niwmsc_SMService>()
                                 .smsPayload.contentId;
            } catch (const json::exception& e) {
                return refuse({400, "SMS_PAYLOAD_MISSING", std::string("SmsData: ") + e.what()});
            }
            const sbi_core::multipart::Part* binary = nullptr;
            for (const auto& p : *parts) {
                if (p.content_id && *p.content_id == content_id) {
                    binary = &p;
                }
            }
            if (binary == nullptr) {
                return refuse(
                    {400, "SMS_PAYLOAD_MISSING", "no part with Content-ID " + content_id});
            }
            const smsc::Bytes payload(binary->body.begin(), binary->body.end());
            const auto mo = smsc::parse_mo(payload);
            if (!mo) {
                return refuse(mo.error());
            }
            const auto gpsi = originator_gpsi(udm_client, udm_base, supi);
            if (!gpsi) {
                return refuse(gpsi.error());
            }
            const auto now = std::chrono::system_clock::now();
            const auto application = application_numbers.find(mo->submit.destination_digits);
            if (application != application_numbers.end()) {
                if (!pass_to_application(application->second,
                                         {{"from", *gpsi},
                                          {"number", application->first},
                                          {"text", smsc::read_text(mo->submit).value_or("")}})) {
                    return refuse({500, "SYSTEM_FAILURE", "the application did not take it"});
                }
            } else if (texts && mo->submit.destination_digits == own_number) {
                // The phone tries again, or its user does.
                if (!pass_on(supi, smsc::read_text(mo->submit).value_or(""))) {
                    return refuse({500, "SYSTEM_FAILURE", "the answer could not be passed on"});
                }
            } else {
                const auto queued = smsc::queued_message(*mo, supi, *gpsi, now, validity_policy);
                std::int64_t id = 0;
                try {
                    id = store.enqueue(queued);
                } catch (const std::exception& e) {
                    return refuse({500, "SYSTEM_FAILURE", std::string("queue: ") + e.what()});
                }
                gmsc.nudge();
                spdlog::info(
                    "smsc: MO SMS {} from {} to {} queued", id, *gpsi, queued.recipient_gpsi);
            }
            mo_accepted->Add(1);

            const auto report = smsc::submit_report(*mo, now);
            sbi_gen::SmsDeliveryData_Niwmsc_SMService data;
            data.smsPayload.contentId = kPayloadId;
            sbi_core::multipart::Part json_part;
            json_part.content_type = "application/json";
            json_part.body = json(data).dump();
            sbi_core::multipart::Part bin_part;
            bin_part.content_type = "application/vnd.3gpp.sms";
            bin_part.content_id = kPayloadId;
            bin_part.body.assign(report.begin(), report.end());
            const auto encoded = sbi_core::multipart::encode({json_part, bin_part});
            http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", encoded.content_type_header);
            resp.body = encoded.body;
            return resp;
        });

    // TS 23.540 5.1.8 steps 3-4: the UDM's Nudm_EE notification (an array of MonitoringReport,
    // answered 204). A callback: no OAuth2 token (TS 29.500 6.7.3).
    server.add_route(
        "POST",
        smsc::kAlertPath,
        [&](const http2::Request& req) {
            const auto gpsi = req.path_params.at("gpsi");
            std::vector<sbi_gen::MonitoringReport_Nudm_EE> reports;
            try {
                reports =
                    json::parse(req.body).get<std::vector<sbi_gen::MonitoringReport_Nudm_EE>>();
            } catch (const json::exception& e) {
                return http2::problem_response(400,
                                               "Bad Request",
                                               std::string("MonitoringReport: ") + e.what(),
                                               "INVALID_MSG_FORMAT");
            }
            for (const auto& r : reports) {
                const auto& type = r.eventType.value;
                if (type == smsc::kEventReachability || type == smsc::kEventMemory) {
                    alerts->Add(1);
                    try {
                        gmsc.on_alert(gpsi, type);
                    } catch (const std::exception& e) {
                        spdlog::warn("smsc: alert for {} not recorded: {}", gpsi, e.what());
                    }
                }
            }
            http2::Response resp;
            resp.status = 204;
            return resp;
        },
        http2::RouteAuth::None);

    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4, port);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("smsc: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("smsc: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
