// nfs/mbsf: the MBSF (ADR-1099). A content provider plans its broadcasts here; the MBSF gives each
// one what it needs from the MB-SMF and the MBSTF when its time comes, and takes it back after it.
// TS 26.502 V19 4.3.2, 4.6 and 5.3; TS 29.580 V19 5.
//
// Generated from specs/5G_APIs-REL-19/TS29580_Nmbsf_MBSUserService.yaml and
// TS29580_Nmbsf_MBSUserDataIngestSession.yaml (TS 29.580 V19), forge.3gpp.org REL-19, commit
// bca84b6.
//
// DISCLOSED, not hidden: broadcast only, no multicast; announcements only back to the provider
// (PASSED_BACK), so no MBS AF and no announcement channel; no areas of a geographic kind, sessions
// in one multiplex, network sharing or RedCap. The MBSTF gets a session shortly before its start,
// not when it is planned.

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
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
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
#include <vector>

#include "TS29580_Nmbsf_MBSUserDataIngestSession_grp.hpp"
#include "TS29580_Nmbsf_MBSUserService.hpp"
#include "exposure_charging/exposure_charging.hpp"
#include "ingest_sessions.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/mbsf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/mbsf/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kServices = "/nmbsf-mbs-us/v1/mbs-user-services";
constexpr const char* kIngest = "/nmbsf-mbs-ud-ingest/v1";
constexpr const char* kCallbacks = "/nmbsf-callback/v1"; // named by this MBSF, TS 29.501
constexpr const char* kDescriptions = "/mbsf-session-descriptions/v1"; // not an SBI API

sbi_core::http2::TlsConfig mbsf_tls() {
    return {.cert_path = CERTS_DIR "/mbsf/cert.pem",
            .key_path = CERTS_DIR "/mbsf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(mbsf_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "mbsf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("mbsf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("mbsf: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response refuse(const mbsf::Refusal& refusal) {
    auto out = problem_response(refusal.status,
                                refusal.status == 400   ? "Bad Request"
                                : refusal.status == 403 ? "Forbidden"
                                : refusal.status == 404 ? "Not Found"
                                                        : "Internal Server Error",
                                refusal.why,
                                refusal.cause);
    if (!refusal.causes.is_null()) { // ProblemDetailsMBS
        auto body = json::parse(out.body);
        body["causes"] = refusal.causes;
        out.body = body.dump();
    }
    return out;
}

mbsf::Time now() {
    return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
}

// The one who offers `service`, from the NRF: its API root.
std::optional<std::string> find(sbi_core::http2::Client& client,
                                const std::string& nrf_base,
                                const std::string& nf_type,
                                const std::string& service) {
    sbi_core::http2::ClientRequest request;
    request.method = "GET";
    request.url = nrf_base + "/nnrf-disc/v1/nf-instances?target-nf-type=" + nf_type +
                  "&requester-nf-type=MBSF&service-names=" + service;
    const auto resp = client.send(request);
    const auto found =
        resp.has_value() && resp->status == 200 ? json::parse(resp->body, nullptr, false) : json();
    if (!found.is_object()) {
        return std::nullopt;
    }
    for (const auto& profile : found.value("nfInstances", json::array())) {
        for (const char* key : {"nfServiceList", "nfServices"}) {
            for (const auto& one : profile.value(key, json::array())) {
                if (one.value("serviceName", "") == service) {
                    if (auto root = sbi_core::nrf::service_api_root(profile, one)) {
                        return root;
                    }
                }
            }
        }
    }
    return std::nullopt;
}

mbsf::Refusal nobody(const std::string& who) {
    return {
        .status = 500, .cause = "SYSTEM_FAILURE", .why = "there is no " + who + " that answers"};
}

// The MB-SMF, the MBSTF and the CHF, as the engine sees them.
mbsf::Network network_of(sbi_core::http2::Client& client,
                         const std::string& nrf_base,
                         exposure_charging::ExposureCharging* charging) {
    using Made = mbsf::Network::Made;
    // The body of the answer and where the new resource is, or why not.
    const auto send = [&client](const std::string& method,
                                const std::string& url,
                                const json& body,
                                const std::string& who) -> tl::expected<Made, mbsf::Refusal> {
        sbi_core::http2::ClientRequest request;
        request.method = method;
        request.url = url;
        if (!body.is_null()) {
            request.headers.emplace("content-type",
                                    method == "PATCH" ? "application/json-patch+json"
                                                      : "application/json");
            request.body = body.dump();
        }
        const auto resp = client.send(request);
        if (!resp.has_value()) {
            return tl::unexpected(nobody(who));
        }
        const auto answer = json::parse(resp->body, nullptr, false);
        if (resp->status >= 300) {
            const bool why = answer.is_object();
            return tl::unexpected(mbsf::Refusal{
                .status = static_cast<int>(resp->status),
                .cause = why ? answer.value("cause", "SYSTEM_FAILURE") : "SYSTEM_FAILURE",
                .why = why ? answer.value("detail", who + " refused") : who + " refused"});
        }
        const auto at = resp->headers.find("location");
        Made out{.ref = at != resp->headers.end() ? at->second : "", .body = answer};
        if (out.ref.starts_with('/')) { // relative to the one who answered
            out.ref = url.substr(0, url.find('/', 8)) + out.ref;
        }
        return out;
    };
    const auto make =
        [&client, nrf_base, send](const std::string& type,
                                  const std::string& service,
                                  const std::string& path,
                                  const json& body,
                                  const std::string& name) -> tl::expected<Made, mbsf::Refusal> {
        const auto root = find(client, nrf_base, type, service);
        if (!root.has_value()) {
            return tl::unexpected(nobody(type));
        }
        auto made = send("POST", *root + "/" + service + "/v1/" + path, body, type);
        if (!made.has_value() || name.empty()) {
            return made;
        }
        if (made->ref.empty() || !made->body.is_object() || !made->body.contains(name)) {
            return tl::unexpected(nobody(type));
        }
        return Made{.ref = made->ref, .body = made->body.at(name)};
    };
    mbsf::Network out;
    out.tmgi = [make](const json& body) -> tl::expected<json, mbsf::Refusal> {
        const auto given = make("MB_SMF", "nmbsmf-tmgi", "tmgi", body, "");
        if (!given.has_value()) {
            return tl::unexpected(given.error());
        }
        try {
            static_cast<void>(given->body.at("tmgiList").at(0).at("plmnId"));
            static_cast<void>(given->body.at("expirationTime"));
        } catch (const json::exception&) {
            return tl::unexpected(nobody("MB_SMF"));
        }
        return given->body;
    };
    out.reserve = [make](const json& session) {
        return make(
            "MB_SMF", "nmbsmf-mbssession", "mbs-sessions", {{"mbsSession", session}}, "mbsSession");
    };
    out.distribute = [make](const json& session) {
        return make("MBSTF",
                    "nmbstf-distsession",
                    "dist-sessions",
                    {{"distSession", session}},
                    "distSession");
    };
    out.change = [send](const std::string& ref,
                        const json& changes) -> tl::expected<void, mbsf::Refusal> {
        const auto done = send("PATCH", ref, changes, "the function of the session");
        return done.has_value() ? tl::expected<void, mbsf::Refusal>{}
                                : tl::unexpected(done.error());
    };
    out.remove = [send](const std::string& ref) {
        const auto done = send("DELETE", ref, json(), "the function of the session");
        return done.has_value() || done.error().status == 404;
    };
    out.give_back = [&client, nrf_base, send](const json& tmgi) {
        const auto root = find(client, nrf_base, "MB_SMF", "nmbsmf-tmgi");
        if (!root.has_value()) {
            return false;
        }
        const auto done = send("DELETE",
                               *root + "/nmbsmf-tmgi/v1/tmgi?tmgi-list=" +
                                   sbi_core::uri::encode_query_value(json::array({tmgi}).dump()),
                               json(),
                               "MB_SMF");
        return done.has_value() || done.error().status == 404;
    };
    out.charged = [charging](const std::string& payer,
                             const std::string& id,
                             const std::function<int()>& go) {
        if (charging == nullptr) {
            go();
            return true;
        }
        exposure_charging::ApiEvent event;
        event.af_id = payer;
        event.api = "nmbsf-mbs-ud-ingest";
        event.direction = "NOTIFICATION"; // TS 32.254 has no event for a broadcast
        event.operation = "POST";
        event.resource = id;
        return charging->on_notification(event, go);
    };
    return out;
}

} // namespace

int main() {
    sbi_core::init_logging("mbsf");
    sbi_core::init_tracing("mbsf");
    const auto config = nf_config::load("mbsf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "MBSF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "MBSF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MBSF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "mbsf",
        nf_config::require<std::string>(config, "advertised_ipv4", "MBSF_ADVERTISED_IPV4"),
        nrf_base);
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("mbsf: ") + name + " must be at least 1");
        }
        return value;
    };

    auto valkey = nf_config::state_valkey(config, "MBSF", "mbsf");
    if (!valkey.has_value()) {
        nf_config::fatal("mbsf: redis_url is needed, the sessions are kept there");
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "MBSF_STATE_NAME").value_or("mbsf"));
    sbi_core::init_metrics(metrics_bind_address);
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());

    const auto group =
        mbsf::ipv4_number(nf_config::require<std::string>(config, "first_group_address"));
    const auto source = nf_config::require<std::string>(config, "source_address");
    const auto groups = at_least_1("group_addresses");
    const auto group_port = at_least_1("group_port");
    if (!group.has_value() || (*group >> 28U) != 14U || groups > 65536 ||
        ((*group + static_cast<std::uint32_t>(groups) - 1U) >> 28U) != 14U) {
        nf_config::fatal(
            "mbsf: first_group_address and group_addresses must be multicast addresses");
    }
    if (group_port > 65535 || (source != "auto" && !mbsf::ipv4_number(source).has_value())) {
        nf_config::fatal("mbsf: group_port is a UDP port, source_address auto or an IPv4 address");
    }
    const auto before = nf_config::require<std::int64_t>(config, "establish_before_seconds");
    if (before < 0 || before > 3600) {
        nf_config::fatal("mbsf: establish_before_seconds is 0 to 3600");
    }
    const auto api_root = "https://" + profile_ipv4 + ":" + std::to_string(port);

    sbi_core::http2::Client client(mbsf_tls());
    client.set_timeouts(std::chrono::seconds(3), std::chrono::seconds(10));
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    std::unique_ptr<exposure_charging::ExposureCharging> charging;
    auto charge = nf_config::require<json>(config, "broadcast_charging");
    charge.update({{"apis", json::array()},
                   {"charge", {"NOTIFICATION"}},
                   {"rating_groups", json::object()}}); // a broadcast is the only thing it charges
    if (const auto wanted = exposure_charging::parse_exposure_charging(charge);
        !wanted.has_value()) {
        nf_config::fatal("mbsf: broadcast_charging: " + wanted.error());
    } else if (wanted->enabled) {
        charging = std::make_unique<exposure_charging::ExposureCharging>(
            *wanted, "mbsf", instance_id, nrf_base, mbsf_tls(), "/nmbsf-");
    }

    // Notifications go without a token (TS 33.501 13.4.1.0).
    sbi_core::http2::Client outside(mbsf_tls());
    outside.set_timeouts(std::chrono::seconds(3), std::chrono::seconds(10));
    std::optional<ue_tracking::Mailbox> news;
    std::optional<mbsf::IngestSessions> sessions;
    try {
        news.emplace(
            *state.map("subscriptions"),
            ue_tracking::Mailbox::Settings{
                .most = static_cast<std::size_t>(at_least_1("max_subscriptions")),
                // The standard gives them no end: they go with their ingest session.
                .longest = std::chrono::hours(24 * 3650),
                .most_waiting = static_cast<std::size_t>(at_least_1("max_waiting_notifications")),
                .again = std::chrono::milliseconds(at_least_1("notification_retry_ms"))},
            [&outside](const std::string&, const std::string& uri, const json& notification) {
                sbi_core::http2::ClientRequest out;
                out.method = "POST";
                out.url = uri;
                out.headers.emplace("content-type", "application/json");
                out.body = notification.dump();
                const auto resp = outside.send(out);
                return resp.has_value() && resp->status < 300;
            },
            [](const std::string&, const json& some) { return mbsf::status_notification(some); });
        sessions.emplace(
            *state.map("services"),
            *state.map("sessions"),
            mbsf::IngestSessions::Settings{
                .most = static_cast<std::size_t>(at_least_1("max_sessions")),
                .most_parts = static_cast<std::size_t>(at_least_1("max_distributions_per_session")),
                .before = std::chrono::seconds(before),
                .again = std::chrono::seconds(at_least_1("retry_seconds")),
                .callbacks = api_root + kCallbacks,
                .descriptions = api_root + kDescriptions,
                .first_group = *group,
                .groups = static_cast<std::uint32_t>(groups),
                .source = source == "auto" ? profile_ipv4 : source,
                .port = static_cast<std::uint16_t>(group_port)},
            network_of(client, nrf_base, charging.get()),
            *news);
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("mbsf: it cannot start: ") + e.what());
    }

    const auto meter = sbi_core::get_meter("mbsf");
    const auto requests_total = meter->CreateUInt64Counter(
        "mbsf_requests_total", "Requests to the MBSF, by operation and result");
    const auto sessions_now = meter->CreateInt64ObservableGauge(
        "mbsf_ingest_sessions", "Planned and running broadcasts of content providers");
    sessions_now->AddCallback(
        [](opentelemetry::metrics::ObserverResult result, void* of) {
            opentelemetry::nostd::get<opentelemetry::nostd::shared_ptr<
                opentelemetry::metrics::ObserverResultT<std::int64_t>>>(result)
                ->Observe(static_cast<mbsf::IngestSessions*>(of)->counts().sessions);
        },
        &*sessions);
    const auto on_air = meter->CreateInt64ObservableGauge(
        "mbsf_distributions_on_air", "Distribution sessions that are on the air now");
    on_air->AddCallback(
        [](opentelemetry::metrics::ObserverResult result, void* of) {
            opentelemetry::nostd::get<opentelemetry::nostd::shared_ptr<
                opentelemetry::metrics::ObserverResultT<std::int64_t>>>(result)
                ->Observe(static_cast<mbsf::IngestSessions*>(of)->counts().on_air);
        },
        &*sessions);

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, mbsf_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "MBSF",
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
    const auto created = [&api_root](const std::string& path, const json& body) {
        auto resp = Response::json(201, body.dump());
        resp.headers.emplace("location", api_root + path);
        return resp;
    };
    const auto nothing = [] {
        Response resp;
        resp.status = 204;
        return resp;
    };
    const auto answer = [](const auto& result) {
        return result.has_value() ? Response::json(200, result->dump()) : refuse(result.error());
    };
    const auto done = [&nothing](const std::optional<mbsf::Refusal>& no) {
        return no.has_value() ? refuse(*no) : nothing();
    };
    // `before` with the merge patch of `req` in it, as T reads it; the error is the answer.
    const auto merged = [](const Request& req,
                           const json& before,
                           auto type,
                           auto check) -> tl::expected<json, Response> {
        using T = decltype(type);
        const auto at = req.headers.find("content-type");
        if (at == req.headers.end() || !at->second.starts_with("application/merge-patch+json")) {
            return tl::unexpected(problem_response(415,
                                                   "Unsupported Media Type",
                                                   "application/merge-patch+json is needed",
                                                   "UNSUPPORTED_MEDIA_TYPE"));
        }
        const auto patch = json::parse(req.body, nullptr, false);
        try {
            if (!patch.is_object()) {
                throw std::runtime_error("the body is not a JSON object");
            }
            auto after = before;
            check(patch, after);
            after.merge_patch(patch);
            return json(after.get<T>());
        } catch (const std::exception& e) {
            return tl::unexpected(
                problem_response(400, "Bad Request", e.what(), "INVALID_MSG_FORMAT"));
        }
    };
    const auto only = [](const json& patch, const std::set<std::string>& known) {
        for (const auto& [name, value] : patch.items()) {
            if (!known.contains(name)) {
                throw std::runtime_error(name + " cannot be changed");
            }
        }
    };

    // Nmbsf_MBSUserService, TS 29.580 5.2.
    const auto one_service = std::string(kServices) + "/{mbsUserServId}";
    route("GET", kServices, "service_list", [&](const Request& req) {
        return Response::json(200, sessions->services(req.token_sub).dump());
    });
    route("POST", kServices, "service_create", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::MBSUserService>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = sessions->create_service(req.token_sub, json(*body));
        return made.has_value() ? created(std::string(kServices) + "/" + made->id, made->body)
                                : refuse(made.error());
    });
    route("GET", one_service, "service_retrieve", [&](const Request& req) {
        return answer(sessions->service(req.token_sub, req.path_params.at("mbsUserServId")));
    });
    route("PUT", one_service, "service_update", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::MBSUserService>(req, no);
        return body.has_value()
                   ? answer(sessions->replace_service(
                         req.token_sub, req.path_params.at("mbsUserServId"), json(*body)))
                   : no;
    });
    route("PATCH", one_service, "service_update", [&](const Request& req) {
        const auto& id = req.path_params.at("mbsUserServId");
        const auto before = sessions->service(req.token_sub, id);
        if (!before.has_value()) {
            return refuse(before.error());
        }
        const auto after =
            merged(req, *before, sbi_gen::MBSUserService{}, [&only](const json& patch, json&) {
                only(patch,
                     {"extServiceIds",
                      "servClass",
                      "servAnnModes",
                      "servNameDescs",
                      "mainServLang"});
            });
        return after.has_value() ? answer(sessions->replace_service(req.token_sub, id, *after))
                                 : after.error();
    });
    route("DELETE", one_service, "service_delete", [&](const Request& req) {
        return done(sessions->remove_service(req.token_sub, req.path_params.at("mbsUserServId")));
    });

    // Nmbsf_MBSUserDataIngestSession, TS 29.580 5.3.
    const auto ingest = std::string(kIngest) + "/sessions";
    const auto one_ingest = ingest + "/{sessionId}";
    route("GET", ingest, "ingest_list", [&](const Request& req) {
        return Response::json(200, sessions->all(req.token_sub).dump());
    });
    route("POST", ingest, "ingest_create", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::MBSUserDataIngSession>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = sessions->create(req.token_sub, json(*body), now());
        return made.has_value() ? created(ingest + "/" + made->id, made->body)
                                : refuse(made.error());
    });
    route("GET", one_ingest, "ingest_retrieve", [&](const Request& req) {
        return answer(sessions->get(req.token_sub, req.path_params.at("sessionId")));
    });
    route("PUT", one_ingest, "ingest_update", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::MBSUserDataIngSession>(req, no);
        return body.has_value()
                   ? answer(sessions->replace(
                         req.token_sub, req.path_params.at("sessionId"), json(*body), now()))
                   : no;
    });
    route("PATCH", one_ingest, "ingest_update", [&](const Request& req) {
        const auto& id = req.path_params.at("sessionId");
        const auto before = sessions->get(req.token_sub, id);
        if (!before.has_value()) {
            return refuse(before.error());
        }
        const auto after =
            merged(req,
                   *before,
                   sbi_gen::MBSUserDataIngSession{},
                   [&only](const json& patch, json& session) {
                       only(patch, {"actPeriods", "actPeriodsRepRule", "mbsDisSessInfos"});
                       // Only one of the two may be there, and actPeriods cannot be set to null.
                       if (patch.contains("actPeriods")) {
                           session.erase("actPeriodsRepRule");
                       } else if (patch.contains("actPeriodsRepRule") &&
                                  !patch.at("actPeriodsRepRule").is_null()) {
                           session.erase("actPeriods");
                       }
                   });
        return after.has_value() ? answer(sessions->replace(req.token_sub, id, *after, now()))
                                 : after.error();
    });
    route("DELETE", one_ingest, "ingest_delete", [&](const Request& req) {
        return done(sessions->remove(req.token_sub, req.path_params.at("sessionId"), now()));
    });

    const auto subscriptions = std::string(kIngest) + "/status-subscriptions";
    const auto one_subscription = subscriptions + "/{subscriptionId}";
    route("GET", subscriptions, "subscription_list", [&](const Request& req) {
        return Response::json(200, sessions->subscriptions(req.token_sub).dump());
    });
    route("POST", subscriptions, "subscribe", [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::MBSUserDataIngStatSubsc>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto made = sessions->subscribe(req.token_sub, json(*body));
        return made.has_value() ? created(subscriptions + "/" + made->id, made->body)
                                : refuse(made.error());
    });
    route("GET", one_subscription, "subscription_retrieve", [&](const Request& req) {
        return answer(sessions->subscription(req.token_sub, req.path_params.at("subscriptionId")));
    });
    route("PUT", one_subscription, "subscription_change", [&](const Request& req) {
        Response no;
        const auto body =
            sbi_core::http2::parse_json_body<sbi_gen::MBSUserDataIngStatSubsc>(req, no);
        return body.has_value()
                   ? answer(sessions->replace_subscription(
                         req.token_sub, req.path_params.at("subscriptionId"), json(*body)))
                   : no;
    });
    route("PATCH", one_subscription, "subscription_change", [&](const Request& req) {
        const auto& id = req.path_params.at("subscriptionId");
        const auto before = sessions->subscription(req.token_sub, id);
        if (!before.has_value()) {
            return refuse(before.error());
        }
        const auto after = merged(
            req, *before, sbi_gen::MBSUserDataIngStatSubsc{}, [&only](const json& patch, json&) {
                only(patch, {"eventSubscs", "notifUri"});
            });
        return after.has_value() ? answer(sessions->replace_subscription(req.token_sub, id, *after))
                                 : after.error();
    });
    route("DELETE", one_subscription, "unsubscribe", [&](const Request& req) {
        return done(sessions->unsubscribe(req.token_sub, req.path_params.at("subscriptionId")));
    });

    // What the MBSTF and the MB-SMF tell. No token: TS 33.501 13.4.1.0. The ID in the path is one
    // that only they know.
    const auto hears = [&](const std::string& path, const char* list, auto read) {
        server.add_route(
            "POST",
            std::string(kCallbacks) + path + "/{id}",
            [&sessions, list, read, nothing](const Request& req) {
                const auto body = json::parse(req.body, nullptr, false);
                try {
                    for (const auto& one : body.at(list).at("eventReportList")) {
                        if (!read(req.path_params.at("id"), one)) {
                            return problem_response(404,
                                                    "Not Found",
                                                    "there is no such distribution session",
                                                    "RESOURCE_URI_STRUCTURE_NOT_FOUND");
                        }
                    }
                } catch (const json::exception& e) {
                    return problem_response(400, "Bad Request", e.what(), "INVALID_MSG_FORMAT");
                }
                return nothing();
            },
            sbi_core::http2::RouteAuth::None);
    };
    hears("/distributions", "reportList", [&sessions](const std::string& id, const json& one) {
        return sessions->heard(id, one.at("eventType").get<std::string>(), now());
    });
    hears("/broadcasts", "eventList", [&sessions](const std::string& id, const json& one) {
        if (one.contains("ingressTunAddrInfo")) {
            return sessions->moved(id, one.at("ingressTunAddrInfo").at("ingressTunAddr").at(0));
        }
        return sessions->heard(id, one.value("broadcastDelStatus", std::string{}), now());
    });

    // Session descriptions (SDP) for the phones, which the provider passes on.
    server.add_route(
        "GET",
        std::string(kDescriptions) + "/{name}",
        [&sessions](const Request& req) {
            const auto& name = req.path_params.at("name");
            const auto text = name.ends_with(".sdp")
                                  ? sessions->description(name.substr(0, name.size() - 4))
                                  : std::nullopt;
            if (!text.has_value()) {
                return problem_response(404,
                                        "Not Found",
                                        "there is no such session description",
                                        "RESOURCE_URI_STRUCTURE_NOT_FOUND");
            }
            Response out;
            out.status = 200;
            out.headers.emplace("content-type", "application/sdp");
            out.body = *text;
            return out;
        },
        sbi_core::http2::RouteAuth::None);

    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "MBSF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", 30},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("nmbsf-mbs-us", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "nmbsf-mbs-ud-ingest", "v1", "1.2.1", profile_ipv4, port)})}};
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& changed) {
            sbi_core::apply_common_settings(server, changed);
        });
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info("mbsf: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
