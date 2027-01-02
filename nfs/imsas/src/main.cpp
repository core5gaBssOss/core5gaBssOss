// nfs/imsas: an IMS application server that watches the data channels of calls and tells who asked
// (ADR-0920): N71 with the HSS, N92 with the NEF.
//
// It also asks the DCSF whether a call may have them (ADR-0925, control.hpp), and shows the card of
// a company on the calls of its numbers (ADR-1102, caller_cards.hpp).
//
// Stage 2: TS 23.228 V19.8.0 Annexes AC and AD. Stage 3: TS 29.175 V19.7.0, Nimsas_ImsEE,
// Nimsas_SessionEventControl and Nimsas_MediaControl, TS29175_Nimsas_{ImsEE,SessionEventControl,
// MediaControl}.yaml; as a consumer TS 29.562 V19.6.0 Nhss_imsUECM,
// TS29562_Nhss_imsUECM.yaml (specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6);
// TS 24.229 V19.7.0 5.7 on ISC. It registers with the NRF as NFType IMS_AS
// (TS29510_Nnrf_NFManagement.yaml) with the events it detects (ImsasInfo).
//
// Listening points: SIP over UDP and TCP (ISC, from the S-CSCF); an SBI server.
//
// DISCLOSED, not hidden (events.hpp, calls.hpp and control.hpp have their own lists):
//   * Data channels go between the two phones. Nimsas_ImsSessionManagement, by which an
//     application starts them, and a media function are not built.
//   * ISC runs without TLS or IPsec of its own, like Mw: requests from outside
//     `sip_trusted_networks` are refused with 403.
//   * A notification that does not arrive is sent once more, then dropped.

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
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <latch>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>

#include "TS29562_Nhss_imsUECM.hpp"
#include "api.hpp"
#include "caller_cards.hpp"
#include "calls.hpp"
#include "control.hpp"
#include "dcsf_client.hpp"
#include "events.hpp"
#include "ims_sip/endpoint.hpp"
#include "ims_sip/identity.hpp"
#include "ims_sip/trusted_networks.hpp"
#include "mf_client.hpp"
#include "nf_config/nf_config.hpp"
#include "sessions.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/imsas/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/imsas/CMakeLists.txt)"
#endif

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kDeregistrationPath = "/hss-callback/v1/as-deregistration";

http2::TlsConfig imsas_tls() {
    return http2::TlsConfig{
        .cert_path = CERTS_DIR "/imsas/cert.pem",
        .key_path = CERTS_DIR "/imsas/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

// Runs on its own std::jthread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    http2::Client http_client(imsas_tls());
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
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "imsas",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!stop.stop_requested()) {
        if (sbi_core::nrf::register_instance(http_client, reg)) {
            spdlog::info("imsas: registered with NRF");
            break;
        }
        spdlog::warn("imsas: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(
        http_client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

class EndpointSender : public imsas::Sip {
public:
    explicit EndpointSender(std::function<ims_sip::Endpoint&()> endpoint)
        : endpoint_(std::move(endpoint)) {}
    void send(Message message) override { endpoint_().send(std::move(message)); }
    void cancel(const resip::Data& branch, const resip::Tokens* reasons) override {
        endpoint_().cancel(branch, reasons);
    }

private:
    std::function<ims_sip::Endpoint&()> endpoint_;
};

ims_sip::TrustedNetworks sip_trusted_networks(const json& config) {
    try {
        return ims_sip::TrustedNetworks(
            nf_config::require<std::vector<std::string>>(config, "sip_trusted_networks"));
    } catch (const std::invalid_argument& error) {
        nf_config::fatal(std::string("imsas: sip_trusted_networks: ") + error.what());
    }
}

// N71: this IMS AS at the HSS, TS 29.562 5.2.2.2.3 and 5.2.2.4.3.
class HssRegistrations {
public:
    HssRegistrations(std::string hss_base, std::string instance, std::string callback)
        : client_(imsas_tls()), hss_base_(std::move(hss_base)), instance_(std::move(instance)),
          callback_(std::move(callback)) {}

    bool put(const std::string& impu) {
        const json body{{"imsasInstanceId", instance_},
                        {"asType", sbi_gen::AsType::MMTEL_AS},
                        {"deregCallbackUri", callback_}};
        return send("PUT", impu, body.dump(), {200, 201, 204});
    }
    // Another IMS AS may have taken the user's place: 404 is no fault.
    bool remove(const std::string& impu) { return send("DELETE", impu, "", {200, 204, 404}); }

private:
    bool send(const std::string& method,
              const std::string& impu,
              const std::string& body,
              std::array<int, 3> good) {
        const std::scoped_lock user(locks_[std::hash<std::string>{}(impu) % locks_.size()]);
        http2::ClientRequest req;
        req.method = method;
        req.url = hss_base_ + "/nhss-ims-uecm/v1/" +
                  sbi_core::uri::encode_path_segment("impu-" + impu) + "/imsas-registrations/" +
                  instance_;
        if (!body.empty()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body;
        }
        const auto resp = client_.send(req);
        if (resp.has_value() && std::ranges::find(good, resp->status) != good.end()) {
            return true;
        }
        spdlog::warn("imsas: the HSS did not take the {} of a user: {}",
                     method == "PUT" ? "registration" : "deregistration",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return false;
    }

    http2::Client client_;
    std::string hss_base_;
    std::string instance_;
    std::string callback_;
    std::array<std::mutex, 64> locks_; // one user's requests in order
};

} // namespace

int main() {
    sbi_core::init_logging("imsas");
    sbi_core::init_tracing("imsas");

    const auto config = nf_config::load("imsas", CONFIG_DIR);
    const auto port = nf_config::require<std::uint16_t>(config, "port", "IMSAS_PORT");
    const auto bind =
        nf_config::require<std::string>(config, "sbi_bind_address", "IMSAS_SBI_BIND_ADDRESS");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "IMSAS_SELF_BASE_URL");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "IMSAS_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "imsas",
        nf_config::require<std::string>(config, "advertised_ipv4", "IMSAS_ADVERTISED_IPV4"),
        nrf_base);
    const auto workers = nf_config::require<std::size_t>(config, "sip_worker_threads");
    const auto max_pending = nf_config::require<std::size_t>(config, "sip_max_pending_requests");
    if (workers == 0 || max_pending == 0) {
        nf_config::fatal("imsas: sip_worker_threads and sip_max_pending_requests must not be 0");
    }
    const auto trusted = sip_trusted_networks(config);
    const imsas::CallsConfig calls_config{
        .route_uri =
            nf_config::require<std::string>(config, "sip_route_uri", "IMSAS_SIP_ROUTE_URI"),
        .controlled =
            nf_config::require<bool>(config, "data_channel_control", "IMSAS_DATA_CHANNEL_CONTROL"),
        .max_calls = nf_config::require<std::size_t>(config, "max_calls"),
        .max_transactions = nf_config::require<std::size_t>(config, "sip_max_transactions")};
    if (!ims_sip::valid_sip_uri(calls_config.route_uri)) {
        nf_config::fatal("imsas: sip_route_uri is not a SIP URI");
    }
    const imsas::Events::Settings event_settings{
        .limits = {.max_entries = nf_config::require<std::size_t>(config, "store_max_entries"),
                   .max_per_consumer =
                       nf_config::require<std::size_t>(config, "store_max_entries_per_consumer")},
        .max_lifetime = std::chrono::seconds(
            nf_config::require<std::uint32_t>(config, "subscription_max_lifetime_seconds"))};

    sbi_core::init_metrics(nf_config::require<std::string>(
        config, "metrics_bind_address", "IMSAS_METRICS_BIND_ADDRESS"));
    auto meter = sbi_core::get_meter("imsas");
    auto calls_gauge = meter->CreateInt64UpDownCounter("imsas_calls", "Calls followed now");
    auto channel_events = meter->CreateUInt64Counter("imsas_channel_events_total",
                                                     "Data channels opened and closed, by event");
    auto notifications =
        meter->CreateUInt64Counter("imsas_notifications_total", "Event notifications, by result");
    auto registers = meter->CreateUInt64Counter("imsas_register_total",
                                                "Third-party REGISTER requests, by HSS result");
    auto decisions = meter->CreateUInt64Counter(
        "imsas_data_channel_offers_total", "Offers with data channels the DCSF saw, by result");
    auto shed = meter->CreateUInt64Counter(
        "imsas_sip_overload_total", "SIP requests answered 503: too many waiting for a worker");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("imsas: starting, nfInstanceId={}", instance_id);

    // Everything that a handler uses comes before the endpoint and the server.
    http2::Client consumer_client(imsas_tls());
    imsas::Events* events_ptr = nullptr;
    imsas::Calls* calls_ptr = nullptr;
    sbi_core::BoundedWorker notifier(10'000);
    imsas::Events events(
        event_settings,
        [&](const std::string& id, const std::string& url, const json& body) {
            const bool taken = notifier.try_post([&, id, url, text = body.dump()] {
                http2::ClientRequest req;
                req.method = "POST";
                req.url = url;
                req.headers.emplace("content-type", "application/json");
                req.body = text;
                for (int attempt = 0; attempt < 2; ++attempt) {
                    const auto resp = consumer_client.send(req);
                    if (resp.has_value() && resp->status < 300) {
                        return notifications->Add(1, {{"result", "sent"}});
                    }
                    if (resp.has_value() && resp->status == 404) { // CONTEXT_NOT_FOUND, 6.4.7.3
                        spdlog::info("imsas: {} does not know subscription {} any more", url, id);
                        events_ptr->remove(id);
                        return notifications->Add(1, {{"result", "unknown"}});
                    }
                }
                spdlog::warn("imsas: a notification to {} failed", url);
                notifications->Add(1, {{"result", "failed"}});
            });
            if (!taken) {
                notifications->Add(1, {{"result", "dropped"}});
                spdlog::warn("imsas: notification queue full, one for {} is dropped", url);
            }
        },
        [&](const std::optional<std::string>& user) { return calls_ptr->open(user); });
    events_ptr = &events;

    std::latch endpoint_ready(1);
    std::unique_ptr<ims_sip::Endpoint> endpoint;
    // Handlers use this pointer: endpoint.reset() clears the unique_ptr before the endpoint's own
    // destructor has joined the thread they run on.
    ims_sip::Endpoint* sip = nullptr;
    EndpointSender sender([&]() -> ims_sip::Endpoint& {
        endpoint_ready.wait();
        return *sip;
    });
    imsas::Calls calls(calls_config, sender, [&](const imsas::Happening& what) {
        channel_events->Add(1, {{"event", what.event}});
        events.happened(what);
    });
    calls_ptr = &calls;
    HssRegistrations hss(
        nf_config::require<std::string>(config, "hss_base_url", "IMSAS_HSS_BASE_URL"),
        instance_id,
        self_base + kDeregistrationPath);

    imsas::DcsfClient dcsf(imsas_tls(),
                           {.nrf_base = nrf_base,
                            .instance = instance_id,
                            .notification_uri = nf_config::require<std::string>(
                                config, "dcsf_notification_uri", "IMSAS_DCSF_NOTIFICATION_URI"),
                            .answer_time = std::chrono::milliseconds(
                                nf_config::require<std::uint32_t>(config, "dcsf_answer_time_ms"))});
    // A REGISTER waits for the HSS and an offer for the DCSF, so requests leave the endpoint's
    // thread.
    boost::asio::thread_pool pool(workers);
    std::atomic<std::size_t> waiting{0};
    const auto on_a_worker = [&](std::function<void()> job) {
        if (waiting.fetch_add(1) >= max_pending) {
            waiting.fetch_sub(1);
            shed->Add(1);
            return false;
        }
        boost::asio::post(pool, [&, job = std::move(job)] {
            job();
            waiting.fetch_sub(1);
        });
        return true;
    };
    imsas::Control control(
        calls,
        sender,
        [&](const std::string& user, const json& notification) {
            const bool taken = dcsf.notify(user, notification);
            decisions->Add(1, {{"result", taken ? "decided" : "refused"}});
            return taken;
        },
        on_a_worker);

    // ADR-1102: the card of a company on the calls of its numbers.
    std::optional<imsas::CallerCards> cards;
    if (nf_config::require<bool>(config, "caller_cards", "IMSAS_CALLER_CARDS")) {
        cards.emplace(
            imsas::CallerCards::Settings{
                .hss_base =
                    nf_config::require<std::string>(config, "hss_base_url", "IMSAS_HSS_BASE_URL"),
                .self_base = self_base,
                .refresh = std::chrono::seconds(
                    nf_config::require<std::uint32_t>(config, "caller_card_refresh_seconds")),
                .most = nf_config::require<std::size_t>(config, "store_max_entries"),
                .keep_callers = nf_config::require<bool>(config, "caller_cards_from_phones")},
            [&consumer_client](const std::string& method,
                               const std::string& url,
                               const std::string& body) -> std::optional<http2::ClientResponse> {
                http2::ClientRequest req;
                req.method = method;
                req.url = url;
                if (!body.empty()) {
                    req.headers.emplace("content-type", "application/json");
                    req.body = body;
                }
                auto resp = consumer_client.send(req);
                return resp.has_value() ? std::optional(std::move(*resp)) : std::nullopt;
            },
            on_a_worker,
            imsas::CallerCards::Clock::now);
    }

    // ADR-1105: applications of companies in calls.
    imsas::MfClient media(
        imsas_tls(),
        {.nrf_base = nrf_base,
         .mf_base = nf_config::require<std::string>(config, "mf_base_url", "IMSAS_MF_BASE_URL")});
    std::mutex scscf_mutex;
    std::map<std::string, resip::Uri> scscf_of; // who registered which user here
    std::optional<imsas::Sessions> sessions;
    if (calls_config.controlled) { // without the DCSF nobody decides
        sessions.emplace(
            calls,
            imsas::Sessions::Needs{
                .ask = [&](const std::string& user,
                           const json& notification) { return dcsf.notify(user, notification); },
                .mf = [&](const std::string& method,
                          const std::string& where,
                          const json& body) { return media.send(method, where, body); },
                .tell =
                    [&](const std::string& uri, const json& notification) {
                        http2::ClientRequest req;
                        req.method = "POST";
                        req.url = uri;
                        req.headers.emplace("content-type", "application/json");
                        req.body = notification.dump();
                        for (int attempt = 0; attempt < 2; ++attempt) {
                            const auto resp = consumer_client.send(req);
                            if (resp.has_value() && resp->status < 500) {
                                return notifications->Add(
                                    1, {{"result", resp->status < 300 ? "sent" : "unknown"}});
                            }
                        }
                        spdlog::warn("imsas: a notification to {} failed", uri);
                        notifications->Add(1, {{"result", "failed"}});
                    },
                .scscf = [&](const std::string& user) -> std::optional<resip::Uri> {
                    const std::scoped_lock lock(scscf_mutex);
                    const auto it = scscf_of.find(user);
                    return it == scscf_of.end() ? std::nullopt : std::optional(it->second);
                },
                .later = on_a_worker},
            nf_config::require<std::size_t>(config, "max_network_sessions"));
    }

    boost::asio::io_context ioc;
    http2::Server server(ioc, bind, port, imsas_tls());
    server.set_authorizer(std::make_shared<const http2::Authorizer>(
        http2::AuthorizerConfig{
            .required =
                nf_config::optional<bool>(config, "oauth2_required", "IMSAS_OAUTH2_REQUIRED")
                    .value_or(true),
            .nf_type = "IMS_AS",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    imsas::add_event_routes(server, events, self_base);
    imsas::add_control_routes(server, control, sessions ? &*sessions : nullptr);
    if (sessions) {
        imsas::add_session_routes(server, *sessions, self_base);
    }
    if (cards) {
        imsas::add_card_routes(server, *cards);
    }
    // Nhss_imsUECM ImsasDeregistrationNotification (5.2.2.3.3): another IMS AS serves the user now.
    // Its calls here go on. A notification has no token (TS 33.501 13.4.1.0); mutual TLS
    // authenticates the HSS.
    server.add_route(
        "POST",
        kDeregistrationPath,
        [](const http2::Request& req) {
            http2::Response response;
            const auto data = http2::parse_json_body<sbi_gen::AsDeregistrationData>(req, response);
            if (data) {
                spdlog::info("imsas: the HSS ended a user's registration here: {}",
                             data->asDeregReason.value);
                response.status = 204;
            }
            return response;
        },
        http2::RouteAuth::None);

    const auto third_party_register = [&](const resip::SipMessage& m) {
        const auto impu = ims_sip::public_identity(m.header(resip::h_To).uri());
        const bool leaves = m.exists(resip::h_Expires) && m.header(resip::h_Expires).value() == 0;
        // The user is registered whatever the HSS says to us.
        sip->send(ims_sip::make_answer(m, impu.empty() ? 400 : 200));
        if (!impu.empty()) {
            const bool done = leaves ? hss.remove(impu) : hss.put(impu);
            registers->Add(1, {{"result", done ? "taken" : "failed"}});
            {
                // TS 24.229 5.4.1.7: the Contact of a third-party REGISTER is the S-CSCF.
                const std::scoped_lock lock(scscf_mutex);
                if (leaves) {
                    scscf_of.erase(impu);
                } else if (m.exists(resip::h_Contacts) && !m.header(resip::h_Contacts).empty() &&
                           (scscf_of.contains(impu) || scscf_of.size() < calls_config.max_calls)) {
                    scscf_of.insert_or_assign(impu, m.header(resip::h_Contacts).front().uri());
                }
            }
            if (cards && !leaves) {
                cards->read(impu);
            }
        }
    };
    const auto on_message = [&](std::unique_ptr<resip::SipMessage> message) {
        endpoint_ready.wait();
        if (message->isResponse()) {
            calls.response(*message);
            return;
        }
        if (!trusted.sent(*message)) {
            if (message->method() != resip::ACK) {
                spdlog::warn("imsas: SIP request from outside sip_trusted_networks refused");
                sip->send(ims_sip::make_answer(*message, 403));
            }
            return;
        }
        if (message->method() != resip::REGISTER) {
            if (cards) {
                try {
                    cards->apply(*message);
                } catch (const resip::BaseException& error) {
                    spdlog::warn("imsas: a call goes on as it came: {}",
                                 error.getMessage().c_str());
                }
            }
            return calls_config.controlled ? control.request(std::move(message))
                                           : calls.request(std::move(message));
        }
        const auto request = std::shared_ptr(std::move(message));
        const bool room = on_a_worker([&, request] {
            try {
                third_party_register(*request);
            } catch (const std::exception& error) {
                spdlog::warn("imsas: REGISTER not understood: {}", error.what());
                sip->send(ims_sip::make_answer(*request, 400));
            }
        });
        if (!room) {
            sip->send(ims_sip::make_answer(*request, 503));
        }
    };
    endpoint = std::make_unique<ims_sip::Endpoint>(
        ims_sip::EndpointConfig{
            .name = "imsas-isc",
            .address = nf_config::require<std::string>(
                config, "sip_bind_address", "IMSAS_SIP_BIND_ADDRESS"),
            .port = nf_config::require<std::uint16_t>(config, "sip_port", "IMSAS_SIP_PORT")},
        on_message);
    sip = endpoint.get();
    endpoint_ready.count_down();

    std::jthread clock([&](const std::stop_token& stop) {
        std::int64_t shown_calls = 0;
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            calls.tick();
            events.tick();
            if (sessions) {
                sessions->tick();
            }
            if (const auto now = static_cast<std::int64_t>(calls.size()); now != shown_calls) {
                calls_gauge->Add(now - shown_calls);
                shown_calls = now;
            }
        }
    });

    auto services =
        json::array({sbi_core::nrf::service_entry("nimsas-ee", "v1", "1.0.1", profile_ipv4, port),
                     sbi_core::nrf::service_entry("nimsas-mc", "v1", "1.1.2", profile_ipv4, port)});
    if (cards) {
        services.push_back(
            sbi_core::nrf::service_entry("nimsas-ipp", "v1", "1.0.0", profile_ipv4, port));
    }
    if (sessions) {
        services.push_back(
            sbi_core::nrf::service_entry("nimsas-ism", "v1", "1.0.1", profile_ipv4, port));
    }
    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "IMS_AS"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"imsasInfo", {{"imsEventList", imsas::supported_events()}}},
                       {"nfServices", services}};
    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("imsas: SIP ready on {}, listening on https://{}:{} (TLS 1.3 + mTLS)",
                 calls_config.route_uri,
                 bind,
                 port);
    sbi_core::run_multi_threaded(ioc);
    nrf_lifecycle.request_stop();
    clock.request_stop();
    pool.stop();
    pool.join();
    clock.join();
    endpoint.reset();
    return 0;
}
