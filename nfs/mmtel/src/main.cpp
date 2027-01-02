// nfs/mmtel: the MMTel enabler server (ADR-1108), by which applications start, change and end calls
// with data channels, hear of them, and manage their data channel applications. TS 23.392,
// TS 29.392 V19.4.0.
//
// Generated from specs/5G_APIs-REL-19/TS29392_MMTel_CallControl.yaml, TS29392_MMTel_CallEvent.yaml,
// TS29392_MMTel_DCAppCall.yaml and TS29392_MMTel_DCAppManagement.yaml, forge.3gpp.org REL-19,
// commit bca84b6.
//
// DISCLOSED, not hidden:
//   * Calls with data channels only. The IMS AS starts no voice or video call between two phones,
//     so a request for one is answered with FAILED (app_call()) or refused by the IMS AS.
//   * callResult SUCCESS means that the network has taken the request; whether the phone took the
//     call comes as a notification, because a person may need longer than an HTTP request lives.
//   * update-dc-media: for sessions that this server knows, since the request does not name the
//     users. Where the channel of an application ends is a setting, as no message says it;
//     mediaResourceInfo and mediaDirection of a request change nothing.
//   * MMTel_CallEvent tells of the sessions of the application server itself, not of other calls.
//   * DcAppUpdateParameters has no attributes in the YAML (they are in its description by a wrong
//     indentation); they are read as table 6.1.6.2.7-1 has them, which is DcAppConfigParameters.
//   * secCred is not used: the application server is known by its token or certificate. Of a
//     profile, appVal counts here; the rest is kept and told.
//   * A notification is sent once.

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
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29175_Nimsas_ImsSessionManagement_grp.hpp"
#include "TS29392_MMTel_DCAppCall.hpp"
#include "TS29392_MMTel_DCAppManagement.hpp"
#include "TS29522_ImsSessionManagement.hpp"
#include "applications.hpp"
#include "calls.hpp"
#include "exposure_charging/exposure_charging.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "servers.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/mmtel/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/mmtel/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kSessions = "/mmtel-callcontrol/v1/ims-sessions";
constexpr const char* kAppCalls = "/mmtel-dcappcall/v1";
constexpr const char* kApplications = "/mmtel-dcappmgmt/v1/dcapps";

sbi_core::http2::TlsConfig mmtel_tls() {
    return {.cert_path = CERTS_DIR "/mmtel/cert.pem",
            .key_path = CERTS_DIR "/mmtel/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(mmtel_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "mmtel",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("mmtel: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("mmtel: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response forbidden(const std::string& why) {
    return problem_response(403, "Forbidden", why, "AF_NOT_AUTHORIZED");
}

std::set<std::string> names_of(const Request& req) {
    std::set<std::string> out{req.peer_cert_dns_names.begin(), req.peer_cert_dns_names.end()};
    out.insert(req.peer_cert_cn);
    out.insert(req.token_sub);
    return out;
}

} // namespace

int main() {
    sbi_core::init_logging("mmtel");
    sbi_core::init_tracing("mmtel");
    const auto config = nf_config::load("mmtel", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "MMTEL_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "MMTEL_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MMTEL_NRF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "MMTEL_SELF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "mmtel",
        nf_config::require<std::string>(config, "advertised_ipv4", "MMTEL_ADVERTISED_IPV4"),
        nrf_base);
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("mmtel: ") + name + " must be at least 1");
        }
        return static_cast<std::size_t>(value);
    };
    std::atomic<std::shared_ptr<const mmtel::Servers>> servers;
    if (auto read = mmtel::parse_servers(nf_config::require<json>(config, "application_servers"))) {
        servers = std::make_shared<const mmtel::Servers>(*std::move(read));
    } else {
        nf_config::fatal("mmtel: application_servers: " + read.error());
    }
    const auto readers =
        nf_config::require<json>(config, "repository_readers").get<std::set<std::string>>();

    auto valkey = nf_config::state_valkey(config, "MMTEL", "mmtel");
    if (!valkey.has_value()) {
        nf_config::fatal("mmtel: redis_url is needed, calls and applications are kept there");
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "MMTEL_STATE_NAME")
            .value_or("mmtel"));
    sbi_core::init_metrics(metrics_bind_address);
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    const auto meter = sbi_core::get_meter("mmtel");
    const auto requests_total = meter->CreateUInt64Counter(
        "mmtel_requests_total", "Requests to the MMTel enabler server, by operation and result");
    const auto events_total =
        meter->CreateUInt64Counter("mmtel_call_events_total", "News of calls, by kind");

    // TS 32.254 5.4: an application pays for a call, or an application in it, that came about.
    std::unique_ptr<exposure_charging::ExposureCharging> charging;
    if (const auto wanted = exposure_charging::parse_exposure_charging(
            nf_config::require<json>(config, "exposure_charging"));
        !wanted.has_value()) {
        nf_config::fatal("mmtel: exposure_charging: " + wanted.error());
    } else if (wanted->enabled) {
        charging = std::make_unique<exposure_charging::ExposureCharging>(
            *wanted, "mmtel", instance_id, nrf_base, mmtel_tls(), "/mmtel-");
    }

    sbi_core::http2::Client nef_client(mmtel_tls());
    sbi_core::OAuth2Client nef_token(
        nef_client, nrf_base + "/oauth2/token", instance_id, "3gpp-ims-sm", "NEF");
    nef_client.set_timeouts(std::chrono::seconds(3), std::chrono::seconds(10));
    // A notification has no token (TS 33.501 13.4.1).
    sbi_core::http2::Client news_client(mmtel_tls());
    news_client.set_timeouts(std::chrono::seconds(3), std::chrono::seconds(5));

    std::optional<mmtel::Applications> applications;
    std::optional<mmtel::Calls> calls;
    sbi_core::BoundedWorker messenger(10'000);
    const auto tell = [&](const mmtel::Calls::News& news) {
        bool all_taken = true;
        for (const auto& [uri, body] : news.to) {
            sbi_core::http2::ClientRequest out;
            out.method = "POST";
            out.url = uri;
            out.headers.emplace("content-type", "application/json");
            out.body = body.dump();
            const auto resp = news_client.send(out);
            if (!resp || resp->status >= 300) {
                all_taken = false;
                spdlog::warn("mmtel: {} does not take the news of a call: {}",
                             news.server_id,
                             resp ? std::to_string(resp->status) : resp.error());
            }
        }
        events_total->Add(1,
                          {{"result", news.is_result ? "came_about" : "other"},
                           {"told", all_taken ? "yes" : "no"}});
        return 200; // the call is there, whether its owner heard of it or not
    };
    try {
        applications.emplace(
            *state.map("applications"),
            mmtel::Applications::Settings{.most = at_least_1("max_applications"),
                                          .most_octets = at_least_1("max_package_octets")});
        calls.emplace(
            *state.map("calls"),
            mmtel::Calls::Settings{.self_base = self_base,
                                   .nef_base = nf_config::require<std::string>(
                                       config, "nef_base_url", "MMTEL_NEF_BASE_URL"),
                                   .af_id = nf_config::require<std::string>(config, "nef_af_id"),
                                   .most = at_least_1("max_calls"),
                                   .most_of_one = at_least_1("max_calls_of_one")},
            [&nef_client,
             &nef_token](const std::string& method,
                         const std::string& url,
                         const json& body) -> std::optional<sbi_core::http2::ClientResponse> {
                sbi_core::http2::ClientRequest out;
                out.method = method;
                out.url = url;
                if (const auto token = nef_token.get_bearer_token()) {
                    out.headers.emplace("authorization", "Bearer " + *token);
                } else {
                    spdlog::warn("mmtel: no access token for the NEF: {}", token.error());
                }
                if (!body.is_null()) {
                    out.headers.emplace("content-type", "application/json");
                    out.body = body.dump();
                }
                const auto resp = nef_client.send(out);
                if (!resp) {
                    spdlog::warn("mmtel: the NEF does not answer: {}", resp.error());
                    return std::nullopt;
                }
                return *resp;
            },
            [&](const mmtel::Calls::News& news) {
                const bool room = messenger.try_post([&, news] {
                    if (!charging) {
                        tell(news);
                        return;
                    }
                    exposure_charging::ApiEvent event;
                    event.af_id = news.server_id;
                    event.api = news.api;
                    event.direction = "NOTIFICATION";
                    event.operation = "POST";
                    event.resource = "a call came about";
                    event.has_result = news.is_result;
                    if (!charging->on_notification(event, [&] { return tell(news); })) {
                        spdlog::warn("mmtel: {} is not told of a call: the CHF does not grant it",
                                     news.server_id);
                    }
                });
                if (!room) {
                    spdlog::error("mmtel: too much to tell, {} is not told of a call",
                                  news.server_id);
                }
            });
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mmtel: it cannot start: ") + e.what());
    }

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, mmtel_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "AF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }
    const auto route = [&](const char* method,
                           const std::string& path,
                           const std::string& operation,
                           auto handler) {
        server.add_route(method, path, [&requests_total, operation, handler](const Request& req) {
            auto resp = handler(req);
            requests_total->Add(
                1, {{"operation", operation}, {"result", resp.status < 300 ? "ok" : "refused"}});
            return resp;
        });
    };
    // The application server `id` when the caller is it and may do this.
    const auto server_of = [&](const Request& req,
                               const std::string& id,
                               bool mmtel::Server::*may) -> std::optional<mmtel::Server> {
        const auto all = servers.load();
        const auto it = all->find(id);
        return it != all->end() && it->second.*may && mmtel::is_caller(it->second, names_of(req))
                   ? std::optional(it->second)
                   : std::nullopt;
    };
    // The one that the caller is, where the request does not say it.
    const auto caller_of = [&](const Request& req) -> std::optional<std::string> {
        const auto all = servers.load();
        const auto names = names_of(req);
        std::optional<std::string> found;
        for (const auto& [id, one] : *all) {
            if (one.calls && mmtel::is_caller(one, names)) {
                if (found) {
                    return std::nullopt; // two: nobody can say which
                }
                found = id;
            }
        }
        return found;
    };

    // --- MMTel_CallControl, TS 29.392 5.5 and 6.4 ---
    const auto one_session = std::string(kSessions) + "/{sessionId}";
    route("POST", kSessions, "create_call", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ImsSession>(req, no);
        if (!body.has_value()) {
            return no;
        }
        return server_of(req, body->afId, &mmtel::Server::calls)
                   ? calls->create(body->afId, json(*body))
                   : forbidden("the caller may not make calls for this afId");
    });
    route("PUT", one_session, "change_call", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ImsSession>(req, no);
        if (!body.has_value()) {
            return no;
        }
        return server_of(req, body->afId, &mmtel::Server::calls)
                   ? calls->replace(body->afId, req.path_params.at("sessionId"), json(*body))
                   : forbidden("the caller may not change calls for this afId");
    });
    route("PATCH", one_session, "change_call", [&](const Request& req) {
        const auto type = req.headers.find("content-type");
        if (type == req.headers.end() || !type->second.starts_with("application/json-patch+json")) {
            return problem_response(415,
                                    "Unsupported Media Type",
                                    "a change is application/json-patch+json",
                                    std::nullopt);
        }
        const auto changes = json::parse(req.body, nullptr, false);
        if (!changes.is_array() || changes.empty()) {
            return problem_response(
                400, "Bad Request", "the body must be an array of changes", "INVALID_MSG_FORMAT");
        }
        const auto id = caller_of(req);
        return id ? calls->patch(*id, req.path_params.at("sessionId"), changes)
                  : forbidden("the caller is no application server that may change calls");
    });
    route("DELETE", one_session, "end_call", [&](const Request& req) {
        const auto id = caller_of(req);
        return id ? calls->remove(*id, req.path_params.at("sessionId"))
                  : forbidden("the caller is no application server that may end calls");
    });

    // --- MMTel_DCAppCall, 5.3 and 6.2 ---
    const auto app_call = [&](const Request& req, auto type, auto handler) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<std::decay_t<decltype(type)>>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto id = caller_of(req);
        const auto server = id ? server_of(req, *id, &mmtel::Server::calls) : std::nullopt;
        if (!server) {
            return forbidden("the caller is no application server that may make calls");
        }
        const json wanted = *body;
        if (!wanted.at("notificationInfo").get<std::string>().starts_with("https://")) {
            return problem_response(400,
                                    "Bad Request",
                                    "notificationInfo must be an https URI",
                                    "MANDATORY_IE_INCORRECT");
        }
        return Response::json(200, handler(*id, *server, wanted).dump());
    };
    route("POST", std::string(kAppCalls) + "/dccall", "application_call", [&](const Request& req) {
        return app_call(req,
                        sbi_gen::DcCallReq{},
                        [&](const std::string& id, const mmtel::Server& by, const json& wanted) {
                            return calls->app_call(id, by, *applications, wanted);
                        });
    });
    route("POST",
          std::string(kAppCalls) + "/update-dc-media",
          "add_application",
          [&](const Request& req) {
              return app_call(
                  req,
                  sbi_gen::DcMediaUpdateReq{},
                  [&](const std::string& id, const mmtel::Server& by, const json& wanted) {
                      return calls->add_application(id, by, *applications, wanted);
                  });
          });

    // --- MMTel_DCAppManagement, 5.2 and 6.1 ---
    const auto manage = [&](const Request& req, auto type, const char* list, auto handler) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<std::decay_t<decltype(type)>>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const json wanted = *body;
        if (!server_of(req, body->reqId, &mmtel::Server::applications)) {
            return forbidden("the caller is not the provider of these applications");
        }
        if (wanted.at("dcAppNum") != wanted.at(list).size()) {
            return problem_response(400,
                                    "Bad Request",
                                    "dcAppNum is not the number of applications in the list",
                                    "MANDATORY_IE_INCORRECT");
        }
        try {
            return Response::json(200, handler(body->reqId, wanted).dump());
        } catch (const json::exception& e) {
            return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
        }
    };
    route("POST",
          std::string(kApplications) + "/configure",
          "configure_applications",
          [&](const Request& req) {
              return manage(req,
                            sbi_gen::DcAppConfigReq{},
                            "dcAppConfigParamList",
                            [&](const std::string& provider, const json& wanted) {
                                return applications->configure(provider, wanted);
                            });
          });
    route("POST",
          std::string(kApplications) + "/update",
          "update_applications",
          [&](const Request& req) {
              return manage(req,
                            sbi_gen::DcAppUpdateReq{},
                            "dcAppUpdateParamList",
                            [&](const std::string& provider, const json& wanted) {
                                for (auto one : wanted.at("dcAppUpdateParamList")) {
                                    one["appIndex"] = one.at("appId");
                                    static_cast<void>(
                                        one.get<sbi_gen::DcAppConfigParameters>()); // its types
                                }
                                return applications->update(provider, wanted);
                            });
          });
    route("POST",
          std::string(kApplications) + "/delete",
          "delete_applications",
          [&](const Request& req) {
              return manage(req,
                            sbi_gen::DcAppIdReq{},
                            "appIdList",
                            [&](const std::string& provider, const json& wanted) {
                                return applications->remove(provider, wanted);
                            });
          });
    route("POST",
          std::string(kApplications) + "/retrieval",
          "read_applications",
          [&](const Request& req) {
              return manage(req,
                            sbi_gen::DcAppIdReq{},
                            "appIdList",
                            [&](const std::string& provider, const json& wanted) {
                                return applications->retrieve(provider, wanted);
                            });
          });

    // The news of the NEF: no token (TS 33.501 13.4.1); the key in the path has 122 random bits.
    server.add_route(
        "POST",
        "/mmtel-callback/v1/sessions/{key}",
        [&](const Request& req) {
            Response no;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::ImsSessionEventNotification>(req, no);
            return body.has_value()
                       ? calls->notified(*servers.load(), req.path_params.at("key"), json(*body))
                       : no;
        },
        sbi_core::http2::RouteAuth::None);
    // The repository of the DCSF (DC4, which 3GPP leaves open): `application_repository_url` there.
    server.add_route(
        "GET",
        "/mmtel-packages/v1/{appId}",
        [&](const Request& req) {
            const auto names = names_of(req);
            if (std::ranges::none_of(readers, [&](const std::string& reader) {
                    return reader != "localhost" && names.contains(reader);
                })) {
                return forbidden("only the DCSF reads packages");
            }
            auto package = applications->package(req.path_params.at("appId"),
                                                 mmtel::Applications::Clock::now());
            if (!package) {
                return problem_response(
                    404, "Not Found", "there is no such application", std::nullopt);
            }
            Response out;
            out.status = 200;
            out.headers.emplace("content-type", package->type);
            out.body = std::move(package->body);
            return out;
        },
        sbi_core::http2::RouteAuth::None);

    const auto live_servers =
        nf_config::on_change({"application_servers"}, [&servers](const json& settings) {
            auto read = mmtel::parse_servers(settings.at("application_servers"));
            if (!read) {
                throw std::runtime_error(read.error());
            }
            servers = std::make_shared<const mmtel::Servers>(*std::move(read));
            spdlog::info("mmtel: the application servers are new");
        });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& changed) {
            sbi_core::apply_common_settings(server, changed);
        });
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "AF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", 30},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("mmtel-callcontrol", "v1", "1.0.1", profile_ipv4, port),
              sbi_core::nrf::service_entry("mmtel-callevent", "v1", "1.0.1", profile_ipv4, port),
              sbi_core::nrf::service_entry("mmtel-dcappcall", "v1", "1.0.1", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "mmtel-dcappmgmt", "v1", "1.0.1", profile_ipv4, port)})}};
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("mmtel: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
