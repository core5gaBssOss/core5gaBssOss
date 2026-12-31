// CBCF, the function that brings public warnings to the phones of an area: TS 23.041 V19.4.0 3.4
// and 9A (ADR-0910). It offers no service of 3GPP; it uses Namf_Communication (N50),
// specs/5G_APIs-REL-19/TS29518_Namf_Communication.yaml, commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6. The interface for the authorities who warn is outside
// the scope of 3GPP and therefore ours: docs/operations/public-warnings.md.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <set>
#include <stop_token>
#include <string>
#include <thread>

#include "distributor.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "warnings.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake"
#endif

constexpr const char* kWarnings = "/cbcf/v1/warnings";
constexpr const char* kAmfs = "/cbcf/v1/amfs";
constexpr const char* kCallbacks = "/cbcf-callback/v1";

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       cbcf::Distributor& distributor) {
    sbi_core::http2::Client http_client({.cert_path = CERTS_DIR "/cbcf/cert.pem",
                                         .key_path = CERTS_DIR "/cbcf/key.pem",
                                         .ca_path = CERTS_DIR "/ca/ca.crt",
                                         .verify = {}});
    constexpr int kHeartbeatSeconds = 30;
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "CBCF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    const auto registered = [&] {
        sbi_core::clear_default_token_backoff();
        distributor.wake();
    };
    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        const auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("cbcf: registered with NRF (HTTP {})", put_resp->status);
            registered();
            break;
        }
        spdlog::warn("cbcf: NRF registration attempt failed, retrying in 2s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(2))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .profile = profile,
                                   .log_name = "cbcf",
                                   .on_registered = registered},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

Response refused(const cbcf::Refused& why) {
    if (why.attribute.empty()) {
        return problem_response(why.status,
                                why.status == 404   ? "Not Found"
                                : why.status == 409 ? "Conflict"
                                                    : "Service Unavailable",
                                why.detail,
                                std::nullopt);
    }
    return problem_response(
        why.status,
        "Bad Request",
        why.detail,
        "INVALID_MSG_FORMAT",
        {sbi_core::invalid_body_ie(json::json_pointer("/" + why.attribute), why.detail)});
}

} // namespace

int main() {
    sbi_core::init_logging("cbcf");
    sbi_core::init_tracing("cbcf");
    const auto config = nf_config::load("cbcf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "CBCF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "CBCF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "CBCF_NRF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "CBCF_SELF_BASE_URL");
    const auto refresh = nf_config::require<int>(config, "amf_refresh_seconds");
    const auto retry = nf_config::require<int>(config, "amf_retry_seconds");
    const auto most = nf_config::require<std::size_t>(config, "max_warnings");
    std::set<std::string> warners;
    for (const auto& name : nf_config::require<json>(config, "cbe_names")) {
        warners.insert(name.get<std::string>());
    }
    if (refresh < 1 || retry < 1 || most < 1) {
        spdlog::critical("cbcf: amf_refresh_seconds, amf_retry_seconds or max_warnings cannot be "
                         "used");
        return 1;
    }
    if (warners.empty()) {
        spdlog::warn("cbcf: cbe_names is empty, so nobody may send a warning");
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "cbcf",
        nf_config::require<std::string>(config, "advertised_ipv4", "CBCF_ADVERTISED_IPV4"),
        nrf_base);

    // A warning without an end has to be cancelled some day, also after a restart.
    auto valkey = nf_config::state_valkey(config, "CBCF", "cbcf");
    if (!valkey.has_value()) {
        spdlog::critical("cbcf: redis_url is needed, the warnings are kept there");
        return 1;
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "CBCF_STATE_NAME").value_or("cbcf"));

    sbi_core::init_metrics(metrics_bind_address);
    auto warnings_total = sbi_core::get_meter("cbcf")->CreateUInt64Counter(
        "cbcf_warnings_total", "Requests of cell broadcast entities, by operation and result");
    const auto count = [&](const char* operation, const char* result) {
        warnings_total->Add(1, {{"operation", operation}, {"result", result}});
    };

    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    const sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/cbcf/cert.pem",
        .key_path = CERTS_DIR "/cbcf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::install_default_token_source(tls, nrf_base + "/oauth2/token", instance_id);
    std::unique_ptr<cbcf::Warnings> warnings;
    try {
        warnings = std::make_unique<cbcf::Warnings>(*state.map("warnings"), most);
    } catch (const std::exception& e) {
        spdlog::critical("cbcf: the warnings cannot be read: {}", e.what());
        return 1;
    }

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, tls);
    server.set_nf_instance_id(instance_id);
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }
    cbcf::Distributor distributor({.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .callback_base = self_base + kCallbacks,
                                   .refresh = std::chrono::seconds(refresh),
                                   .retry = std::chrono::seconds(retry)},
                                  *warnings,
                                  tls);

    // Whoever may warn is named in the configuration, by the certificate of the connection.
    const auto name_of = [&](const Request& req) -> std::optional<std::string> {
        if (warners.contains(req.peer_cert_cn)) {
            return req.peer_cert_cn;
        }
        const auto it = std::ranges::find_if(req.peer_cert_dns_names, [&](const auto& name) {
            return name != "localhost" && warners.contains(name);
        });
        return it == req.peer_cert_dns_names.end() ? std::nullopt : std::optional(*it);
    };
    const auto for_warners = [&](auto handler) {
        return [&, handler](const Request& req) {
            const auto name = name_of(req);
            if (!name.has_value()) {
                spdlog::warn(
                    "cbcf: '{}' may not warn: {} {}", req.peer_cert_cn, req.method, req.path);
                count("any", "forbidden");
                return problem_response(
                    403, "Forbidden", "this certificate is not one of cbe_names", std::nullopt);
            }
            return handler(req, *name);
        };
    };
    const auto one = std::string(kWarnings) + "/{warningId}";

    server.add_route(
        "POST", kWarnings, for_warners([&](const Request& req, const std::string& by) {
            const auto made =
                warnings->create(json::parse(req.body, nullptr, false), by, cbcf::Clock::now());
            count("create", made.has_value() ? "done" : "refused");
            if (!made.has_value()) {
                return refused(made.error());
            }
            spdlog::warn("cbcf: {} warns: {}", by, made->dump());
            distributor.wake();
            auto resp = Response::json(201, made->dump());
            resp.headers.emplace("location",
                                 self_base + kWarnings + "/" + made->at("id").get<std::string>());
            return resp;
        }));
    server.add_route("PUT", one, for_warners([&](const Request& req, const std::string& by) {
                         const auto made = warnings->replace(req.path_params.at("warningId"),
                                                             json::parse(req.body, nullptr, false),
                                                             by,
                                                             cbcf::Clock::now());
                         count("replace", made.has_value() ? "done" : "refused");
                         if (!made.has_value()) {
                             return refused(made.error());
                         }
                         spdlog::warn("cbcf: {} updates a warning: {}", by, made->dump());
                         distributor.wake();
                         return Response::json(200, made->dump());
                     }));
    server.add_route("DELETE", one, for_warners([&](const Request& req, const std::string& by) {
                         const auto id = req.path_params.at("warningId");
                         const bool found = warnings->cancel(id, cbcf::Clock::now());
                         count("cancel", found ? "done" : "refused");
                         if (!found) {
                             return refused({404, "no such warning", ""});
                         }
                         spdlog::warn("cbcf: {} cancels warning {}", by, id);
                         distributor.wake();
                         Response resp;
                         resp.status = 204;
                         return resp;
                     }));
    server.add_route("GET", kWarnings, for_warners([&](const Request&, const std::string&) {
                         return Response::json(
                             200, json{{"warnings", warnings->all(cbcf::Clock::now())}}.dump());
                     }));
    server.add_route("GET", one, for_warners([&](const Request& req, const std::string&) {
                         const auto found =
                             warnings->get(req.path_params.at("warningId"), cbcf::Clock::now());
                         return found.has_value() ? Response::json(200, found->dump())
                                                  : refused({404, "no such warning", ""});
                     }));
    server.add_route("GET", kAmfs, for_warners([&](const Request&, const std::string&) {
                         return Response::json(200, json{{"amfs", distributor.amfs()}}.dump());
                     }));

    // NonUeN2InfoNotify, TS 29.518 5.2.2.4.4. A notification has no token (TS 33.501 13.4.1).
    for (const char* kind : {"/areas", "/restarts"}) {
        server.add_route(
            "POST", std::string(kCallbacks) + "/{amf}" + kind, [&](const Request& req) {
                const auto& amf = req.path_params.at("amf");
                const auto type = req.headers.find("content-type");
                const auto parts = type == req.headers.end()
                                       ? tl::make_unexpected(std::string("no content type"))
                                       : sbi_core::multipart::parse(type->second, req.body);
                if (!distributor.knows(amf)) {
                    return problem_response(404, "Not Found", "no such AMF", std::nullopt);
                }
                const auto data = parts.has_value() && parts->size() > 1
                                      ? json::parse(parts->front().body, nullptr, false)
                                      : json();
                if (!data.is_object() ||
                    !distributor.notified(
                        amf, {(*parts)[1].body.begin(), (*parts)[1].body.end()}, data)) {
                    return problem_response(400,
                                            "Bad Request",
                                            "no warning message of a gNB in it",
                                            "INVALID_MSG_FORMAT");
                }
                Response resp;
                resp.status = 204;
                return resp;
            });
    }

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    const std::jthread nrf_lifecycle(
        run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4, std::ref(distributor));
    spdlog::info("cbcf: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
