// nfs/aiotf: the Ambient IoT Function. For an application it finds the Ambient IoT devices of an
// area, checks that they are genuine, and reads, writes or disables them (ADR-0981).
//
// Stage 2: TS 23.369 V19.5.0 5.3, 5.4, 5.6, 6.2 and 7.2, TS 33.369 V19.4.0 5.2 and 5.3. Stage 3:
// TS 29.569 V19.3.0 (TS29569_Naiotf_AIoT.yaml; specs/5G_APIs-REL-19, forge.3gpp.org REL-19,
// commit bca84b6), NAS of TS 24.369 V19.3.0, NGAP transfers of TS 38.413 V19.4.0 9.3.6.
//
// DISCLOSED, not hidden:
// - NG-RAN nodes are reached through an AMF (Namf_AIoT); there is no N2 of the AIOTF's own.
// - T-IDs are not used: a named device is paged by its AIoT Device Permanent Identifier, which TS
//   23.369 6.2.2 allows when privacy protection is not used. See nfs/adm/src/main.cpp for why.
// - Without `redis_url`, operations are in memory: a restart ends them, and the application is not
//   told. With it they go on (ADR-0999).
// - `suppFeat` is not answered: this API has no features.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/bounded_worker.hpp"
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
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29518_Namf_AIoT.hpp"
#include "TS29522_AIoT_grp.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "operations.hpp"
#include "request.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/aiotf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/aiotf/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kApi = "/naiotf-aiot/v1";
constexpr const char* kCallback = "/aiotf-callback/v1/ng-ran"; // {notifUri} of Namf_AIoT
constexpr std::size_t kMostSeen = 1000000;

sbi_core::http2::TlsConfig aiotf_tls() {
    return {.cert_path = CERTS_DIR "/aiotf/cert.pem",
            .key_path = CERTS_DIR "/aiotf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(aiotf_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "aiotf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("aiotf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("aiotf: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response refused(const aiotf::Refusal& refusal) {
    const char* title = refusal.status == 403 ? "Forbidden" : "Bad Request";
    if (refusal.attribute.empty()) {
        return problem_response(refusal.status, title, refusal.detail, refusal.cause);
    }
    return problem_response(
        refusal.status,
        title,
        refusal.attribute + ": " + refusal.detail,
        refusal.cause,
        {sbi_core::invalid_body_ie(json::json_pointer("/" + refusal.attribute), refusal.detail)});
}
Response failed(const std::string& detail) { // TS 29.569 table 6.1.7.3-1
    return problem_response(500, "Internal Server Error", detail, "UNSPECIFIED_FAILURE");
}

// The ADM (AIOT6), the AMFs (AIOT4) and the applications or the NEF.
class Peers {
public:
    Peers(std::string adm_base, std::string instance_id)
        : adm_base_(std::move(adm_base)), instance_id_(std::move(instance_id)) {
        client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(10));
    }

    // The IndividualAfAuthorizationData; null when nothing is known of this AF; no value when the
    // ADM did not answer.
    std::optional<json> authorization(const std::string& af) {
        const auto resp =
            ask("GET",
                "/nadm-dm/v1/af-authorization-data?af-id=" + sbi_core::uri::encode_query_value(af));
        if (!resp.has_value() || (resp->status != 200 && resp->status != 404)) {
            return std::nullopt;
        }
        if (resp->status == 404) {
            return json();
        }
        const auto data = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
        return data.is_object() ? data.value("afAuthData", json::object()).value(af, json())
                                : json();
    }
    std::optional<aiot::Rand> rand_n() {
        const auto answer = secure("get-rand", nullptr);
        return answer.has_value() ? aka_crypto::from_hex<16>(answer->value("randN", std::string()))
                                  : std::nullopt;
    }
    std::optional<json> authentication(const json& request) {
        const auto answer = secure("get-authentication", request);
        return answer.has_value() ? std::optional(answer->value("authDataSets", json::array()))
                                  : std::nullopt;
    }
    std::optional<aiot::Kaiotf>
    session_key(const aiot::Bytes& device, const aiot::Rand& rand_n, const aiot::Rand& rand_d) {
        const auto answer = secure("get-session-key",
                                   {{"aiotDevPermId", aka_crypto::eap::base64_encode(device)},
                                    {"randN", aka_crypto::to_hex(rand_n)},
                                    {"randD", aka_crypto::to_hex(rand_d)}});
        return answer.has_value() ? aka_crypto::from_hex<16>(answer->value("kAiotf", std::string()))
                                  : std::nullopt;
    }
    // TS 23.369 5.3.1: the last known AIOTF, which the NEF may ask for.
    void seen(const aiot::Bytes& device) {
        {
            const std::lock_guard lock(mutex_);
            if (seen_.size() >= kMostSeen) {
                seen_.clear();
            }
            if (!seen_.insert(device).second) {
                return;
            }
        }
        const auto told = worker_.try_post([this, device] {
            const auto resp =
                ask("PATCH",
                    "/nadm-dm/v1/aiot-device-profile-data/" +
                        sbi_core::uri::encode_path_segment(aka_crypto::eap::base64_encode(device)),
                    json{{"lastKnownAiotfInfo",
                          {{"lastKnownAiotfInfoInd", true}, {"lastKnownAiotfId", instance_id_}}}},
                    "application/merge-patch+json");
            if (!resp.has_value() || resp->status >= 300) {
                spdlog::warn("aiotf: the ADM did not take the last known AIOTF of a device: {}",
                             resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                              : resp.error());
            }
        });
        if (!told) {
            spdlog::warn("aiotf: too many devices to tell the ADM of, one is left out");
        }
    }

    bool deliver(const aiotf::Node& node,
                 ngap::aiot::Kind kind,
                 std::uint16_t correlation,
                 std::optional<std::uint32_t> device,
                 const aiot::Bytes& transfer,
                 const std::string& callback) {
        json request{{"ranNodeId", node.id},
                     {"aiotMessage",
                      {{"ngapMessageType", ngap::aiot::procedure_of(kind)},
                       {"aiotNgapData", {{"contentId", "n2"}}}}},
                     {"aiotMessageType", ngap::aiot::name_of(kind)},
                     {"notifUri", callback},
                     {"aiotfId", instance_id_},
                     {"correlationId", correlation}};
        if (device.has_value()) {
            request["ranAiotDeviceNgapId"] = *device;
        }
        const auto body = sbi_core::multipart::encode(
            {{"application/json", std::nullopt, request.dump()},
             {"application/vnd.3gpp.ngap", "n2", std::string(transfer.begin(), transfer.end())}});
        const auto resp = send("POST",
                               node.amf_base_url + "/namf-aiot/v1/transfer",
                               body.body,
                               body.content_type_header);
        if (!resp.has_value() || resp->status >= 300) {
            spdlog::warn("aiotf: {} to gNB {} through {}: {}",
                         ngap::aiot::name_of(kind),
                         node.id.dump(),
                         node.amf_base_url,
                         resp.has_value()
                             ? "HTTP " + std::to_string(resp->status) + " " + resp->body
                             : resp.error());
            return false;
        }
        return true;
    }
    void notify(const std::string& uri, const json& notification) {
        constexpr int kAttempts = 3;
        for (int attempt = 1; attempt <= kAttempts; ++attempt) {
            const auto resp = send("POST", uri, notification.dump(), "application/json");
            if (resp.has_value() && resp->status < 500) {
                if (resp->status >= 300) {
                    spdlog::warn("aiotf: {} refuses a notification: HTTP {}", uri, resp->status);
                }
                return;
            }
            spdlog::warn("aiotf: a notification to {}, attempt {}: {}",
                         uri,
                         attempt,
                         resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
            std::this_thread::sleep_for(std::chrono::milliseconds(200 * attempt));
        }
    }

private:
    tl::expected<sbi_core::http2::ClientResponse, std::string> send(const std::string& method,
                                                                    const std::string& url,
                                                                    const std::string& body,
                                                                    const std::string& type) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.empty()) {
            req.headers.emplace("content-type", type);
            req.body = body;
        }
        return client_.send(req);
    }
    tl::expected<sbi_core::http2::ClientResponse, std::string>
    ask(const std::string& method,
        const std::string& path,
        const json& body = nullptr,
        const std::string& type = "application/json") {
        return send(method, adm_base_ + path, body.is_null() ? "" : body.dump(), type);
    }
    // Nadm_Sec. Its answers are secrets and are not logged.
    std::optional<json> secure(const std::string& operation, const json& request) {
        const auto resp = ask("POST", "/nadm-sec/v1/" + operation, request);
        if (!resp.has_value() || resp->status != 200) {
            if (!resp.has_value() || resp->status != 404) { // 404: it knows no such device
                spdlog::warn("aiotf: the ADM did not do {}: {}",
                             operation,
                             resp.has_value() ? "HTTP " + std::to_string(resp->status)
                                              : resp.error());
            }
            return std::nullopt;
        }
        auto answer = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
        return answer.is_object() ? std::optional(std::move(answer)) : std::nullopt;
    }

    const std::string adm_base_;
    const std::string instance_id_;
    sbi_core::http2::Client client_{aiotf_tls()};
    std::mutex mutex_;
    std::set<aiot::Bytes> seen_;
    sbi_core::BoundedWorker worker_{100000}; // last
};

} // namespace

int main() {
    sbi_core::init_logging("aiotf");
    sbi_core::init_tracing("aiotf");
    const auto config = nf_config::load("aiotf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "AIOTF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "AIOTF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "AIOTF_NRF_BASE_URL");
    const auto adm_base =
        nf_config::require<std::string>(config, "adm_base_url", "AIOTF_ADM_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "AIOTF_SELF_BASE_URL");
    const auto ask_adm = nf_config::require<bool>(config, "af_authorization");
    const aiotf::Limits limits{
        .least_interval =
            std::chrono::seconds(nf_config::require<int>(config, "min_time_interval_seconds")),
        .most_named_devices = nf_config::require<std::size_t>(config, "max_named_devices")};
    auto nodes = aiotf::read_nodes(config.value("ng_ran_nodes", json()));
    if (!nodes.has_value()) {
        spdlog::critical("aiotf: ng_ran_nodes: {}", nodes.error());
        return 1;
    }
    aiotf::Settings settings{
        .nodes = *nodes,
        .callback = self_base + kCallback,
        .cipher = nf_config::require<bool>(config, "cipher_commands"),
        .time_limit =
            std::chrono::seconds(nf_config::require<int>(config, "session_timeout_seconds")),
        .most_operations = nf_config::require<std::size_t>(config, "max_operations"),
        .workers = nf_config::require<std::size_t>(config, "workers")};
    if (settings.time_limit.count() < 1 || settings.workers < 1 || settings.workers > 64) {
        spdlog::critical("aiotf: session_timeout_seconds or workers cannot be used");
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "aiotf",
        nf_config::require<std::string>(config, "advertised_ipv4", "AIOTF_ADVERTISED_IPV4"),
        nrf_base);

    nf_config::NfState state(
        nf_config::state_valkey(config, "AIOTF", "aiotf"),
        nf_config::optional<std::string>(config, "state_name", "AIOTF_STATE_NAME")
            .value_or("aiotf"));
    settings.store = state.map("operations");

    sbi_core::init_metrics(metrics_bind_address);
    const auto meter = sbi_core::get_meter("aiotf");
    auto requests_total = meter->CreateUInt64Counter(
        "aiotf_requests_total", "Inventories and commands asked for, by operation and status");
    auto devices_total =
        meter->CreateUInt64Counter("aiotf_devices_total", "Answers of devices by result");
    const auto instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    sbi_core::install_default_token_source(aiotf_tls(), nrf_base + "/oauth2/token", instance_id);
    Peers peers(adm_base, instance_id);
    aiotf::Operations operations(
        std::move(settings),
        {.authentication = [&](const json& request) { return peers.authentication(request); },
         .session_key =
             [&](const auto& device, const auto& rand_n, const auto& rand_d) {
                 return peers.session_key(device, rand_n, rand_d);
             },
         .deliver =
             [&](const auto& node,
                 auto kind,
                 auto correlation,
                 auto device,
                 const auto& transfer,
                 const auto& callback) {
                 return peers.deliver(node, kind, correlation, device, transfer, callback);
             },
         .notify = [&](const auto& uri, const auto& what) { peers.notify(uri, what); },
         .seen = [&](const auto& device) { peers.seen(device); },
         .count =
             [&](const char* result, std::uint64_t devices) {
                 devices_total->Add(devices, {{"result", std::string(result)}});
             }});

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, aiotf_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "AIOTF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }

    // TS 23.369 6.2.2 and 6.2.3 steps 3 to 5; the rest is in Operations.
    const auto handle = [&](const json& body, bool command) -> Response {
        auto request = aiotf::read_request(body, command, limits);
        if (!request.has_value()) {
            return refused(request.error());
        }
        if (ask_adm) {
            const auto authorization = peers.authorization(request->af);
            if (!authorization.has_value()) {
                return failed("the ADM did not answer");
            }
            if (authorization->is_null()) {
                return refused({403, "AF_NOT_AUTHORIZED", "nothing is known of this AF"});
            }
            if (const auto no = aiotf::authorize(*request, *authorization); no.has_value()) {
                return refused(*no);
            }
        }
        auto where = aiotf::choose(*nodes, *request);
        if (where.empty()) {
            return failed("no NG-RAN node serves this area");
        }
        const auto rand_n = peers.rand_n();
        if (!rand_n.has_value()) {
            return failed("the ADM did not answer");
        }
        const auto af = request->af;
        const auto id = operations.begin(std::move(*request), std::move(where), *rand_n);
        if (!id.has_value()) {
            return problem_response(503,
                                    "Service Unavailable",
                                    "too many operations (max_operations)",
                                    "NF_CONGESTION");
        }
        spdlog::info(
            "aiotf: operation {}: {} for AF {}", *id, command ? "command" : "inventory", af);
        return Response::json(200, json{{"transId", *id}}.dump());
    };
    const auto counted = [&](const char* operation, Response resp) {
        requests_total->Add(
            1, {{"operation", std::string(operation)}, {"status", std::to_string(resp.status)}});
        return resp;
    };
    server.add_route("POST", std::string(kApi) + "/request-inv", [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::InventoryReq_Naiotf_AIoT>(req, no);
        return counted("inventory", body.has_value() ? handle(json(*body), false) : no);
    });
    server.add_route("POST", std::string(kApi) + "/request-cmd", [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::CommandReq_Naiotf_AIoT>(req, no);
        return counted("command", body.has_value() ? handle(json(*body), true) : no);
    });

    // Namf_AIoT_Notify. Notifications carry no token (TS 33.501 13.4.1.0); the operation in the
    // path cannot be guessed.
    server.add_route(
        "POST",
        std::string(kCallback) + "/{operation}/{correlation}",
        [&](const Request& req) {
            Response no;
            const auto type = req.headers.find("content-type");
            if (type == req.headers.end() ||
                !sbi_core::multipart::is_multipart_related(type->second)) {
                return problem_response(
                    415, "Unsupported Media Type", "multipart/related is needed", std::nullopt);
            }
            const auto body =
                sbi_core::http2::parse_multipart_json_body<sbi_gen::AiotInfoNotification>(req, no);
            if (!body.has_value()) {
                return no;
            }
            const json told = *body;
            const auto kind = ngap::aiot::kind_of(told.at("aiotMessageType").get<std::string>());
            const auto wanted = told.value("/aiotMessage/aiotNgapData/contentId"_json_pointer, "");
            aiot::Bytes transfer;
            for (const auto& part : sbi_core::multipart::parse(type->second, req.body).value()) {
                if (part.content_id == wanted) {
                    transfer.assign(part.body.begin(), part.body.end());
                }
            }
            const auto& correlation = req.path_params.at("correlation");
            if (!kind.has_value() || transfer.empty() || correlation.size() > 5 ||
                correlation.find_first_not_of("0123456789") != std::string::npos) {
                return problem_response(
                    400, "Bad Request", "no message of an NG-RAN node", "MANDATORY_IE_INCORRECT");
            }
            if (!operations.message(req.path_params.at("operation"),
                                    static_cast<std::uint16_t>(std::stoul(correlation)),
                                    *kind,
                                    std::move(transfer))) {
                return problem_response(
                    503, "Service Unavailable", "too many messages wait", "NF_CONGESTION");
            }
            Response out;
            out.status = 204;
            return out;
        },
        sbi_core::http2::RouteAuth::None);

    auto service = sbi_core::nrf::service_entry("naiotf-aiot", "v1", "1.0.0", profile_ipv4, port);
    service["allowedNfTypes"] = {"NEF", "AF"}; // TS 23.369 table 7.2.1-1
    auto areas = json::array();                // for the NEF's discovery (ADR-0797)
    for (const auto& node : *nodes) {
        const auto add = [&](const std::vector<ngap::aiot::Area>& served) {
            for (const auto& area : served) {
                if (const auto id = aiotf::area_id(area);
                    std::ranges::find(areas, id) == areas.end()) {
                    areas.push_back(id);
                }
            }
        };
        add(node.areas);
        for (const auto& reader : node.readers) {
            add(reader.areas);
        }
    }
    json profile{{"nfInstanceId", instance_id},
                 {"nfType", "AIOTF"},
                 {"nfStatus", "REGISTERED"},
                 {"ipv4Addresses", json::array({profile_ipv4})},
                 {"heartBeatTimer", 30},
                 {"nfServices", json::array({service})}};
    if (!areas.empty()) {
        profile["aiotfInfoList"]["1"] = {{"aiotAreaIDList", areas}};
    }
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    const std::jthread clock([&](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            operations.look_at_the_clock();
        }
    });
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info(
        "aiotf: listening on https://{}:{}, {} NG-RAN nodes", bind_address, port, nodes->size());
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
