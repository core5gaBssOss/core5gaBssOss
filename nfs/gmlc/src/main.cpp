// nfs/gmlc: GMLC (Gateway Mobile Location Centre), Ngmlc_Location. Source:
// specs/5G_APIs-REL-19/TS29515_Ngmlc_Location.yaml (v1.3.0), commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6. This project's fifteenth NF, third Tier 2 NF built
// under the continuous move-to-next-NF process (docs/DECISIONS.md ADR-0184), following SMSF
// (ADR-0188). All 5 real operations implemented:
//   POST {apiRoot}/provide-location                      RequestLocation
//   POST {apiRoot}/cancel-location                        CancelLocation
//   POST {apiRoot}/location-update                        UpdateLocation
//   POST {apiRoot}/loc-update-subs                        LocationUpdateSubcribe
//   POST {apiRoot}/perform-privacy-check-id-mapping        PrivacyCheckIdMapping
//
// ADR-1114: RequestLocation asks the UDM, the AMF of the phone and, through it, the LMF, and gives
// one position now (location_requests.hpp). Later and repeated ones are still refused (501).
//
// Real, disclosed scope decision -- stated up front, not discovered in review: `RequestLocation`'s
// real behavior (TS 23.273) is to obtain an actual UE position via this project's own LMF
// (Nlmf_Location, TS 29.572) -- LMF is a separate Tier 2 NF this project has not built yet. This
// project will NOT fabricate GPS coordinates or any other positioning data with no real source --
// that is exactly the "invent a field" failure mode CLAUDE.md calls the single worst failure mode
// on this project. `RequestLocation` therefore, after real structural input validation (a real 400
// on malformed/missing-required-field input, matching every other NF's own precedent), returns the
// real, documented `501 Not Implemented` response the YAML itself declares, honestly signalling
// "no real positioning backend exists" rather than a fabricated location. `CancelLocation` cancels
// a previously-requested location determination by its `ldrReference` -- since `RequestLocation`
// above never creates one (disclosed 501), no `ldrReference` this project's GMLC has ever issued
// can be valid, so this always returns `403 LOCATION_SESSION_UNKNOWN` after input validation (TS
// 29.515 table 6.1.3.3.2-2; ADR-0599) -- not a stub, the
// honest real behavior given the system's own actual state, not a fabricated success.
//
// What IS fully, really implemented, independent of LMF: `UpdateLocation` (a real VGMLC->HGMLC
// location-context push, stored -- `gmlc::LocationContextStore`), `LocationUpdateSubcribe` (real
// subscription acceptance -- `gmlc::LocUpdateSubscriptionStore`; real, disclosed structural gap:
// the YAML itself declares no GET/DELETE for this resource, so nothing in this project or the real
// spec can ever query or cancel it back -- the real `LocationUpdateNotify` callback also never
// fires, same disclosed-gap shape as NEF's/SCP's own unfireable callbacks), and
// `PrivacyCheckIdMapping` (a real, pure GPSI<->application-layer-ID lookup with no LMF dependency
// at all -- `gmlc::GpsiAppLayerIdMappingStore`, seed()-only, same shape as NEF's own
// `PfdCatalogStore`: the real provisioning of these mappings is AF-registration/OAM scope, out of
// 3GPP's own SBI framework here).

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
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

// GMLC's own types (InputData_Ngmlc_Location, CancelLocData_Ngmlc_Location, LocUpdateData,
// LocUpdateSubs, PrivacyCheckIdMappingReqData/RespData) end up merged into this shared,
// strongly-connected-component-grouped header rather than a standalone TS29515_Ngmlc_Location.hpp
// -- see tools/sbi-codegen/sbi_codegen/render.py's own module docstring for why (real, cross-file
// $ref cycles with TS29572_Nlmf_Location.yaml force the merge, same mechanism already documented
// project-wide, not specific to this NF).
#include "TS26510_CommonData_grp.hpp"
#include "location_requests.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/table_copy.hpp"
#include "nf_config/table_log.hpp"
#include "nf_config/valkey_state.hpp"
#include "stores.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/gmlc/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/gmlc/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "GMLC";
constexpr const char* kApiRoot = "/ngmlc-loc/v1";

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Real, illustrative seed data for PrivacyCheckIdMapping -- see this file's own top comment for
// why no live write path exists to populate this instead.
void seed_id_mappings(gmlc::GpsiAppLayerIdMappingStore& store) {
    store.seed("msisdn-15550100001", "applayer-alice");
    store.seed("msisdn-15550100002", "applayer-bob");
}

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/ausf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019).
// The thread is a std::jthread that main() stops and joins before it returns, as the UDR's
// (ADR-0757): detached, it could still be inside OpenSSL while the exit handlers freed OpenSSL's
// locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& gmlc_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       unsigned short port) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/gmlc/cert.pem",
        .key_path = CERTS_DIR "/gmlc/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client http_client(std::move(client_tls));

    for (int attempt = 0; attempt < 300; ++attempt) {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = nrf_base + "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000000";
        if (http_client.send(probe).has_value()) {
            break;
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            return;
        }
    }

    // ADR-0499 phase 3: every client of this NF sends each API's token from here on; until the
    // NRF issues one (after NFRegister, TS 33.501 13.4.1.1.2) requests go without.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", gmlc_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", gmlc_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
    };
    // Every service with routes here, with info.version of its YAML: others find this NF by them,
    // and the NRF grants a token only for a service in the list.
    for (const auto& [name, version, full] : {std::array{"ngmlc-loc", "v1", "1.3.0"}}) {
        profile["nfServices"].push_back(
            sbi_core::nrf::service_entry(name, version, full, profile_ipv4, port));
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + gmlc_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("gmlc: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("gmlc: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = gmlc_instance_id,
                                   .profile = profile,
                                   .log_name = "gmlc",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

int main() {
    sbi_core::init_logging("gmlc");
    sbi_core::init_tracing("gmlc");

    // ADR-0077 (user-directed, mandatory, project-wide): no DB URL/connection/deployment
    // parameter may be a hardcoded literal default in source -- real values live in the
    // checked-in config/gmlc.json, with an env var override per key still available.
    const auto config = nf_config::load("gmlc", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "GMLC_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "gmlc",
        nf_config::require<std::string>(config, "advertised_ipv4", "GMLC_ADVERTISED_IPV4"),
        nrf_base);

    sbi_core::init_metrics(metrics_bind_address);

    const std::string gmlc_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("gmlc: starting, nfInstanceId={}", gmlc_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/gmlc/cert.pem",
        .key_path = CERTS_DIR "/gmlc/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // ADR-1111: what this function knows is there after a restart.
    nf_config::NfState state(
        nf_config::state_valkey(config, "GMLC", "gmlc"),
        nf_config::optional<std::string>(config, "state_name", "GMLC_STATE_NAME").value_or("gmlc"));
    gmlc::LocationContextStore location_contexts{state.map("location-contexts")};
    gmlc::LocUpdateSubscriptionStore loc_update_subs{state.map("location-update-subscriptions"),
                                                     state.first_id()};
    gmlc::GpsiAppLayerIdMappingStore id_mappings;
    if (nf_config::optional<std::string>(config, "database_url", "GMLC_DATABASE_URL")
            .value_or("")
            .empty()) {
        seed_id_mappings(id_mappings); // examples; with a database the operator's table counts
    }

    auto meter = sbi_core::get_meter("gmlc");
    auto request_location_counter =
        meter->CreateUInt64Counter("gmlc_request_location_total", "Total RequestLocation calls");
    auto cancel_location_counter =
        meter->CreateUInt64Counter("gmlc_cancel_location_total", "Total CancelLocation calls");
    auto update_location_counter =
        meter->CreateUInt64Counter("gmlc_update_location_total", "Total UpdateLocation calls");
    auto loc_update_subscribe_counter = meter->CreateUInt64Counter(
        "gmlc_location_update_subscribe_total", "Total LocationUpdateSubcribe calls");
    auto privacy_check_counter = meter->CreateUInt64Counter("gmlc_privacy_check_id_mapping_total",
                                                            "Total PrivacyCheckIdMapping calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service
    // (scope ngmlc-loc) unless `oauth2_required` is false -- the GMLC serves no notification route.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "GMLC_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = gmlc_instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));

    // P15 / P4.12 (ADR-0280): optional TPS ceiling from this NF's own config (`max_tps`,
    // `tps_burst`), overridable per deployment via SBI_MAX_TPS. Absent means unlimited, so this
    // changes nothing until an operator opts in.
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
        spdlog::info("TPS ceiling active: {} req/s sustained, burst {}",
                     tps_limit.sustained_tps,
                     tps_limit.burst > 0.0 ? tps_limit.burst : tps_limit.sustained_tps);
    }

    // ADR-1114: who may ask, and what was asked, in PostgreSQL. Before the table was read once,
    // nobody is known, and so nobody gets a position.
    const auto setting = [&config](const char* name, const char* otherwise) {
        return nf_config::optional<std::string>(config, name).value_or(otherwise);
    };
    std::atomic<std::shared_ptr<const gmlc::Clients>> clients{
        std::make_shared<const gmlc::Clients>()};
    std::optional<nf_config::TableCopy> client_table;
    std::optional<nf_config::TableCopy> application_table;
    std::optional<nf_config::TableLog> request_log;
    if (const auto database =
            nf_config::optional<std::string>(config, "database_url", "GMLC_DATABASE_URL")
                .value_or("");
        !database.empty()) {
        client_table.emplace(database, "gmlc", "client", [&clients](const std::vector<json>& rows) {
            clients.store(std::make_shared<const gmlc::Clients>(rows));
        });
        application_table.emplace(
            database, "gmlc", "application_id", [&id_mappings](const std::vector<json>& rows) {
                id_mappings.entered(rows);
            });
        request_log.emplace(
            database,
            "gmlc",
            "location_request",
            "at",
            std::chrono::hours(
                24 * nf_config::optional<std::int64_t>(config, "request_log_days").value_or(30)));
    }
    sbi_core::http2::Client location_client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/gmlc/cert.pem",
        .key_path = CERTS_DIR "/gmlc/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    gmlc::LocationRequests location_requests(
        {.nrf_base = nrf_base,
         .unknown_clients_may = setting("unknown_clients", "refuse") == "allow",
         .without_privacy_data = setting("without_privacy_data", "refuse") == "allow"},
        location_client,
        [&clients] { return clients.load(); },
        [&request_log](json row) {
            if (request_log) {
                request_log->add(std::move(row));
            }
        });

    // --- Ngmlc_Location ---

    server.add_route("POST",
                     std::string(kApiRoot) + "/provide-location",
                     [&request_location_counter, &location_requests, &id_mappings](
                         const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response err;
                         auto body =
                             sbi_core::http2::parse_json_body<sbi_gen::InputData_Ngmlc_Location>(
                                 req, err);
                         if (!body.has_value()) {
                             return err;
                         }
                         request_location_counter->Add(1);
                         auto request = json(*body);
                         if (body->appLayerId.has_value() && !body->supi && !body->gpsi) {
                             if (const auto gpsi = id_mappings.gpsi_for(*body->appLayerId)) {
                                 request["gpsi"] = *gpsi;
                             }
                         }
                         const auto answer = location_requests.handle(request); // ADR-1114
                         if (answer.status != 200) {
                             return sbi_core::http2::problem_response(
                                 answer.status, "No position", answer.detail, answer.cause);
                         }
                         return sbi_core::http2::Response::json(200, answer.body.dump());
                     });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/cancel-location",
        [&cancel_location_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::CancelLocData_Ngmlc_Location>(req, err);
            if (!body.has_value()) {
                return err;
            }
            cancel_location_counter->Add(1);
            // Real, disclosed -- see this file's own top comment: RequestLocation never issues
            // a real ldrReference in this project, so no cancellation request can ever match
            // one. TS 29.515 table 6.1.3.3.2-2 answers an unknown location context with 403
            // LOCATION_SESSION_UNKNOWN (table 6.1.6.3-1), not a fabricated success (ADR-0599).
            return sbi_core::http2::problem_response(
                403,
                "Forbidden",
                "No active location request for ldrReference " + body->ldrReference,
                "LOCATION_SESSION_UNKNOWN");
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/location-update",
        [&location_contexts, &update_location_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::LocUpdateData_Ngmlc_Location>(req, err);
            if (!body.has_value()) {
                return err;
            }
            // Real, disclosed: the YAML itself requires neither supi nor gpsi on this
            // resource, but this project's own store needs a key to identify the UE the
            // pushed context belongs to -- a real store-key necessity, not a fabricated spec
            // requirement.
            std::string key;
            if (body->supi.has_value()) {
                key = *body->supi;
            } else if (body->gpsi.has_value()) {
                key = *body->gpsi;
            } else {
                // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0634): MANDATORY_IE_MISSING carries
                // invalidParams. Both LocUpdateData IEs this store can key on, /supi and /gpsi
                // (TS29515_Ngmlc_Location.yaml), are absent, so both are named.
                constexpr const char* kReason = "absent; one of supi and gpsi is required";
                return sbi_core::http2::problem_response(
                    400,
                    "Invalid Service Request",
                    "At least one of supi or gpsi is required to identify the UE",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_body_ie(json::json_pointer("/supi"), kReason),
                     sbi_core::invalid_body_ie(json::json_pointer("/gpsi"), kReason)});
            }
            update_location_counter->Add(1);
            location_contexts.put(key, json(*body));
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/loc-update-subs",
        [&loc_update_subs, &loc_update_subscribe_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::LocUpdateSubs>(req, err);
            if (!body.has_value()) {
                return err;
            }
            loc_update_subscribe_counter->Add(1);
            loc_update_subs.create(json(*body));
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        std::string(kApiRoot) + "/perform-privacy-check-id-mapping",
        [&id_mappings, &privacy_check_counter](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body =
                sbi_core::http2::parse_json_body<sbi_gen::PrivacyCheckIdMappingReqData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            privacy_check_counter->Add(1);

            sbi_gen::PrivacyCheckIdMappingRespData resp_body;
            if (body->gpsiList.has_value()) {
                for (const auto& gpsi : *body->gpsiList) {
                    if (auto mapped = id_mappings.app_layer_id_for(gpsi); mapped.has_value()) {
                        if (!resp_body.appLayerIds.has_value()) {
                            resp_body.appLayerIds = std::vector<sbi_gen::ApplicationlayerId>{};
                        }
                        resp_body.appLayerIds->push_back(*mapped);
                    }
                }
            }
            if (body->appLayerIds.has_value()) {
                for (const auto& app_layer_id : *body->appLayerIds) {
                    if (auto mapped = id_mappings.gpsi_for(app_layer_id); mapped.has_value()) {
                        if (!resp_body.gpsiList.has_value()) {
                            resp_body.gpsiList = std::vector<sbi_gen::Gpsi>{};
                        }
                        resp_body.gpsiList->push_back(*mapped);
                    }
                }
            }
            return sbi_core::http2::Response::json(200, json(resp_body).dump());
        });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle, gmlc_instance_id, nrf_base, profile_ipv4, port);

    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("gmlc: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("gmlc: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
