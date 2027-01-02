// nfs/dcsf: the Data Channel Signalling Function: it decides which IMS data channels a call may
// have, by what the HSS keeps for the user (N72, ADR-0925).
//
// Stage 2: TS 23.228 V19.8.0 AC.2.2.1, AC.3 and AC.7.1. Stage 3, as a consumer only: TS 29.175
// V19.7.0 5.2 and 5.3, TS29175_Nimsas_SessionEventControl.yaml and TS29175_Nimsas_MediaControl.yaml
// (DC1, with the IMS AS); TS 29.562 V19.6.0 5.3.2.2.8, repository data, TS29562_Nhss_imsSDM.yaml
// (N72, with the HSS); specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6. It registers
// with the NRF as NFType DCSF with DcsfInfo and where it takes DC_SESSION_EVENT_NOTIFICATION
// (TS29510_Nnrf_NFManagement.yaml).
//
// An offer is taken when the user has data, and each media description that they do not cover is
// rejected before the answer (REJECT_MEDIA). A user without data gets 404 USER_NOT_FOUND
// (TS 29.175 table 6.1.7.3-1). When the HSS or the IMS AS cannot be reached the answer is an error.
// In each such case the IMS AS lets the call go on without data channels.
//
// DISCLOSED, not hidden: no media function and no MDC1, so no data channel ends in the network and
// a phone loads no application from here; no data channel application repository; no Ndcsf service
// (DC3 and DC4 are not specified by 3GPP). It keeps nothing, and asks the HSS for each offer.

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
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "TS29175_Nimsas_ImsSessionManagement_grp.hpp" // TS29175_Nimsas_SessionEventControl.yaml
#include "applications.hpp"
#include "external.hpp"
#include "nf_config/nf_config.hpp"
#include "rights.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/dcsf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/dcsf/CMakeLists.txt)"
#endif

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kEventsPath = "/imsas-callback/v1/session-events";

http2::TlsConfig dcsf_tls() {
    return http2::TlsConfig{
        .cert_path = CERTS_DIR "/dcsf/cert.pem",
        .key_path = CERTS_DIR "/dcsf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

// Runs on its own std::jthread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    http2::Client client(dcsf_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "dcsf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("dcsf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("dcsf: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

http2::Response failure(const std::string& detail) {
    return http2::problem_response(500, "Internal Server Error", detail, "SYSTEM_FAILURE");
}

class Peers {
public:
    Peers(std::string hss_base,
          std::string nrf_base,
          std::string service_indication,
          std::chrono::milliseconds answer_time)
        : client_(dcsf_tls()), hss_base_(std::move(hss_base)), nrf_base_(std::move(nrf_base)),
          service_indication_(std::move(service_indication)), answer_time_(answer_time) {}

    // N72, TS 29.562 5.3.2.2.8.1. The status, and the serviceData of a 200.
    std::pair<long, std::string> service_data(const std::string& impu) {
        const auto resp = send(
            "GET",
            hss_base_ + "/nhss-ims-sdm/v1/" + sbi_core::uri::encode_path_segment("impu-" + impu) +
                "/repository-data/" + sbi_core::uri::encode_path_segment(service_indication_),
            {});
        if (!resp) {
            return {0, {}};
        }
        const auto body = resp->status == 200 ? json::parse(resp->body, nullptr, false) : json();
        return {resp->status, body.is_object() ? body.value("serviceData", "") : ""};
    }

    // DC1, TS 29.175 5.3.2.2: rejects these media descriptions of the offer.
    bool reject(const std::string& ims_as,
                const std::string& session,
                const std::set<std::string>& media) {
        json instructions;
        for (const auto& id : media) {
            instructions[id] = {
                {"mediaId", id}, {"mediaResourceType", "DC"}, {"mediaInstruction", "REJECT_MEDIA"}};
        }
        return instruct(ims_as, session, instructions);
    }

    bool instruct(const std::string& ims_as, const std::string& session, const json& instructions) {
        const auto root = media_control_of(ims_as);
        if (!root) {
            spdlog::warn("dcsf: the NRF names no Nimsas_MediaControl of IMS AS '{}'", ims_as);
            return false;
        }
        const auto resp =
            send("POST",
                 *root + "/nimsas-mc/v1/call-sessions/" +
                     sbi_core::uri::encode_path_segment(session) + "/media-instruction",
                 {{"sessionId", session}, {"mediaInstructionSet", instructions}});
        return resp && (resp->status == 200 || resp->status == 204);
    }

private:
    std::optional<http2::ClientResponse>
    send(const std::string& method, const std::string& url, const json& body) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.timeout = answer_time_;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        auto resp = client_.send(req);
        const auto to = url.substr(0, url.find('/', std::string("https://").size()));
        if (!resp.has_value()) {
            spdlog::warn("dcsf: {} {}: {}", method, to, resp.error());
            return std::nullopt;
        }
        if (resp->status >= 300 && resp->status != 404) {
            spdlog::warn("dcsf: {} {}: HTTP {}", method, to, resp->status);
        }
        return std::move(*resp);
    }

    std::optional<std::string> media_control_of(const std::string& ims_as) {
        if (ims_as.empty()) {
            return std::nullopt;
        }
        const auto resp = send("GET",
                               nrf_base_ +
                                   "/nnrf-disc/v1/nf-instances?target-nf-type=IMS_AS"
                                   "&requester-nf-type=DCSF&service-names=nimsas-mc"
                                   "&target-nf-instance-id=" +
                                   ims_as,
                               {});
        const auto found =
            resp && resp->status == 200 ? json::parse(resp->body, nullptr, false) : json();
        if (!found.is_object()) {
            return std::nullopt;
        }
        for (const auto& profile : found.value("nfInstances", json::array())) {
            if (profile.value("nfInstanceId", "") != ims_as) {
                continue;
            }
            for (const char* list : {"nfServiceList", "nfServices"}) {
                for (const auto& service : profile.value(list, json::array())) {
                    if (service.value("serviceName", "") == "nimsas-mc") {
                        return sbi_core::nrf::service_api_root(profile, service);
                    }
                }
            }
        }
        return std::nullopt;
    }

    http2::Client client_;
    std::string hss_base_;
    std::string nrf_base_;
    std::string service_indication_;
    std::chrono::milliseconds answer_time_;
};

} // namespace

int main() {
    sbi_core::init_logging("dcsf");
    sbi_core::init_tracing("dcsf");

    const auto config = nf_config::load("dcsf", CONFIG_DIR);
    const auto port = nf_config::require<std::uint16_t>(config, "port", "DCSF_PORT");
    const auto bind =
        nf_config::require<std::string>(config, "sbi_bind_address", "DCSF_SBI_BIND_ADDRESS");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "DCSF_SELF_BASE_URL");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "DCSF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "dcsf",
        nf_config::require<std::string>(config, "advertised_ipv4", "DCSF_ADVERTISED_IPV4"),
        nrf_base);
    const auto domains = nf_config::require<std::vector<std::string>>(config, "ims_domain_names");
    Peers peers(
        nf_config::require<std::string>(config, "hss_base_url", "DCSF_HSS_BASE_URL"),
        nrf_base,
        nf_config::require<std::string>(config, "service_indication"),
        std::chrono::milliseconds(nf_config::require<std::uint32_t>(config, "answer_time_ms")));

    // ADR-1105, MDC1: where phones find their applications.
    const auto repository = nf_config::require<std::string>(config, "application_repository_url");
    const auto list_ip = nf_config::require<std::string>(config, "application_list_address");
    const auto list_address = list_ip == "auto" ? profile_ipv4 : list_ip;
    http2::Client repository_client(dcsf_tls());
    repository_client.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(10));
    std::optional<dcsf::Applications> applications;
    try {
        applications.emplace(
            dcsf::Applications::Config{
                .address = list_address,
                .port = nf_config::require<std::uint16_t>(
                    config, "application_list_port", "DCSF_APPLICATION_LIST_PORT"),
                .most_sessions = nf_config::require<std::size_t>(config, "max_application_lists"),
                .longest = std::chrono::hours(24)},
            dcsf::Applications::Needs{
                .rights = [&peers](const std::string& user) -> std::optional<dcsf::Rights> {
                    const auto [status, data] = peers.service_data(user);
                    return status == 200   ? dcsf::parse_rights(data)
                           : status == 404 ? std::optional(dcsf::Rights{})
                                           : std::nullopt;
                },
                .fetch = [&](const std::string& application) -> dcsf::Applications::Page {
                    if (repository.empty()) {
                        return {.status = 404, .type = {}, .body = {}};
                    }
                    http2::ClientRequest req;
                    req.method = "GET";
                    req.url = repository + "/" + sbi_core::uri::encode_path_segment(application);
                    const auto resp = repository_client.send(req);
                    if (!resp.has_value() || (resp->status != 200 && resp->status != 404)) {
                        spdlog::warn("dcsf: the application repository gives no {}", application);
                        return {.status = 502, .type = {}, .body = {}};
                    }
                    const auto type = resp->headers.find("content-type");
                    return {.status = static_cast<int>(resp->status),
                            .type = type == resp->headers.end() ? "application/octet-stream"
                                                                : type->second,
                            .body = resp->status == 200 ? resp->body : std::string()};
                }});
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("dcsf: the application list cannot start: ") + e.what());
    }

    sbi_core::init_metrics(nf_config::require<std::string>(
        config, "metrics_bind_address", "DCSF_METRICS_BIND_ADDRESS"));
    auto offers = sbi_core::get_meter("dcsf")->CreateUInt64Counter(
        "dcsf_offers_total", "Offers with data channels, by decision");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("dcsf: starting, nfInstanceId={}", instance_id);

    boost::asio::io_context ioc;
    http2::Server server(ioc, bind, port, dcsf_tls());
    server.set_authorizer(std::make_shared<const http2::Authorizer>(
        http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required", "DCSF_OAUTH2_REQUIRED"),
            .nf_type = "DCSF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));

    const auto decided = [&](const char* decision, http2::Response response) {
        offers->Add(1, {{"decision", decision}});
        return response;
    };
    // AG.2.1.1 steps 7 to 9: a company asks for data channels to phones.
    const auto external = [&](const std::string& ims_as, const json& event) {
        try {
            const auto session = event.at("sessionId").get<std::string>();
            const auto served = dcsf::served_user(event);
            for (const auto& user : dcsf::targets_of(event)) {
                const auto [status, data] = peers.service_data(user);
                if (status == 404 && !served.empty() && user != served) {
                    continue; // of another network: its own DCSF is asked by its own IMS AS
                }
                if (status == 404) {
                    return decided(
                        "no_data",
                        http2::problem_response(
                            404, "Not Found", "no data channels for this user", "USER_NOT_FOUND"));
                }
                const auto rights = status == 200 ? dcsf::parse_rights(data) : std::nullopt;
                if (!rights) {
                    return decided("failed", failure("the user's data cannot be read"));
                }
                if (!dcsf::allows(*rights, event)) {
                    return decided("rejected",
                                   http2::problem_response(403,
                                                           "Forbidden",
                                                           "the user may not have this application",
                                                           std::nullopt));
                }
            }
            const auto wanted = dcsf::instructions(
                event, [&](const std::string& user) -> std::optional<dcsf::ApplicationList> {
                    const auto root = applications->open(session, user);
                    if (root.empty()) {
                        return std::nullopt;
                    }
                    const auto port = applications->port();
                    return dcsf::ApplicationList{
                        .endpoint = {{"ip", {{"ipv4Addr", list_address}}},
                                     {"portNumber", port},
                                     {"fingerprints", json::array({applications->fingerprint()})},
                                     {"securitySetup", "PASSIVE"}},
                        .root = "https://" + list_address + ":" + std::to_string(port) + root};
                });
            if (!wanted || !peers.instruct(ims_as, session, *wanted)) {
                applications->close(session);
                return decided("failed", failure("the change cannot be instructed"));
            }
        } catch (const json::exception& e) {
            return http2::problem_response(400,
                                           "Bad Request",
                                           std::string("mediaInfoSet: ") + e.what(),
                                           http2::dto_error_cause(e));
        }
        http2::Response yes;
        yes.status = 204;
        return decided("allowed", yes);
    };
    // Nimsas_SessionEventControl Notify (TS 29.175 5.2.2.2.2). A notification has no token
    // (TS 33.501 13.4.1.0); mutual TLS authenticates the IMS AS.
    server.add_route(
        "POST",
        kEventsPath,
        [&](const http2::Request& req) {
            http2::Response answer;
            const auto body =
                http2::parse_json_body<sbi_gen::SessionEventNotification>(req, answer);
            if (!body) {
                return answer;
            }
            answer.status = 204;
            const json event = json::parse(req.body);
            const auto type = event.at("notificationEvent").at("eventType").get<std::string>();
            const auto agent = req.headers.find("user-agent");
            const auto ims_as =
                agent == req.headers.end() ? "" : dcsf::ims_as_instance(agent->second);
            if (type == "EXTERNAL_SESSION_UPDATE" || type == "EXTERNAL_SESSION_CREATE") {
                return external(ims_as, event);
            }
            if (type == "SESSION_TERMINATION") {
                applications->close(event.at("sessionId").get<std::string>());
            }
            if (type != "SESSION_ESTABLISHMENT_REQUEST" && type != "MEDIA_CHANGE_REQUEST") {
                return answer; // nothing to decide
            }
            const auto user = dcsf::served_user(event);
            if (user.empty() || !event.contains("mediaInfoList")) {
                return http2::problem_response(400,
                                               "Bad Request",
                                               "the served user or its media are missing",
                                               "OPTIONAL_IE_INCORRECT");
            }
            const auto [status, data] = peers.service_data(user);
            if (status == 404) {
                return decided(
                    "no_data",
                    http2::problem_response(
                        404, "Not Found", "no data channels for this user", "USER_NOT_FOUND"));
            }
            if (status != 200) {
                return decided("failed", failure("the HSS gives no data"));
            }
            const auto rights = dcsf::parse_rights(data);
            if (!rights) {
                spdlog::error("dcsf: the repository data of a user are not what this DCSF writes");
                return decided("failed", failure("the user's data cannot be read"));
            }
            std::set<std::string> refused;
            try {
                refused = dcsf::refused_media(*rights, event.at("mediaInfoList"));
            } catch (const json::exception& e) {
                return http2::problem_response(400,
                                               "Bad Request",
                                               std::string("mediaInfoList: ") + e.what(),
                                               http2::dto_error_cause(e));
            }
            if (refused.empty()) {
                return decided("allowed", answer);
            }
            if (!peers.reject(ims_as, event.at("sessionId").get<std::string>(), refused)) {
                return decided("failed", failure("the IMS AS did not take the instruction"));
            }
            return decided("rejected", answer);
        },
        http2::RouteAuth::None);

    auto info = json::object();
    if (!domains.empty()) {
        info["imsDomainNameList"] = domains;
    }
    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "DCSF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"dcsfInfo", info},
                       {"defaultNotificationSubscriptions",
                        json::array({json{{"notificationType", "DC_SESSION_EVENT_NOTIFICATION"},
                                          {"callbackUri", self_base + kEventsPath}}})}};
    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("dcsf: listening on https://{}:{} (TLS 1.3 + mTLS)", bind, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
