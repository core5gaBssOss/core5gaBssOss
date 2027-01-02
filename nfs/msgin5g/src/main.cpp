// nfs/msgin5g: the MSGin5G server (ADR-1107), which carries messages between applications and
// devices: to phones as SMS and to other devices through the message gateways (nfs/msggw), to
// groups, to everyone who wants a topic, and to everyone in an area. TS 23.554 V19.8.0,
// TS 29.538 V19.4.0.
//
// Generated from specs/5G_APIs-REL-19/TS29538_MSGS_ASRegistration.yaml,
// TS29538_MSGS_MSGDelivery.yaml and TS29538_MSGS_TopiclistEvent.yaml, forge.3gpp.org REL-19,
// commit bca84b6. The MSGG_* APIs of the gateways are called here.
//
// DISCLOSED, not hidden:
//   * No devices with an MSGin5G client: that is the CoAP interface of TS 24.538 (MSGin5G-1), which
//     has no OpenAPI file. So no registration of devices, and a device counts as reachable. The
//     networks of devices are a setting.
//   * TS 29.538 gives no type for what an application gets at its targetUri; it is the type in
//     which the server got it.
//   * No aggregation and no reassembly of segments (23.554 8.4, 8.5): segments go on one by one.
//     `latency`, `exGroupList` and, except for broadcasts, `priority` change nothing.
//   * It does not subscribe to topics of other servers; they can subscribe here.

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
#include "sbi_core/uri.hpp"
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
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29538_MSGG_L3GDelivery_grp.hpp" // MSGS_MSGDelivery is in this group
#include "TS29538_MSGS_ASRegistration.hpp"
#include "TS29538_MSGS_TopiclistEvent.hpp"
#include "directory.hpp"
#include "exchange.hpp"
#include "exposure_charging/exposure_charging.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "registrations.hpp"
#include "topics.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/msgin5g/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/msgin5g/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kRegistrations = "/msgs-asregistration/v1/registrations";
constexpr const char* kDelivery = "/msgs-msgdelivery/v1";
constexpr const char* kTopics = "/msgs-topiclistevent/v1";

sbi_core::http2::TlsConfig msgin5g_tls() {
    return {.cert_path = CERTS_DIR "/msgin5g/cert.pem",
            .key_path = CERTS_DIR "/msgin5g/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(msgin5g_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "msgin5g",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("msgin5g: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("msgin5g: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

// Tokens for the servers that this one calls: they are all NF type AF, which the table of
// sbi-core does not know (TS 29.510 has no NF type for them).
class Tokens {
public:
    Tokens(std::string endpoint, std::string instance_id)
        : client_(msgin5g_tls()), endpoint_(std::move(endpoint)),
          instance_id_(std::move(instance_id)) {}

    std::optional<std::string> get(const std::string& api) {
        sbi_core::OAuth2Client* one = nullptr;
        {
            const std::scoped_lock lock(mutex_);
            auto& entry = all_[api];
            if (!entry) {
                entry = std::make_unique<sbi_core::OAuth2Client>(
                    client_, endpoint_, instance_id_, api, "AF");
            }
            one = entry.get();
        }
        const auto token = one->get_bearer_token();
        if (!token) {
            spdlog::warn("msgin5g: no access token for {}: {}", api, token.error());
            return std::nullopt;
        }
        return *token;
    }

private:
    sbi_core::http2::Client client_;
    const std::string endpoint_;
    const std::string instance_id_;
    std::mutex mutex_;
    std::map<std::string, std::unique_ptr<sbi_core::OAuth2Client>> all_;
};

// "https://host:1/msgg-l3gdelivery/v1/deliver-message" -> "msgg-l3gdelivery"; nothing for the
// address of an application.
std::optional<std::string> api_of(const std::string& url) {
    const auto path = url.find('/', url.find("://") + 3);
    if (path == std::string::npos) {
        return std::nullopt;
    }
    const auto end = url.find('/', path + 1);
    const auto name = url.substr(path + 1, end - path - 1);
    return name.starts_with("msgg-") || name.starts_with("msgs-") ? std::optional(name)
                                                                  : std::nullopt;
}

msgin5g::Caller caller_of(const Request& req) {
    msgin5g::Caller out{
        .token_sub = req.token_sub,
        .certificate = {req.peer_cert_dns_names.begin(), req.peer_cert_dns_names.end()}};
    out.certificate.insert(req.peer_cert_cn);
    return out;
}

Response refuse(const msgin5g::Refusal& refusal) {
    return problem_response(
        refusal.status,
        refusal.status == 400   ? "Bad Request"
        : refusal.status == 404 ? "Not Found"
                                : "Service Unavailable",
        refusal.why,
        refusal.status == 400   ? std::optional<std::string>("MANDATORY_IE_INCORRECT")
        : refusal.status == 404 ? std::optional<std::string>("SUBSCRIPTION_NOT_FOUND")
                                : std::optional<std::string>("INSUFFICIENT_RESOURCES"));
}

Response forbidden(const std::string& why) {
    return problem_response(403, "Forbidden", why, "MODIFICATION_NOT_ALLOWED");
}

} // namespace

int main() {
    sbi_core::init_logging("msgin5g");
    sbi_core::init_tracing("msgin5g");
    const auto config = nf_config::load("msgin5g", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "MSGIN5G_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "MSGIN5G_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "MSGIN5G_NRF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "MSGIN5G_SELF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "msgin5g",
        nf_config::require<std::string>(config, "advertised_ipv4", "MSGIN5G_ADVERTISED_IPV4"),
        nrf_base);
    const auto at_least_1 = [&config](const char* name) {
        const auto value = nf_config::require<std::int64_t>(config, name);
        if (value < 1) {
            nf_config::fatal(std::string("msgin5g: ") + name + " must be at least 1");
        }
        return value;
    };
    std::atomic<std::shared_ptr<const msgin5g::Directory>> directory;
    if (auto read = msgin5g::parse_directory(config)) {
        directory = std::make_shared<const msgin5g::Directory>(*std::move(read));
    } else {
        nf_config::fatal("msgin5g: " + read.error());
    }

    auto valkey = nf_config::state_valkey(config, "MSGIN5G", "msgin5g");
    if (!valkey.has_value()) {
        nf_config::fatal("msgin5g: redis_url is needed, messages that wait are kept there");
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "MSGIN5G_STATE_NAME")
            .value_or("msgin5g"));
    sbi_core::init_metrics(metrics_bind_address);
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());

    const auto meter = sbi_core::get_meter("msgin5g");
    const auto messages_total = meter->CreateUInt64Counter(
        "msgin5g_deliveries_total", "Messages and reports, by kind of recipient and result");
    const auto requests_total = meter->CreateUInt64Counter(
        "msgin5g_requests_total", "Requests to the MSGin5G server, by operation and result");

    // TS 32.254 5.4: an application pays for its messages.
    std::unique_ptr<exposure_charging::ExposureCharging> charging;
    if (const auto wanted = exposure_charging::parse_exposure_charging(
            nf_config::require<json>(config, "exposure_charging"));
        !wanted.has_value()) {
        nf_config::fatal("msgin5g: exposure_charging: " + wanted.error());
    } else if (wanted->enabled) {
        charging = std::make_unique<exposure_charging::ExposureCharging>(
            *wanted, "msgin5g", instance_id, nrf_base, msgin5g_tls(), "/msgs-");
    }

    Tokens tokens(nrf_base + "/oauth2/token", instance_id);
    sbi_core::http2::Client client(msgin5g_tls());
    client.set_timeouts(std::chrono::seconds(3),
                        std::chrono::seconds(at_least_1("recipient_answer_seconds")));
    const auto groups_base =
        nf_config::require<std::string>(config, "seal_base_url", "MSGIN5G_SEAL_BASE_URL");

    std::optional<ue_tracking::Mailbox> lists;
    std::optional<msgin5g::Topics> topics;
    std::optional<msgin5g::Registrations> registrations;
    std::optional<msgin5g::Exchange> exchange;
    try {
        const auto most_topics = static_cast<std::size_t>(at_least_1("max_topics"));
        const std::chrono::seconds longest_subscription(at_least_1("max_subscription_seconds"));
        lists.emplace(
            *state.map("topic-lists"),
            ue_tracking::Mailbox::Settings{.most = 100,
                                           .longest = longest_subscription,
                                           .most_waiting = 2 * most_topics,
                                           .again = std::chrono::milliseconds(5000)},
            // A notification has no token (TS 33.501 13.4.1).
            [&client](const std::string&, const std::string& uri, const json& notification) {
                sbi_core::http2::ClientRequest out;
                out.method = "POST";
                out.url = uri;
                out.headers.emplace("content-type", "application/json");
                out.body = notification.dump();
                const auto resp = client.send(out);
                return resp.has_value() && resp->status < 300;
            },
            [](const std::string&, const json& news) {
                return msgin5g::Topics::notification(news);
            });
        topics.emplace(*state.map("topics"),
                       msgin5g::Topics::Settings{.most = most_topics,
                                                 .most_subscribers = static_cast<std::size_t>(
                                                     at_least_1("max_topic_subscribers")),
                                                 .longest = longest_subscription},
                       *lists);
        registrations.emplace(*state.map("registrations"),
                              static_cast<std::size_t>(at_least_1("max_registrations")),
                              std::chrono::seconds(at_least_1("max_registration_seconds")));
        exchange.emplace(
            *state.map("messages"),
            msgin5g::Exchange::Settings{
                .most = static_cast<std::size_t>(at_least_1("max_stored_messages")),
                .most_recipients = static_cast<std::size_t>(at_least_1("max_group_recipients")),
                .retry = std::chrono::seconds(at_least_1("retry_seconds")),
                .longest = std::chrono::seconds(at_least_1("max_store_seconds")),
                .workers = static_cast<std::size_t>(at_least_1("delivery_workers"))},
            msgin5g::Exchange::Peers{
                .post = [&](const std::string& url,
                            const json& body) -> tl::expected<int, std::string> {
                    sbi_core::http2::ClientRequest out;
                    out.method = "POST";
                    out.url = url;
                    out.headers.emplace("content-type", "application/json");
                    if (const auto api = api_of(url)) {
                        if (const auto token = tokens.get(*api)) {
                            out.headers.emplace("authorization", "Bearer " + *token);
                        }
                    }
                    out.body = body.dump();
                    const auto resp = client.send(out);
                    if (!resp) {
                        return tl::unexpected(resp.error());
                    }
                    // Another server answers 200 also when it cannot deliver.
                    const auto answer = json::parse(resp->body, nullptr, false);
                    if (resp->status == 200 && url.contains("/msgs-msgdelivery/") &&
                        answer.is_object() &&
                        answer.value("status", "") ==
                            sbi_gen::DeliveryStatus_MSGS_MSGDelivery::DELY_FAILED) {
                        return 404;
                    }
                    return static_cast<int>(resp->status);
                },
                .directory = [&directory] { return directory.load(); },
                .registered =
                    [&registrations](const std::string& id) {
                        return registrations->find(id, msgin5g::Clock::now());
                    },
                .group = [&](const std::string& id)
                    -> tl::expected<std::vector<std::string>, std::string> {
                    sbi_core::http2::ClientRequest out;
                    out.method = "GET";
                    out.url = groups_base + "/ss-gm/v1/group-documents?val-group-id=" +
                              sbi_core::uri::encode_query_value(id);
                    if (const auto token = tokens.get("ss-gm")) {
                        out.headers.emplace("authorization", "Bearer " + *token);
                    }
                    const auto resp = client.send(out);
                    if (!resp || resp->status != 200) {
                        spdlog::warn("msgin5g: the SEAL server does not tell a group: {}",
                                     resp ? std::to_string(resp->status) : resp.error());
                        return tl::unexpected("the groups cannot be read now");
                    }
                    std::vector<std::string> members;
                    bool found = false;
                    try {
                        for (const auto& group : json::parse(resp->body)) {
                            found = true;
                            for (const auto& one : group.value("members", json::array())) {
                                members.push_back(one.contains("valUeId")
                                                      ? one.at("valUeId").get<std::string>()
                                                      : one.at("valUserId").get<std::string>());
                            }
                        }
                    } catch (const json::exception& e) {
                        spdlog::warn("msgin5g: a group is not understood: {}", e.what());
                        return tl::unexpected("the groups cannot be read now");
                    }
                    if (!found) {
                        return tl::unexpected("there is no such group");
                    }
                    return members;
                },
                .subscribers =
                    [&topics](const std::string& topic) {
                        return topics->subscribers(topic, msgin5g::Clock::now());
                    },
                .count =
                    [&messages_total](const std::string& kind, const std::string& result) {
                        messages_total->Add(1, {{"recipient", kind}, {"result", result}});
                    }});
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("msgin5g: it cannot start: ") + e.what());
    }

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, msgin5g_tls());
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
    const auto nothing = [] {
        Response resp;
        resp.status = 204;
        return resp;
    };

    // --- MSGS_ASRegistration, TS 29.538 5.2 and 8.1 ---
    route("POST", kRegistrations, "register", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::ASRegistration>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto known = directory.load();
        const auto application = known->applications.find(body->asSvcId);
        if (application == known->applications.end() ||
            !caller_of(req).is(application->second.caller)) {
            return forbidden("this caller may not register this application");
        }
        const auto made = registrations->add(json(*body), msgin5g::Clock::now());
        if (!made) {
            return refuse(made.error());
        }
        exchange->wake(body->asSvcId); // what waits for it
        // TS 29.538 table 8.1.5.2.3-1: the result of the registration is a ProblemDetails.
        auto resp = Response::json(201,
                                   json{{"asSvcId", body->asSvcId},
                                        {"result", {{"status", 201}, {"title", "Created"}}},
                                        {"regExprTime", sbi_core::format_rfc3339(made->until)}}
                                       .dump());
        resp.headers.emplace("location", self_base + kRegistrations + "/" + made->id);
        return resp;
    });
    route("DELETE",
          std::string(kRegistrations) + "/{registrationId}",
          "deregister",
          [&](const Request& req) {
              const auto& id = req.path_params.at("registrationId");
              const auto as_svc_id = registrations->application_of(id, msgin5g::Clock::now());
              if (!as_svc_id) {
                  return problem_response(
                      404, "Not Found", "there is no such registration", "CONTEXT_NOT_FOUND");
              }
              const auto known = directory.load();
              const auto application = known->applications.find(*as_svc_id);
              if (application != known->applications.end() &&
                  !caller_of(req).is(application->second.caller)) {
                  return forbidden("this is the registration of another application");
              }
              registrations->remove(id);
              return nothing();
          });

    // --- MSGS_MSGDelivery, 5.3 and 8.2 ---
    // Whoever sends for a service ID that is at home on another server is that server.
    const auto from_server = [&directory](const json& address) {
        const auto known = directory.load();
        const auto id = address.at("addr").get<std::string>();
        const auto* network = known->applications.contains(id) ? nullptr : known->network_of(id);
        return network != nullptr && network->kind == msgin5g::Network::Kind::Server;
    };
    route("POST",
          std::string(kDelivery) + "/deliver-as-message",
          "application_message",
          [&](const Request& req) {
              Response no;
              const auto body =
                  sbi_core::http2::parse_json_body<sbi_gen::ASMessageDelivery>(req, no);
              if (!body.has_value()) {
                  return no;
              }
              const json message = *body;
              const auto known = directory.load();
              const auto& sender = body->oriAddr;
              const auto application = known->applications.find(sender.addr);
              if (sender.addrType.value != sbi_gen::AddressType::AS ||
                  application == known->applications.end() ||
                  !caller_of(req).is(application->second.caller)) {
                  return forbidden("this caller may not send for this application");
              }
              if (!registrations->find(sender.addr, msgin5g::Clock::now())) {
                  return forbidden("the application is not registered");
              }
              if (!application->second.may_send_to.contains(body->destAddr.addrType.value)) {
                  return forbidden("this application may not send to recipients of this kind");
              }
              json answer;
              const auto deliver = [&] {
                  answer = exchange->take(message, false);
                  // A message that nobody gets costs nothing.
                  return answer.value("status", "") ==
                                 sbi_gen::DeliveryStatus_MSGS_MSGDelivery::DELY_FAILED
                             ? 404
                             : 200;
              };
              if (!charging) {
                  deliver();
              } else if (auto event = exposure_charging::invocation_of(req, req.path, "/msgs-")) {
                  event->af_id = sender.addr;
                  if (!charging->on_notification(*event, deliver)) {
                      return problem_response(403,
                                              "Forbidden",
                                              "the account does not pay for this message",
                                              "REQUEST_NOT_AUTHORIZED");
                  }
              }
              return Response::json(200, answer.dump());
          });
    route("POST",
          std::string(kDelivery) + "/deliver-ue-message",
          "device_message",
          [&](const Request& req) {
              Response no;
              const auto body =
                  sbi_core::http2::parse_json_body<sbi_gen::UEMessageDelivery>(req, no);
              if (!body.has_value()) {
                  return no;
              }
              const json message = *body;
              if (!directory.load()->speaks_for(caller_of(req), message.at("oriAddr"))) {
                  return forbidden("this caller may not send for this device");
              }
              return Response::json(
                  200, exchange->take(message, from_server(message.at("oriAddr"))).dump());
          });
    route("POST", std::string(kDelivery) + "/deliver-report", "report", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::DeliveryStatusReport>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const json report = *body;
        if (!directory.load()->speaks_for(caller_of(req), report.at("oriAddr"))) {
            return forbidden("this caller may not report for this recipient");
        }
        return Response::json(
            200, exchange->take_report(report, from_server(report.at("oriAddr"))).dump());
    });

    // --- MSGS_TopiclistEvent, 5.4 and 8.3 ---
    const auto list_subscriptions = std::string(kTopics) + "/topiclist-subscriptions";
    route("POST", list_subscriptions, "subscribe_list", [&](const Request& req) {
        Response no;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::TopicListSubscription>(req, no);
        if (!body.has_value()) {
            return no;
        }
        const auto known = directory.load();
        const auto caller = caller_of(req);
        if (std::ranges::none_of(known->networks, [&](const auto& one) {
                return one.second.kind == msgin5g::Network::Kind::Server &&
                       caller.is(one.second.caller);
            })) {
            return forbidden("only other MSGin5G servers hear which topics there are");
        }
        const json wanted = *body;
        const auto id = topics->subscribe_to_list(req.token_sub, wanted, msgin5g::Clock::now());
        if (!id) {
            return refuse(id.error());
        }
        auto resp = Response::json(201, wanted.dump());
        resp.headers.emplace("location", self_base + list_subscriptions + "/" + *id);
        return resp;
    });
    route("DELETE",
          list_subscriptions + "/{subscriptionId}",
          "unsubscribe_list",
          [&](const Request& req) {
              const auto ended = lists->end(req.token_sub, req.path_params.at("subscriptionId"));
              return ended ? nothing()
                           : problem_response(ended.error().status,
                                              "Not Found",
                                              ended.error().why,
                                              "SUBSCRIPTION_NOT_FOUND");
          });
    route("POST",
          std::string(kTopics) + "/request-topic-subscription",
          "subscribe_topic",
          [&](const Request& req) {
              Response no;
              const auto body =
                  sbi_core::http2::parse_json_body<sbi_gen::TopicSubscription>(req, no);
              if (!body.has_value()) {
                  return no;
              }
              const json wanted = *body;
              if (!directory.load()->speaks_for(caller_of(req), wanted.at("oriAddr"))) {
                  return forbidden("this caller may not subscribe for this service ID");
              }
              const auto until = topics->subscribe(wanted, msgin5g::Clock::now());
              return until ? Response::json(200,
                                            json{{"subStat", "SUBSCRIBED"},
                                                 {"exprTime", sbi_core::format_rfc3339(*until)}}
                                                .dump())
                           : refuse(until.error());
          });
    route("POST",
          std::string(kTopics) + "/request-topic-unsubscription",
          "unsubscribe_topic",
          [&](const Request& req) {
              Response no;
              const auto body =
                  sbi_core::http2::parse_json_body<sbi_gen::TopicUnsubscription>(req, no);
              if (!body.has_value()) {
                  return no;
              }
              const json wanted = *body;
              if (!directory.load()->speaks_for(caller_of(req), wanted.at("oriAddr"))) {
                  return forbidden("this caller may not unsubscribe this service ID");
              }
              const auto ended = topics->unsubscribe(wanted, msgin5g::Clock::now());
              return ended ? nothing() : refuse(ended.error());
          });

    const auto live_directory = nf_config::on_change(
        {"applications", "networks", "broadcast_gateway"}, [&directory](const json& settings) {
            auto read = msgin5g::parse_directory(settings);
            if (!read) {
                throw std::runtime_error(read.error());
            }
            directory = std::make_shared<const msgin5g::Directory>(*std::move(read));
            spdlog::info("msgin5g: the applications and networks are new");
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
             {sbi_core::nrf::service_entry(
                  "msgs-asregistration", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("msgs-msgdelivery", "v1", "1.2.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "msgs-topiclistevent", "v1", "1.1.0", profile_ipv4, port)})}};
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const std::jthread sweeper([&topics](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(30))) {
            topics->sweep(msgin5g::Clock::now());
        }
    });
    spdlog::info("msgin5g: listening on https://{}:{}", bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
