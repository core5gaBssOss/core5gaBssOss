// nfs/adaes: the application data analytics enablement server (ADAES, ADR-1078). It tells
// application servers, the edge servers and the ECS how loaded and how available edge sites and the
// applications there are.
//
// Stage 2: TS 23.436 V19.5.0 8.8. Stage 3: TS 29.549 V19.9.0 7.10.7
// (TS29549_SS_ADAE_EdgeLoadAnalytics.yaml); its data by 7.10.13
// (TS29549_SS_ADCCF_DataCollection.yaml) from the edge enabler servers;
// specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6. It registers with the NRF as an AF:
// TS29510_Nnrf_NFManagement.yaml has no NFType for an ADAES. No charging specification names it:
// nothing is charged.
//
// DISCLOSED, not hidden: statistics only, no prediction. What the data of an edge server looks like
// is not in the standard (DataOutput is a text, event IDs are "preconfigured by OAM"), so only edge
// servers of this project are understood. Computing load, N6 load and the DN performance of the
// NWDAF are not used. No area. No ADAE client on phones, no A-ADRF and no A-DCCF.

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
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29549_SS_ADAE_EdgeLoadAnalytics.hpp"
#include "capif_aef/exposer.hpp"
#include "edge_load.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "reporting.hpp"

namespace {

using adaes::Clock;
using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/adaes/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/adaes/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kEdgeLoad = "/ss-adae-el/v1/edge-load";
constexpr const char* kCallback = "/adaes-callback/v1/edge-data";

sbi_core::http2::TlsConfig adaes_tls() {
    return {.cert_path = CERTS_DIR "/adaes/cert.pem",
            .key_path = CERTS_DIR "/adaes/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(adaes_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "adaes",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("adaes: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("adaes: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response wrong(const std::string& detail, const char* cause, const std::string& where = "") {
    return problem_response(400,
                            "Bad Request",
                            detail,
                            cause,
                            {sbi_core::invalid_body_ie(json::json_pointer(where), detail)});
}
Response not_there(const char* what) {
    return problem_response(404, "Not Found", std::string("no such ") + what, std::nullopt);
}
Response forbidden(const std::string& detail) {
    return problem_response(403, "Forbidden", detail, std::nullopt);
}
Response too_many(const char* what) {
    return problem_response(
        500, "Internal Server Error", std::string("too many ") + what, "INSUFFICIENT_RESOURCES");
}
Response no_content() {
    Response out;
    out.status = 204;
    return out;
}
} // namespace

int main() {
    sbi_core::init_logging("adaes");
    sbi_core::init_tracing("adaes");
    const auto config = nf_config::load("adaes", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "ADAES_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "ADAES_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "ADAES_NRF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "ADAES_SELF_BASE_URL");
    const auto most = nf_config::require<std::size_t>(config, "max_subscriptions");
    const auto longest =
        std::chrono::seconds(nf_config::require<int>(config, "subscription_max_lifetime_seconds"));
    const auto period =
        std::chrono::seconds(nf_config::require<int>(config, "collection_period_seconds"));
    const auto window =
        std::chrono::seconds(nf_config::require<int>(config, "statistics_window_seconds"));
    // Who may ask. Empty: everybody with a token.
    const auto consumers = nf_config::require<std::set<std::string>>(config, "consumers");
    auto sites = adaes::parse_sites(nf_config::require<json>(config, "edge_sites"));
    if (!sites.has_value() || most < 1 || longest.count() < 1 || period.count() < 1 ||
        window < period) {
        spdlog::critical("adaes: the settings cannot be used: {}",
                         sites.has_value()
                             ? "max_subscriptions, subscription_max_lifetime_seconds, "
                               "collection_period_seconds or "
                               "statistics_window_seconds"
                             : "edge_sites: " + sites.error());
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "adaes",
        nf_config::require<std::string>(config, "advertised_ipv4", "ADAES_ADVERTISED_IPV4"),
        nrf_base);

    auto valkey = nf_config::state_valkey(config, "ADAES", "adaes");
    if (!valkey.has_value()) {
        spdlog::critical("adaes: redis_url is needed, the subscriptions are kept there");
        return 1;
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "ADAES_STATE_NAME")
            .value_or("adaes"));

    sbi_core::init_metrics(metrics_bind_address);
    auto requests_total = sbi_core::get_meter("adaes")->CreateUInt64Counter(
        "adaes_requests_total", "Requests for analytics, by operation and result");

    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    std::optional<ue_tracking::Resources> subscriptions;
    std::optional<adaes::EdgeLoad> edge_load;
    std::optional<adaes::Reporting> reporting;
    try {
        subscriptions.emplace(*state.map("subscriptions"), most);
        edge_load.emplace(adaes::EdgeLoad::Settings{.sites = std::move(*sites),
                                                    .period = period,
                                                    .window = window,
                                                    .nrf_base = nrf_base,
                                                    .instance_id = instance_id,
                                                    .callback_base = self_base + kCallback},
                          *state.map("edge-data"),
                          adaes_tls());
        reporting.emplace(
            *subscriptions,
            std::map<std::string, adaes::Kind>{
                {"edge-load",
                 {.result = [&](const json& content) { return edge_load->result(content); },
                  .notification =
                      [](const std::string&, const json& content, const json& result) {
                          return adaes::edge_notification(content, result);
                      },
                  .essence = adaes::edge_essence}}},
            adaes_tls());
    } catch (const std::exception& e) {
        spdlog::critical("adaes: its state cannot be read: {}", e.what());
        return 1;
    }

    boost::asio::io_context ioc;
    auto server_tls = adaes_tls();
    std::unique_ptr<capif::Exposer> capif_exposer; // ADR-0994
    try {
        capif_exposer = capif::make_exposer(config, CERTS_DIR, "adaes", {"/ss-adae-"}, server_tls);
    } catch (const std::exception& e) {
        spdlog::critical("{}", e.what());
        return 1;
    }
    sbi_core::http2::Server server(ioc, bind_address, port, server_tls);
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "AF",
            .nf_instance_id = instance_id,
            .first = [&capif_exposer](const sbi_core::http2::Request& req)
                -> std::optional<sbi_core::http2::Authorization> {
                return capif_exposer ? capif_exposer->authorize(req) : std::nullopt;
            },
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }
    const auto route =
        [&](const char* method, const std::string& path, const char* operation, auto handler) {
            server.add_route(
                method, path, [&, operation, handler = std::move(handler)](const Request& req) {
                    auto resp = handler(req);
                    requests_total->Add(
                        1, {{"operation", operation}, {"result", std::to_string(resp.status)}});
                    return resp;
                });
        };

    constexpr const char* kSubscription = "subscription";
    // A subscription to one kind of analytics: kept, and answered with the result when it is asked
    // for at once.
    const auto subscribe =
        [&](const Request& req, const char* kind, const char* path, json content) {
            const auto wanted = adaes::reporting_of(content);
            const auto rules = adaes::parse_rules(wanted);
            if (!rules.has_value()) {
                return wrong(rules.error(),
                             "OPTIONAL_IE_INCORRECT",
                             content.contains("reportReq") ? "/reportReq" : "/repReq");
            }
            content.erase("report"); // only in the answer
            if (content.contains("suppFeat")) {
                content["suppFeat"] = "0";
            }
            const auto now = Clock::now();
            adaes::Listener listener{
                .owner = req.token_sub,
                .kind = kind,
                .content = content,
                .expires = std::min(rules->until.value_or(now + longest), now + longest),
                .last = std::nullopt,
                .sent = 0,
                .told = json()};
            const auto result =
                rules->at_once ? reporting->kind(kind).result(content) : std::nullopt;
            if (result.has_value()) { // the first of its reports
                listener.last = now;
                listener.sent = 1;
                listener.told = reporting->kind(kind).essence(*result);
            }
            const auto id = subscriptions->add(adaes::to_json(listener));
            if (!id.has_value()) {
                return too_many("subscriptions");
            }
            if (result.has_value()) {
                content["report"] = reporting->kind(kind).notification(*id, content, *result);
            }
            reporting->look();
            auto resp = Response::json(201, content.dump());
            resp.headers.emplace("location", self_base + path + "/" + *id);
            return resp;
        };
    // The subscription in the path, if it is the caller's; else the answer to give.
    const auto of_caller =
        [&](const Request& req, const char* kind, Response& no) -> std::optional<adaes::Listener> {
        const auto stored = subscriptions->get(req.path_params.at("id"));
        auto listener =
            stored.has_value() ? std::optional(adaes::listener_of(*stored)) : std::nullopt;
        if (!listener.has_value() || listener->kind != kind || listener->over(Clock::now())) {
            no = not_there(kSubscription);
            return std::nullopt;
        }
        if (listener->owner != req.token_sub) {
            no = forbidden("the subscription is of another caller");
            return std::nullopt;
        }
        return listener;
    };
    const auto read_and_remove = [&](const char* path, const char* kind) {
        const auto one = std::string(path) + "/{id}";
        route("GET", one, "read", [&, kind](const Request& req) {
            Response no;
            const auto listener = of_caller(req, kind, no);
            return listener.has_value() ? Response::json(200, listener->content.dump()) : no;
        });
        route("DELETE", one, "unsubscribe", [&, kind](const Request& req) {
            Response no;
            if (!of_caller(req, kind, no).has_value()) {
                return no;
            }
            return subscriptions->remove(req.path_params.at("id")) ? no_content()
                                                                   : not_there(kSubscription);
        });
    };
    const auto may_ask = [&](const Request& req) {
        return consumers.empty() || consumers.contains(req.token_sub);
    };

    // SS_ADAE_EdgeLoadAnalytics, TS 29.549 7.10.7.
    route("POST", kEdgeLoad, "edge_load", [&](const Request& req) {
        if (!may_ask(req)) {
            return forbidden("the caller is no consumer of this server");
        }
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::EdgeSub>(req, no);
        if (!body.has_value()) {
            return no;
        }
        if (const auto error = adaes::edge_error(json(*body))) {
            return wrong(*error, "MANDATORY_IE_INCORRECT");
        }
        return subscribe(req, "edge-load", kEdgeLoad, json(*body));
    });
    read_and_remove(kEdgeLoad, "edge-load");

    server.add_route(
        "POST",
        std::string(kCallback) + "/{key}",
        [&](const Request& req) {
            const auto body = json::parse(req.body, nullptr, /*allow_exceptions=*/false);
            if (!body.is_object()) {
                return problem_response(
                    400, "Bad Request", "the body is no JSON object", "INVALID_MSG_FORMAT");
            }
            try {
                if (!edge_load->reported(req.path_params.at("key"), body)) {
                    return not_there(kSubscription);
                }
            } catch (const json::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
            reporting->look();
            return no_content();
        },
        sbi_core::http2::RouteAuth::None);

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "AF"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices",
                        json::array({sbi_core::nrf::service_entry(
                            "ss-adae-el", "v1", "1.1.0", profile_ipv4, port)})}};
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const std::jthread collect([&](const std::stop_token& stop) {
        do {
            edge_load->keep_up();
        } while (sbi_core::nrf::sleep_unless_stopped(stop, period));
    });
    const std::jthread sweep([&](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            reporting->look(); // periodic reports, and what was not taken
        }
    });
    if (capif_exposer) {
        capif_exposer->start(server);
    }
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("adaes: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    reporting->stop();
    return 0;
}
