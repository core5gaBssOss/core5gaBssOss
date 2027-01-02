// nfs/mbsmf: the MB-SMF (ADR-1094), the function that looks after multicast and broadcast sessions.
// It gives out their group identities (TMGI), TS 23.247 V19.3.0 7.1.1, and it makes, changes and
// ends the sessions with their quality, 7.1.1.2 to 7.1.1.7 (ADR-1095).
//
// Generated from specs/5G_APIs-REL-19/TS29532_Nmbsmf_TMGI.yaml and TS29532_Nmbsmf_MBSSession.yaml
// (TS 29.532 V19.3.0), forge.3gpp.org REL-19, commit bca84b6.
//
// DISCLOSED, not hidden: broadcast only. It starts, changes and ends broadcasts at the base
// stations through the AMF (ADR-1096), brings their data through the UPF and charges it (ADR-1097).
// No phone joins a multicast session (/contexts), so its keys are refused and the NRF is not told
// of its address. Two MB-SMFs of one network need ranges of their own: they do not share what they
// gave out.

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
#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "TS29518_Namf_MBSBroadcast.hpp"
#include "TS29532_Nmbsmf_MBSSession.hpp"
#include "TS29532_Nmbsmf_TMGI.hpp"
#include "broadcasts.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "policy_control.hpp"
#include "session_charging.hpp"
#include "sessions.hpp"
#include "tmgis.hpp"
#include "user_plane.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/mbsmf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/mbsmf/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kTmgis = "/nmbsmf-tmgi/v1/tmgi";
constexpr const char* kSessions = "/nmbsmf-mbssession/v1/mbs-sessions";

sbi_core::http2::TlsConfig mbsmf_tls() {
    return {.cert_path = CERTS_DIR "/mbsmf/cert.pem",
            .key_path = CERTS_DIR "/mbsmf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(mbsmf_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "mbsmf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("mbsmf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("mbsmf: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

mbsmf::Time now() {
    return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
}

// Throws std::runtime_error for limits that cannot be used.
mbsmf::Tmgis::Limits limits_of(const json& settings) {
    const auto positive = [&](const char* name) {
        const auto value = settings.at(name).get<std::int64_t>();
        if (value < 1) {
            throw std::runtime_error(std::string(name) + " must be at least 1");
        }
        return value;
    };
    return {.lifetime = std::chrono::seconds(positive("tmgi_lifetime_seconds")),
            .most = static_cast<std::size_t>(positive("max_tmgis")),
            .most_per_consumer = static_cast<std::size_t>(positive("max_tmgis_per_consumer"))};
}

json tai_of(const json& one) {
    return {{"plmnId", {{"mcc", one.at("mcc")}, {"mnc", one.at("mnc")}}}, {"tac", one.at("tac")}};
}

// The setting `service_areas` as array(Tai) of TS 29.571.
json areas_of(const json& setting) {
    auto out = json::array();
    for (const auto& one : setting) {
        out.push_back(tai_of(one));
    }
    return out;
}

// Throws std::runtime_error for settings that cannot be used.
mbsmf::Broadcasts::Settings broadcasting_of(const json& settings) {
    mbsmf::Broadcasts::Settings out{
        .response = std::chrono::seconds(settings.at("broadcast_response_seconds").get<int>()),
        .retry = std::chrono::seconds(settings.at("broadcast_retry_seconds").get<int>()),
        .snssai = settings.at("default_snssai"),
        .standard = {},
        .areas = areas_of(settings.at("service_areas"))};
    if (out.response.count() < 1 || out.retry.count() < 1) {
        throw std::runtime_error("broadcast_response_seconds and broadcast_retry_seconds must be "
                                 "at least 1");
    }
    const auto five_qi = settings.at("default_five_qi").get<int>();
    const auto priority = settings.at("default_priority").get<int>();
    if (five_qi < 1 || five_qi > 254 || mbs_policy::is_guaranteed(five_qi)) {
        throw std::runtime_error("default_five_qi is a 5QI without a guaranteed bit rate");
    }
    if (priority < 1 || priority > 15) {
        throw std::runtime_error("default_priority is 1 to 15");
    }
    out.standard.five_qi = static_cast<std::uint8_t>(five_qi);
    out.standard.priority = static_cast<std::uint8_t>(priority);
    static_cast<void>(out.snssai.get<sbi_gen::Snssai>());
    return out;
}

// Throws std::runtime_error for settings that cannot be used.
mbsmf::UserPlane::Settings user_plane_of(const json& settings) {
    const auto& own = settings.at("mbs_user_plane");
    mbsmf::UserPlane::Settings out{
        .standard = broadcasting_of(settings).standard,
        .check = std::chrono::seconds(own.at("check_seconds").get<int>()),
        .count = std::chrono::seconds(own.at("count_seconds").get<int>())};
    if (out.check.count() < 1 || out.count.count() < 1) {
        throw std::runtime_error("check_seconds and count_seconds must be at least 1");
    }
    return out;
}

// Throws std::runtime_error for settings that cannot be used.
mbsmf::SessionCharging::Settings charging_of(const json& settings) {
    const auto& own = settings.at("mbs_charging");
    const auto no_answer = own.at("no_answer").get<std::string>();
    mbsmf::SessionCharging::Settings out{.enabled = own.at("enabled").get<bool>(),
                                         .chf_base_url = own.at("chf_base_url").get<std::string>(),
                                         .rating_group = own.at("rating_group").get<std::int64_t>(),
                                         .default_payer =
                                             own.at("default_payer").get<std::string>(),
                                         .serve_without_answer = no_answer == "allow",
                                         .ask_at_percent = own.at("ask_at_percent").get<int>()};
    if (no_answer != "allow" && no_answer != "reject") {
        throw std::runtime_error("no_answer is allow or reject");
    }
    if (out.ask_at_percent < 1 || out.ask_at_percent > 100) {
        throw std::runtime_error("ask_at_percent is 1 to 100");
    }
    return out;
}

Response refuse(const mbsmf::Refusal& refusal) {
    return problem_response(refusal.status,
                            refusal.status == 400   ? "Bad Request"
                            : refusal.status == 403 ? "Forbidden"
                            : refusal.status == 404 ? "Not Found"
                                                    : "Internal Server Error",
                            refusal.why,
                            refusal.cause);
}

} // namespace

int main() {
    sbi_core::init_logging("mbsmf");
    sbi_core::init_tracing("mbsmf");
    const auto config = nf_config::load("mbsmf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "MBSMF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "MBSMF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MBSMF_NRF_BASE_URL");
    const auto ranges = mbsmf::parse_ranges(nf_config::require<json>(config, "tmgi_ranges"));
    if (!ranges.has_value()) {
        nf_config::fatal("mbsmf: tmgi_ranges: " + ranges.error());
    }
    const auto nid = nf_config::require<std::string>(config, "nid");
    mbsmf::Tmgis::Limits limits;
    json areas;
    try {
        limits = limits_of(config);
        areas = areas_of(nf_config::require<json>(config, "service_areas"));
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: the settings cannot be used: ") + e.what());
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "mbsmf",
        nf_config::require<std::string>(config, "advertised_ipv4", "MBSMF_ADVERTISED_IPV4"),
        nrf_base);

    auto valkey = nf_config::state_valkey(config, "MBSMF", "mbsmf");
    if (!valkey.has_value()) {
        nf_config::fatal("mbsmf: redis_url is needed, the group identities are kept there");
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "MBSMF_STATE_NAME")
            .value_or("mbsmf"));

    sbi_core::init_metrics(metrics_bind_address);
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    std::optional<mbsmf::Tmgis> tmgis;
    try {
        tmgis.emplace(*state.map("tmgis"), *ranges, limits);
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: its state cannot be read: ") + e.what());
    }
    const auto meter = sbi_core::get_meter("mbsmf");
    const auto requests_total = meter->CreateUInt64Counter(
        "mbsmf_requests_total", "Requests to the MB-SMF, by operation and result");
    const auto in_use = meter->CreateInt64ObservableGauge(
        "mbsmf_tmgis_in_use", "Group identities (TMGI) that are given out now");
    in_use->AddCallback(
        [](opentelemetry::metrics::ObserverResult result, void* of) {
            if (auto out = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&result)) {
                (*out)->Observe(
                    static_cast<std::int64_t>(static_cast<mbsmf::Tmgis*>(of)->in_use(now())));
            }
        },
        &*tmgis);

    // Sessions (ADR-1095).
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("mbsmf: ") + name + " must be at least 1");
        }
        return value;
    };
    mbsmf::Sessions::Settings session_settings{
        .most = static_cast<std::size_t>(at_least_1("max_sessions")),
        .areas = areas,
        .frequency_areas = {}};
    std::shared_ptr<mbsmf::OwnRules> own_rules;
    try {
        for (const auto& one : nf_config::require<json>(config, "frequency_selection_areas")) {
            session_settings.frequency_areas.push_back(
                {.id = one.at("fsa_id").get<std::string>(), .tai = tai_of(one)});
        }
        own_rules = std::make_shared<mbsmf::OwnRules>(mbs_policy::rules_of(config));
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: the settings cannot be used: ") + e.what());
    }
    const auto policy_control = nf_config::require<std::string>(config, "policy_control");
    if (policy_control != "pcf" && policy_control != "own") {
        nf_config::fatal("mbsmf: policy_control is pcf or own");
    }
    sbi_core::http2::Client peers(mbsmf_tls());
    sbi_core::install_default_token_source(peers.tls(), nrf_base + "/oauth2/token", instance_id);
    peers.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    const mbsmf::Send send =
        [&peers](const std::string& method, const std::string& url, const std::string& body) {
            sbi_core::http2::ClientRequest out;
            out.method = method;
            out.url = url;
            if (!body.empty()) {
                out.headers.emplace("content-type", "application/json");
                out.body = body;
            }
            auto resp = peers.send(out);
            return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
        };
    // Without tokens: TS 33.501 13.4.1.0 excludes notifications.
    sbi_core::http2::Client subscribers(mbsmf_tls());
    subscribers.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    std::optional<ue_tracking::Mailbox> news;
    std::optional<mbsmf::Sessions> sessions;
    try {
        news.emplace(
            *state.map("subscriptions"),
            ue_tracking::Mailbox::Settings{
                .most = static_cast<std::size_t>(at_least_1("max_subscriptions")),
                .longest = std::chrono::seconds(at_least_1("max_subscription_seconds")),
                .most_waiting = static_cast<std::size_t>(at_least_1("max_waiting_notifications")),
                .again = std::chrono::milliseconds(at_least_1("notification_retry_ms"))},
            [&subscribers](const std::string&, const std::string& uri, const json& notification) {
                sbi_core::http2::ClientRequest out;
                out.method = "POST";
                out.url = uri;
                out.headers.emplace("content-type", "application/json");
                out.body = notification.dump();
                const auto resp = subscribers.send(out);
                return resp.has_value() && resp->status < 300;
            },
            [](const std::string&, const json& some) { return mbsmf::status_notification(some); });
        sessions.emplace(*state.map("sessions"),
                         std::move(session_settings),
                         *tmgis,
                         policy_control == "pcf" ? mbsmf::policies_of_pcf(nrf_base, send)
                                                 : mbsmf::own_policies(own_rules),
                         *news);
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: its sessions cannot be read: ") + e.what());
    }
    // Broadcasting (ADR-1096).
    const auto self_base = "https://" + profile_ipv4 + ":" + std::to_string(port);
    std::optional<mbsmf::Broadcasts> broadcasts;
    try {
        broadcasts.emplace(
            *state.map("broadcasts"),
            broadcasting_of(config),
            *sessions,
            nrf_base,
            self_base,
            send,
            [&peers](
                const std::string& url, const json& data, const std::vector<std::uint8_t>& n2) {
                sbi_core::http2::ClientRequest out;
                out.method = "POST";
                out.url = url;
                if (n2.empty()) {
                    out.headers.emplace("content-type", "application/json");
                    out.body = data.dump();
                } else {
                    auto body = sbi_core::multipart::encode(
                        {{"application/json", std::nullopt, data.dump()},
                         {"application/vnd.3gpp.ngap", "n2", std::string(n2.begin(), n2.end())}});
                    out.headers.emplace("content-type", body.content_type_header);
                    out.body = std::move(body.body);
                }
                auto resp = peers.send(out);
                return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
            });
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: its broadcasts cannot be used: ") + e.what());
    }
    // The data of the sessions (ADR-1097).
    std::optional<mbsmf::N4mb> n4mb;
    std::optional<mbsmf::UserPlane> user_plane;
    std::optional<mbsmf::SessionCharging> charging;
    const auto charging_state = state.map("charging");
    try {
        charging.emplace(
            *charging_state,
            charging_of(config),
            instance_id,
            [&peers](const std::string& url, const std::string& body, const std::string& key) {
                sbi_core::http2::ClientRequest out;
                out.method = "POST";
                out.url = url;
                out.headers.emplace("content-type", "application/json");
                out.headers.emplace(std::string(sbi_core::headers::kRequestInfo),
                                    "idempotency-key=" + key);
                out.body = body;
                auto resp = peers.send(out);
                return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
            },
            [&user_plane](const std::string& ref) {
                return user_plane.has_value() ? user_plane->sent(ref) : std::nullopt;
            },
            [&sessions](const std::string& ref) { sessions->stop(ref, now()); });
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: mbs_charging: ") + e.what());
    }
    try {
        const auto& own = config.at("mbs_user_plane");
        const auto upf = own.at("upf_address").get<std::string>();
        const auto fixed = mbsmf::ipv4_of(upf);
        if (!upf.empty() && upf != "auto" && !fixed.has_value()) {
            throw std::runtime_error("upf_address is auto, an IPv4 address or empty");
        }
        if (!upf.empty()) {
            n4mb.emplace(
                mbsmf::N4mb::Settings{.own = mbsmf::ipv4_of(profile_ipv4).value(),
                                      .bind_address =
                                          own.at("pfcp_bind_address").get<std::string>(),
                                      .bind_port = own.at("pfcp_bind_port").get<std::uint16_t>(),
                                      .upf_port = own.at("upf_pfcp_port").get<std::uint16_t>()},
                [fixed, nrf_base, &send]() -> std::vector<mbsmf::Ipv4> {
                    if (fixed.has_value()) {
                        return {*fixed};
                    }
                    std::vector<mbsmf::Ipv4> out;
                    const auto resp = send("GET",
                                           nrf_base + "/nnrf-disc/v1/nf-instances?target-nf-type="
                                                      "UPF&requester-nf-type=MB_SMF",
                                           "");
                    const auto found = resp.has_value() && resp->status == 200
                                           ? json::parse(resp->body, nullptr, false)
                                           : json();
                    if (!found.is_object()) {
                        return out;
                    }
                    for (const auto& one : found.value("nfInstances", json::array())) {
                        const auto addresses = one.value("ipv4Addresses", json::array());
                        if (one.value("nfStatus", "REGISTERED") != "REGISTERED" ||
                            addresses.empty()) {
                            continue;
                        }
                        if (const auto at = mbsmf::ipv4_of(addresses.at(0).get<std::string>())) {
                            out.push_back(*at);
                        }
                    }
                    return out;
                });
            user_plane.emplace(
                *state.map("user-plane"),
                user_plane_of(config),
                *n4mb,
                *sessions,
                [&broadcasts](const json& tmgi) { return broadcasts->nodes(tmgi); },
                [&charging](const std::string& ref, std::uint64_t octets) {
                    spdlog::info("mbsmf: {} octets of session {} were sent", octets, ref);
                    charging->ended(ref, octets);
                });
        }
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsmf: mbs_user_plane: ") + e.what());
    }
    if (user_plane.has_value()) {
        broadcasts->on_answer([&user_plane] { user_plane->wake(); });
    }
    const auto wake = [&broadcasts, &user_plane] {
        broadcasts->wake();
        if (user_plane.has_value()) {
            user_plane->wake();
        }
    };
    const auto stations_now = meter->CreateInt64ObservableGauge(
        "mbsmf_broadcast_base_stations", "Base stations that take a broadcast of this MB-SMF now");
    stations_now->AddCallback(
        [](opentelemetry::metrics::ObserverResult result, void* of) {
            if (auto out = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&result)) {
                (*out)->Observe(static_cast<std::int64_t>(
                    static_cast<mbsmf::Broadcasts*>(of)->base_stations()));
            }
        },
        &*broadcasts);
    const auto sessions_now = meter->CreateInt64ObservableGauge(
        "mbsmf_sessions", "Multicast and broadcast sessions that there are now");
    sessions_now->AddCallback(
        [](opentelemetry::metrics::ObserverResult result, void* of) {
            if (auto out = opentelemetry::nostd::get_if<opentelemetry::nostd::shared_ptr<
                    opentelemetry::metrics::ObserverResultT<std::int64_t>>>(&result)) {
                (*out)->Observe(
                    static_cast<std::int64_t>(static_cast<mbsmf::Sessions*>(of)->count()));
            }
        },
        &*sessions);
    const std::chrono::milliseconds sweep_interval(at_least_1("sweep_interval_ms"));

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, mbsmf_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "MB_SMF",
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

    // Nmbsmf_TMGI_Allocate, TS 29.532 5.2.2.2: new ones, or a new lifetime for those it names.
    route("POST", kTmgis, "tmgi_allocate", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::TmgiAllocate>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto wanted = json(*body);
        if (wanted.contains("tmgiNumber") == wanted.contains("tmgiList")) {
            return problem_response(400,
                                    "Bad Request",
                                    "one of tmgiNumber and tmgiList is needed, and only one",
                                    wanted.contains("tmgiList") ? "OPTIONAL_IE_INCORRECT"
                                                                : "MANDATORY_IE_MISSING");
        }
        const auto given = wanted.contains("tmgiList")
                               ? tmgis->refresh(wanted.at("tmgiList"), now())
                               : tmgis->allocate(req.token_sub, *body->tmgiNumber, now());
        if (!given.has_value()) {
            return refuse(given.error());
        }
        json out{{"tmgiList", given->tmgis},
                 {"expirationTime", sbi_core::format_rfc3339(given->until)}};
        if (!nid.empty()) {
            out["nid"] = nid;
        }
        return Response::json(200, out.dump());
    });

    // Nmbsmf_TMGI_Deallocate, 5.2.2.3: those it names, or all of the caller.
    route("DELETE", kTmgis, "tmgi_deallocate", [&](const Request& req) {
        Response done;
        done.status = 204;
        const auto named = req.query_params.find("tmgi-list");
        if (named == req.query_params.end()) {
            tmgis->deallocate_all(req.token_sub, now());
            return done;
        }
        json list;
        try {
            list = json(json::parse(named->second).get<std::vector<sbi_gen::Tmgi>>());
        } catch (const json::exception& e) {
            return problem_response(
                400, "Bad Request", e.what(), "MANDATORY_QUERY_PARAM_INCORRECT");
        }
        if (list.empty()) {
            return problem_response(
                400, "Bad Request", "tmgi-list names no TMGI", "MANDATORY_QUERY_PARAM_INCORRECT");
        }
        const auto refused = tmgis->deallocate(list, now());
        return refused.has_value() ? refuse(*refused) : done;
    });

    const auto& api_root = self_base;
    const auto created = [&api_root](const std::string& path, const json& body) {
        auto resp = Response::json(201, body.dump());
        resp.headers.emplace("location", api_root + path);
        return resp;
    };
    const auto subscribed = [&](mbsmf::Sessions::Subscribed made) {
        made.subscription["mbsSessionSubscUri"] =
            api_root + kSessions + "/subscriptions/" + made.id;
        return made;
    };

    // Nmbsmf_MBSSession_StatusSubscribe and StatusUnsubscribe, TS 29.532 5.3.2.6 and 5.3.2.7.
    // Before the routes of one session: the first that fits is taken.
    route(
        "POST",
        std::string(kSessions) + "/subscriptions",
        "session_subscribe",
        [&](const Request& req) {
            Response no;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::StatusSubscribeReqData_Nmbsmf_MBSSession>(
                    req, no);
            if (!body.has_value()) {
                return no;
            }
            auto made = sessions->subscribe(req.token_sub, json(body->subscription), now());
            if (!made.has_value()) {
                return refuse(made.error());
            }
            const auto full = subscribed(*std::move(made));
            return created(std::string(kSessions) + "/subscriptions/" + full.id,
                           {{"subscription", full.subscription}});
        });
    route("PATCH",
          std::string(kSessions) + "/subscriptions/{subscriptionId}",
          "session_subscription_change",
          [&](const Request& req) {
              const auto changes = sbi_core::http2::parse_json_patch_body(req);
              if (!changes.has_value()) {
                  return changes.error();
              }
              const auto after = sessions->change_subscription(
                  req.token_sub, req.path_params.at("subscriptionId"), *changes, now());
              return after.has_value() ? Response::json(200, after->dump()) : refuse(after.error());
          });
    route("DELETE",
          std::string(kSessions) + "/subscriptions/{subscriptionId}",
          "session_unsubscribe",
          [&](const Request& req) {
              const auto done = news->end(req.token_sub, req.path_params.at("subscriptionId"));
              if (!done.has_value()) {
                  return refuse({.status = 404,
                                 .cause = "SUBSCRIPTION_NOT_FOUND",
                                 .why = "there is no such subscription"});
              }
              Response resp;
              resp.status = 204;
              return resp;
          });

    // Nmbsmf_MBSSession_Create, 5.3.2.2.
    route("POST", kSessions, "session_create", [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::CreateReqData_Nmbsmf_MBSSession>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto wanted = json(body->mbsSession);
        auto made = sessions->create(req.token_sub, wanted, now());
        if (!made.has_value()) {
            return refuse(made.error());
        }
        const auto all = sessions->all();
        if (const auto kept = all.find(made->ref); kept != all.end()) { // TS 32.279 5.2.2.2
            if (const auto refusal = charging->open(made->ref, kept->second, now())) {
                static_cast<void>(sessions->release(made->ref, now()));
                wake();
                return refuse(*refusal);
            }
        }
        if (wanted.value("ingressTunAddrReq", false)) { // 7.1.1.2 steps 14 and 15
            auto tunnel = user_plane.has_value()
                              ? user_plane->open(made->ref, now())
                              : tl::expected<json, mbsmf::Refusal>(tl::unexpected(
                                    mbsmf::Refusal{.status = 500,
                                                   .cause = "INSUFFICIENT_RESOURCES",
                                                   .why = "this MB-SMF has no user plane"}));
            if (!tunnel.has_value()) {
                static_cast<void>(sessions->release(made->ref, now()));
                wake();
                return refuse(tunnel.error());
            }
            made->session["ingressTunAddr"] = *std::move(tunnel);
        }
        if (wanted.contains("mbsSessionSubsc")) {
            auto subscription = wanted.at("mbsSessionSubsc");
            subscription["mbsSessionId"] = made->session.at("mbsSessionId");
            if (made->session.contains("areaSessionId")) {
                subscription["areaSessionId"] = made->session.at("areaSessionId");
            }
            // "and the subscription was created successfully": without it the session stays.
            if (auto one = sessions->subscribe(req.token_sub, subscription, now())) {
                made->session["mbsSessionSubsc"] = subscribed(*std::move(one)).subscription;
            }
        }
        wake();
        return created(std::string(kSessions) + "/" + made->ref, {{"mbsSession", made->session}});
    });
    // Nmbsmf_MBSSession_Update, 5.3.2.3.
    route("PATCH",
          std::string(kSessions) + "/{mbsSessionRef}",
          "session_update",
          [&](const Request& req) {
              const auto changes = sbi_core::http2::parse_json_patch_body(req);
              if (!changes.has_value()) {
                  return changes.error();
              }
              const auto smaller =
                  sessions->update(req.path_params.at("mbsSessionRef"), *changes, now());
              if (!smaller.has_value()) {
                  return refuse(smaller.error());
              }
              wake();
              if (smaller->has_value()) {
                  return Response::json(200, json{{"mbsSession", **smaller}}.dump());
              }
              Response done;
              done.status = 204;
              return done;
          });
    // Nmbsmf_MBSSession_Release, 5.3.2.4.
    route("DELETE",
          std::string(kSessions) + "/{mbsSessionRef}",
          "session_release",
          [&](const Request& req) {
              const auto no = sessions->release(req.path_params.at("mbsSessionRef"), now());
              wake();
              Response done;
              done.status = 204;
              return no.has_value() ? refuse(*no) : done;
          });

    // Namf_MBSBroadcast_ContextStatusNotify, TS 29.518 5.6.2.5.
    server.add_route(
        "POST",
        "/nmbsmf-callback/v1/broadcast-status/{unit}/{amf}",
        [&](const Request& req) {
            const auto type = req.headers.find("content-type");
            const auto news =
                mbsmf::read_parts(type == req.headers.end() ? "" : type->second, req.body);
            try {
                static_cast<void>(
                    news.value().data.get<sbi_gen::ContextStatusNotification>()); // may throw
            } catch (const std::exception& e) {
                return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
            }
            if (!broadcasts->notified(
                    req.path_params.at("unit"), req.path_params.at("amf"), *news)) {
                return problem_response(404,
                                        "Not Found",
                                        "there is no such broadcast",
                                        "RESOURCE_URI_STRUCTURE_NOT_FOUND");
            }
            wake();
            Response done;
            done.status = 204;
            return done;
        },
        // TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation (ADR-0499).
        sbi_core::http2::RouteAuth::None);

    json info{{"tmgiRangeList", mbsmf::ranges_for_nrf(*ranges, nid)}};
    if (!areas.empty()) {
        info["taiList"] = areas;
    }
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "MB_SMF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", 30},
        {"mbSmfInfo", std::move(info)},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("nmbsmf-tmgi", "v1", "1.1.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "nmbsmf-mbssession", "v1", "1.3.0", profile_ipv4, port)})}};
    const auto live_limits = nf_config::on_change(
        {"tmgi_lifetime_seconds", "max_tmgis", "max_tmgis_per_consumer"},
        [&tmgis](const json& settings) {
            tmgis->set(limits_of(settings));
            spdlog::info("mbsmf: the lifetime and the limits of group identities are new");
        });
    const auto live_rules = nf_config::on_change(
        {"mbs_qualities", "mbs_session_max_mbit_per_s"},
        [&own_rules](const json& settings) { own_rules->set(mbs_policy::rules_of(settings)); });
    const auto live_broadcasting = nf_config::on_change(
        {"broadcast_response_seconds",
         "broadcast_retry_seconds",
         "default_snssai",
         "default_five_qi",
         "default_priority"},
        [&broadcasts](const json& settings) { broadcasts->set(broadcasting_of(settings)); });
    const auto live_user_plane =
        nf_config::on_change({"mbs_user_plane", "default_five_qi", "default_priority"},
                             [&user_plane](const json& settings) {
                                 const auto now_wanted = user_plane_of(settings);
                                 if (user_plane.has_value()) {
                                     user_plane->set(now_wanted);
                                 }
                             });
    const auto live_charging =
        nf_config::on_change({"mbs_charging"}, [&charging](const json& settings) {
            charging->set(charging_of(settings));
        });
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const std::jthread sweeper([&sessions, sweep_interval](const std::stop_token& stop) {
        std::mutex mutex;
        std::condition_variable_any wake;
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, stop, sweep_interval, [] { return false; }) &&
               !stop.stop_requested()) {
            sessions->sweep(now());
        }
    });
    const std::jthread broadcaster([&broadcasts, sweep_interval](const std::stop_token& stop) {
        broadcasts->run(stop, sweep_interval);
    });
    const std::jthread charger(
        [&charging, &sessions, &wake, sweep_interval](const std::stop_token& stop) {
            std::mutex mutex;
            std::condition_variable_any waiting;
            std::unique_lock lock(mutex);
            while (!waiting.wait_for(lock, stop, sweep_interval, [] { return false; }) &&
                   !stop.stop_requested()) {
                try {
                    const auto before = sessions->count();
                    charging->step(sessions->all(), now());
                    if (sessions->count() < before) {
                        wake();
                    }
                } catch (const std::exception& e) {
                    spdlog::error("mbsmf: the charging of sessions: {}", e.what());
                }
            }
        });
    std::jthread data;
    if (user_plane.has_value()) {
        data = std::jthread([&user_plane, sweep_interval](const std::stop_token& stop) {
            user_plane->run(stop, sweep_interval);
        });
    }
    spdlog::info("mbsmf: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
