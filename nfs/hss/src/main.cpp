// nfs/hss: HSS -- the UDM-HSS interworking services, increment 1 (ADR-0796, track ADR-0545).
//
// Stage 2: TS 23.632 V19.2.0 (specs/3gpp/TS_23.632_j20.txt) clauses 4.1-4.5 (direct UDM-HSS
// interworking, HSS discovery and selection). Stage 3: TS 29.563 V19.4.0
// (specs/3gpp/TS_29.563_j40.txt) and TS29563_Nhss_{UEAU,SDM,UECM,EE,PP}.yaml (specs/5G_APIs-REL-19,
// forge.3gpp.org REL-19, commit bca84b6), DTOs generated into sbi_gen. API roots and operations:
//
//   {apiRoot}/nhss-ueau/v1  POST /generate-av                          Get (5.2.2.2): a fresh
//                           5G HE AKA or EAP-AKA' vector, with SQN resynchronisation
//   {apiRoot}/nhss-sdm/v1   GET  /{ueId}/ue-context-in-pgw-data         Get (5.3.2.2)
//                           POST /{ueId}/subscriptions                  Subscribe (5.3.2.3)
//                           DELETE, PATCH /{ueId}/subscriptions/{id}    Unsubscribe, Modify
//   {apiRoot}/nhss-uecm/v1  POST /deregister-sn                         SnDeregistration (5.4.2.2)
//                           POST /imei-update                           IMEI Update (5.4.2.3)
//                           POST /roaming-status-update                 Roaming Status Update
//   {apiRoot}/nhss-ee/v1    POST /{ueId}/ee-subscriptions               Subscribe (5.5.2.2)
//                           DELETE, PATCH /{ueId}/ee-subscriptions/{id} Unsubscribe, Modify
//   {apiRoot}/nhss-pp/v1    PUT, DELETE, GET /{ueId}/pp-data-store/{afInstanceId}  (5.6.2)
//
// The IMS services of TS 29.562 for the CSCFs (ADR-0819) are in ims_api.hpp, those for the GBA BSF
// (ADR-0911) in gba_api.hpp.
//
// The HSS registers with the NRF as NFType HSS with its HssInfo (groupId, imsiRanges), so the UDM
// can discover it by IMSI or HSS Group ID (TS 23.632 4.5).
//
// DISCLOSED, not hidden:
//   * No S6a/S6d/Gr/D (Diameter, MAP) interface toward an MME, SGSN or MSC/VLR, and no Ud toward an
//     EPS UDR. The EPC subscriber data -- K/OPc/AMF/SQN, UeContextInPgwData, the registered serving
//     nodes, the IMEI(SV) and the MTC providers allowed to provision -- is configuration
//     (config/hss.json "subscribers"), held in memory (hss_store.hpp: not persisted, one replica).
//   * SnDeregistration deletes the stored serving-node registrations the TS 29.563 5.4.2.2.2 table
//     names and logs them; the Cancel Location toward the MME/SGSN/VLR is not sent.
//   * Nhss_SDM Notification (5.3.2.5) is never sent: only S6a/S5 updates change UeContextInPgwData
//     in an HSS, and this one has neither. Subscriptions are stored, modified and deleted; an
//     immediateReport is answered with the current data. `expires` is stored as given, not
//     enforced.
//   * Nhss_EE: every monitoring event type of TS29563_Nhss_EE.yaml is detected by the MME/SGSN, so
//     a monitoring configuration is answered 501 UNSUPPORTED_MONITORING_EVENT_TYPE (TS 29.563
//     5.5.2.2.2 step 2e). A subscription with no monitoring configuration is stored; a PATCH that
//     adds one is refused 403 MODIFICATION_NOT_ALLOWED (5.5.2.5.2 step 2c). No Notify is sent.
//   * Nhss_PP: entries are stored for an IMSI this HSS holds, an External Group ID or anyUE; an
//     MSISDN or External Identifier cannot be resolved here (404 USER_NOT_FOUND). The MME is not
//     told about changed communication characteristics (the NOTE of 5.6.2.2.1.1).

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
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/store_quota.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <regex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "TS29562_Nhss_imsSDM.hpp"
#include "TS29563_Nhss_EE.hpp"
#include "TS29563_Nhss_PP.hpp"
#include "TS29563_Nhss_SDM.hpp"
#include "TS29563_Nhss_UEAU.hpp"
#include "TS29563_Nhss_UECM.hpp"
#include "aka_crypto/hex.hpp"
#include "av.hpp"
#include "gba_api.hpp"
#include "hss_store.hpp"
#include "ims_api.hpp"
#include "ims_events.hpp"
#include "ims_repository.hpp"
#include "ims_store.hpp"
#include "nf_config/nf_config.hpp"

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/hss/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/hss/CMakeLists.txt)"
#endif

constexpr const char* kUeauRoot = "/nhss-ueau/v1";
constexpr const char* kSdmRoot = "/nhss-sdm/v1";
constexpr const char* kUecmRoot = "/nhss-uecm/v1";
constexpr const char* kEeRoot = "/nhss-ee/v1";
constexpr const char* kPpRoot = "/nhss-pp/v1";
// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

http2::TlsConfig hss_tls() {
    return http2::TlsConfig{
        .cert_path = CERTS_DIR "/hss/cert.pem",
        .key_path = CERTS_DIR "/hss/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
}

http2::Response no_content() {
    http2::Response r;
    r.status = 204;
    return r;
}

http2::Response problem(int status,
                        const std::string& title,
                        const std::string& detail,
                        std::optional<std::string> cause) {
    return http2::problem_response(status, title, detail, std::move(cause));
}

// TS 29.500 Table 5.2.7.2-1 NOTE 1: MANDATORY_IE_INCORRECT names the IE (ADR-0607).
http2::Response body_ie_incorrect(const std::string& pointer, const std::string& reason) {
    return http2::problem_response(
        400,
        "Bad Request",
        pointer + ": " + reason,
        "MANDATORY_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), reason)});
}

http2::Response path_ie_incorrect(const std::string& name, const std::string& reason) {
    return http2::problem_response(400,
                                   "Bad Request",
                                   "{" + name + "}: " + reason,
                                   "MANDATORY_IE_INCORRECT",
                                   {sbi_core::invalid_path_variable(name, reason)});
}

http2::Response user_not_found(const std::string& who) {
    return problem(404, "Not Found", "no subscriber " + who + " in this HSS", "USER_NOT_FOUND");
}

http2::Response store_full(const std::string& what) {
    return problem(500,
                   "Internal Server Error",
                   what + ": this HSS's store limit is reached",
                   "INSUFFICIENT_RESOURCES");
}

// TS29563_Nhss_UECM.yaml / _UEAU.yaml: the body's imsi is '^[0-9]{5,15}$'.
bool imsi_digits(const std::string& s) {
    static const std::regex kImsi("^[0-9]{5,15}$");
    return std::regex_match(s, kImsi);
}

// The SDM and EE {ueId}: '^(imsi-[0-9]{5,15})$'. Returns the digits.
std::optional<std::string> imsi_of_ue_id(const std::string& ue_id) {
    static const std::regex kUeId("^imsi-([0-9]{5,15})$");
    std::smatch m;
    if (!std::regex_match(ue_id, m, kUeId)) {
        return std::nullopt;
    }
    return m[1].str();
}

template <typename T> std::optional<T> parse(const http2::Request& req, http2::Response& err) {
    return http2::parse_json_body<T>(req, err);
}

json registration_profile(const std::string& instance_id,
                          const std::string& profile_ipv4,
                          int heartbeat_seconds,
                          const json& hss_info) {
    // TS 29.510 NFService: one per API this HSS serves, at the version of its YAML (info.version).
    const auto service = [](const char* name, const char* full_version) {
        return json{
            {"serviceInstanceId", name},
            {"serviceName", name},
            {"versions",
             json::array({json{{"apiVersionInUri", "v1"}, {"apiFullVersion", full_version}}})},
            {"scheme", "https"},
            {"nfServiceStatus", "REGISTERED"}};
    };
    json profile{{"nfInstanceId", instance_id},
                 {"nfType", "HSS"},
                 {"nfStatus", "REGISTERED"},
                 {"ipv4Addresses", json::array({profile_ipv4})},
                 {"heartBeatTimer", heartbeat_seconds},
                 {"nfServices",
                  json::array({service("nhss-ueau", "1.3.0"),
                               service("nhss-sdm", "1.3.0"),
                               service("nhss-uecm", "1.3.0"),
                               service("nhss-ee", "1.3.0"),
                               service("nhss-pp", "1.0.0"),
                               service("nhss-ims-uecm", "1.3.0"),
                               service("nhss-ims-sdm", "1.3.0"),
                               service("nhss-ims-ueau", "1.3.0"),
                               service("nhss-ims-ee", "1.0.1"),
                               service("nhss-gba-ueau", "1.2.0"),
                               service("nhss-gba-sdm", "1.2.0")})}};
    if (!hss_info.empty()) {
        profile["hssInfo"] = hss_info;
    }
    return profile;
}

// Runs on its own std::jthread, joined before main() returns (ADR-0757): a detached thread could
// still be inside OpenSSL while the exit handlers free it.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    http2::Client http_client(hss_tls());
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
    // ADR-0499 phase 3: every client of this NF sends each API's token from here on.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "hss",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!stop.stop_requested()) {
        if (sbi_core::nrf::register_instance(http_client, reg)) {
            spdlog::info("hss: registered with NRF");
            break;
        }
        spdlog::warn("hss: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }
    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(
        http_client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

} // namespace

int main() {
    sbi_core::init_logging("hss");
    sbi_core::init_tracing("hss");

    const auto config = nf_config::load("hss", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "HSS_PORT");
    const auto bind = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address", "HSS_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "HSS_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "hss",
        nf_config::require<std::string>(config, "advertised_ipv4", "HSS_ADVERTISED_IPV4"),
        nrf_base);
    // The {apiRoot} of the absolute Location URIs this HSS returns (REVIEW-5ae0ef1 SEC-07).
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "HSS_SELF_BASE_URL");
    const sbi_core::StoreLimits store_limits{
        .max_entries =
            nf_config::require<std::size_t>(config, "store_max_entries", "HSS_STORE_MAX_ENTRIES"),
        .max_per_consumer = nf_config::require<std::size_t>(
            config, "store_max_entries_per_consumer", "HSS_STORE_MAX_ENTRIES_PER_CONSUMER"),
    };
    // TS 23.632 4.5: an HSS registers IMSI ranges and/or an HSS Group ID (HssInfo,
    // TS29510_Nnrf_NFManagement.yaml).
    json hss_info = json::object();
    if (const auto group = config.value("hss_group_id", std::string{}); !group.empty()) {
        hss_info["groupId"] = group;
    }
    if (config.contains("imsi_ranges") && config.at("imsi_ranges").is_array() &&
        !config.at("imsi_ranges").empty()) {
        hss_info["imsiRanges"] = config.at("imsi_ranges");
    }
    std::vector<hss::Subscriber> subscribers;
    for (const auto& s : config.value("subscribers", json::array())) {
        auto parsed = hss::parse_subscriber(s);
        if (!parsed) {
            nf_config::fatal("hss: config subscribers: " + parsed.error());
        }
        subscribers.push_back(std::move(*parsed));
    }
    spdlog::info("hss: {} configured subscribers", subscribers.size());
    // HssInfo: the IMS identities this HSS serves, for the CSCFs' discovery (TS 23.228 AA.3.2).
    for (const auto& [key, field] :
         {std::pair{"ims_private_identity_ranges", "imsPrivateIdentityRanges"},
          std::pair{"ims_public_identity_ranges", "imsPublicIdentityRanges"}}) {
        if (const auto ranges = config.value(key, json::array()); !ranges.empty()) {
            hss_info[field] = ranges;
        }
    }
    hss::ImsRepository ims_repository(
        store_limits, nf_config::require<std::size_t>(config, "repository_data_max_octets"));
    std::vector<hss::ImsSubscription> ims_subscriptions;
    for (const auto& s : config.value("ims_subscriptions", json::array())) {
        auto parsed = hss::parse_ims_subscription(s);
        if (!parsed) {
            nf_config::fatal("hss: config ims_subscriptions: " + parsed.error());
        }
        for (const auto& p : parsed->impis) {
            if (std::ranges::find(subscribers, p.imsi, &hss::Subscriber::imsi) ==
                subscribers.end()) {
                nf_config::fatal("hss: config ims_subscriptions: " + p.impi +
                                 " names an imsi that is not in subscribers");
            }
        }
        for (const auto& set : parsed->sets) {
            try {
                if (set.profile.get<sbi_gen::ImsProfileData>().imsServiceProfiles.empty()) {
                    throw std::invalid_argument("imsServiceProfiles is empty");
                }
            } catch (const std::exception& e) {
                nf_config::fatal("hss: config ims_subscriptions: profile of " +
                                 set.impus.front().impu + ": " + e.what());
            }
        }
        if (const auto wrong = hss::add_configured(ims_repository, s)) {
            nf_config::fatal("hss: config ims_subscriptions: " + *wrong);
        }
        ims_subscriptions.push_back(std::move(*parsed));
    }
    auto ims_store = hss::ImsStore::create(std::move(ims_subscriptions));
    if (!ims_store) {
        nf_config::fatal("hss: config ims_subscriptions: " + ims_store.error());
    }

    sbi_core::init_metrics(metrics_bind_address);
    auto meter = sbi_core::get_meter("hss");
    auto avs = meter->CreateUInt64Counter("hss_av_generated_total",
                                          "Nhss_UEAuthentication Get: vectors returned");
    auto resyncs = meter->CreateUInt64Counter("hss_sqn_resync_total",
                                              "SQN resynchronisations applied (AUTS verified)");
    auto deregs = meter->CreateUInt64Counter("hss_sn_deregistration_total",
                                             "Nhss_UECM SnDeregistration requests answered 204");
    auto sdm_subs = meter->CreateUInt64Counter("hss_sdm_subscriptions_created_total",
                                               "Nhss_SDM subscriptions created");
    auto pp_puts = meter->CreateUInt64Counter("hss_pp_entries_put_total",
                                              "Nhss_PP entries created or updated");

    hss::SubscriberStore store(std::move(subscribers));
    hss::SubscriptionStore sdm_subscriptions(store_limits);
    hss::SubscriptionStore ee_subscriptions(store_limits);
    hss::PpDataStore pp_entries(store_limits);
    hss::SubscriptionStore ims_sdm_subscriptions(store_limits);
    hss::ImsNotifier ims_notifier(hss_tls());
    hss::SubscriptionStore gba_sdm_subscriptions(store_limits);
    hss::GbaApi gba_api{*ims_store, store, gba_sdm_subscriptions, self_base};
    hss::ImsApi ims_api{*ims_store, store, ims_sdm_subscriptions, ims_notifier, self_base};
    // ADR-0920: IMS application servers and the events they detect (N71, N91).
    hss::SubscriptionStore ims_ee_subscriptions(store_limits);
    sbi_core::ImsAsClient ims_as(hss_tls(), nrf_base, "HSS");
    hss::ImsEvents ims_events(
        *ims_store, ims_as, ims_ee_subscriptions, [&](const std::string& url, const json& body) {
            ims_notifier.post(url, body);
        });
    sbi_core::BoundedWorker ims_events_worker(10'000);

    const std::string instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("hss: starting, nfInstanceId={}", instance_id);

    boost::asio::io_context ioc;
    http2::Server server(ioc, bind, port, hss_tls());
    // ADR-0499 phase 5: every route needs an access token for the HSS (aud) carrying the API's
    // scope (nhss-ueau, nhss-sdm, ...) unless `oauth2_required` is false.
    server.set_authorizer(std::make_shared<const http2::Authorizer>(
        http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "HSS_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = "HSS",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));

    // ---- Nhss_UEAuthentication Get (TS 29.563 5.2.2.2) -----------------------------------------
    server.add_route(
        "POST", std::string(kUeauRoot) + "/generate-av", [&](const http2::Request& req) {
            http2::Response err;
            const auto body = parse<sbi_gen::AvGenerationRequest>(req, err);
            if (!body) {
                return err;
            }
            if (!imsi_digits(body->imsi)) {
                return body_ie_incorrect("/imsi", "not 5 to 15 digits");
            }
            hss::AvKind kind;
            if (body->authType.value == sbi_gen::AuthType_Nudm_UEAU::V5G_AKA) {
                kind = hss::AvKind::FiveGHeAka;
            } else if (body->authType.value == sbi_gen::AuthType_Nudm_UEAU::EAP_AKA_PRIME) {
                kind = hss::AvKind::EapAkaPrime;
            } else {
                // TS 29.563 5.2.1: the vector is for 5G_AKA or EAP_AKA_PRIME
                // (AvGenerationResponse).
                return body_ie_incorrect("/authType", "not 5G_AKA or EAP_AKA_PRIME");
            }
            if (!store.exists(body->imsi)) {
                return user_not_found(body->imsi);
            }
            if (body->resynchronizationInfo) {
                const auto rand = aka_crypto::from_hex<16>(body->resynchronizationInfo->rand);
                const auto auts = aka_crypto::from_hex<14>(body->resynchronizationInfo->auts);
                if (!rand) {
                    return body_ie_incorrect("/resynchronizationInfo/rand", "not 32 hex digits");
                }
                if (!auts) {
                    return body_ie_incorrect("/resynchronizationInfo/auts", "not 28 hex digits");
                }
                const auto ok = store.resynchronise(body->imsi, *rand, *auts);
                if (!ok) {
                    return user_not_found(body->imsi);
                }
                if (!*ok) {
                    // Table 6.1.7.3-1: "The user cannot be authenticated".
                    return problem(403,
                                   "Forbidden",
                                   "resynchronizationInfo.auts does not verify for " + body->imsi,
                                   "AUTHENTICATION_REJECTED");
                }
                resyncs->Add(1);
            }
            const auto material = store.next_av_material(body->imsi);
            if (!material) {
                return user_not_found(body->imsi);
            }
            const auto av = hss::generate_av(
                *material, kind, body->servingNetworkName, aka_crypto::generate_rand());
            avs->Add(1);
            return http2::Response::json(200, json(av).dump());
        });

    // ---- Nhss_SubscriberDataManagement (TS 29.563 5.3) ----------------------------------------
    server.add_route("GET",
                     std::string(kSdmRoot) + "/{ueId}/ue-context-in-pgw-data",
                     [&](const http2::Request& req) {
                         const auto& ue_id = req.path_params.at("ueId");
                         const auto imsi = imsi_of_ue_id(ue_id);
                         if (!imsi) {
                             return path_ie_incorrect("ueId", "not imsi-<5 to 15 digits>");
                         }
                         const auto data = store.ue_context_in_pgw_data(*imsi);
                         if (!data) {
                             if (data.error() == hss::LookupError::UserNotFound) {
                                 return user_not_found(ue_id);
                             }
                             return problem(404,
                                            "Not Found",
                                            "no UE context in PGW data for " + ue_id,
                                            "DATA_NOT_FOUND");
                         }
                         return http2::Response::json(200, data->dump());
                     });

    server.add_route(
        "POST", std::string(kSdmRoot) + "/{ueId}/subscriptions", [&](const http2::Request& req) {
            const auto& ue_id = req.path_params.at("ueId");
            const auto imsi = imsi_of_ue_id(ue_id);
            if (!imsi) {
                return path_ie_incorrect("ueId", "not imsi-<5 to 15 digits>");
            }
            http2::Response err;
            const auto body = parse<sbi_gen::SubscriptionData_Nhss_SDM>(req, err);
            if (!body) {
                return err;
            }
            if (!store.exists(*imsi)) {
                return user_not_found(ue_id);
            }
            // 5.3.1: "only the PGW-C+SMF FQDN for S5/S8 interface information is supported as
            // requested data type" -- the one monitorable resource is this UE's
            // ue-context-in-pgw-data. Anything else: step 2c, 501.
            const std::string resource =
                std::string(kSdmRoot) + "/" + ue_id + "/ue-context-in-pgw-data";
            for (const auto& uri : body->monitoredResourceUris) {
                if (!uri.ends_with(resource)) {
                    return problem(501,
                                   "Not Implemented",
                                   "monitored resource " + uri +
                                       " is not this UE's ue-context-in-pgw-data",
                                   std::nullopt);
                }
            }
            json created = *body;
            if (body->immediateReport.value_or(false)) {
                if (const auto data = store.ue_context_in_pgw_data(*imsi)) {
                    created["report"] = json{{"ueContextInPgwData", *data}};
                }
            }
            const auto id = sdm_subscriptions.create(req.token_sub, {*imsi, created});
            if (!id) {
                return store_full("Nhss_SDM subscriptions");
            }
            sdm_subs->Add(1);
            auto resp = http2::Response::json(201, created.dump());
            resp.headers.emplace("location",
                                 self_base + kSdmRoot + "/" + ue_id + "/subscriptions/" + *id);
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kSdmRoot) + "/{ueId}/subscriptions/{subscriptionId}",
        [&](const http2::Request& req) {
            const auto imsi = imsi_of_ue_id(req.path_params.at("ueId"));
            if (!imsi) {
                return path_ie_incorrect("ueId", "not imsi-<5 to 15 digits>");
            }
            if (!sdm_subscriptions.remove(*imsi, req.path_params.at("subscriptionId"))) {
                return problem(404, "Not Found", "no such subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            return no_content();
        });

    server.add_route(
        "PATCH",
        std::string(kSdmRoot) + "/{ueId}/subscriptions/{subscriptionId}",
        [&](const http2::Request& req) {
            const auto& ue_id = req.path_params.at("ueId");
            const auto imsi = imsi_of_ue_id(ue_id);
            if (!imsi) {
                return path_ie_incorrect("ueId", "not imsi-<5 to 15 digits>");
            }
            const auto& id = req.path_params.at("subscriptionId");
            const auto current = sdm_subscriptions.get(*imsi, id);
            if (!current) {
                // Table 6.2.7.3-1: CONTEXT_NOT_FOUND, "during the modification of an existing
                // subscription when no corresponding context exists".
                return problem(404, "Not Found", "no such subscription", "CONTEXT_NOT_FOUND");
            }
            auto patched = http2::apply_json_patch_body(req, current->data);
            if (!patched) {
                return patched.error();
            }
            try {
                const auto checked = patched->get<sbi_gen::SubscriptionData_Nhss_SDM>();
                const std::string resource =
                    std::string(kSdmRoot) + "/" + ue_id + "/ue-context-in-pgw-data";
                for (const auto& uri : checked.monitoredResourceUris) {
                    if (!uri.ends_with(resource)) {
                        return body_ie_incorrect("/monitoredResourceUris",
                                                 "only ue-context-in-pgw-data is monitorable");
                    }
                }
            } catch (const json::exception& e) {
                return problem(400,
                               "Bad Request",
                               std::string("the patched subscription is not SubscriptionData: ") +
                                   e.what(),
                               http2::dto_error_cause(e));
            }
            sdm_subscriptions.replace(*imsi, id, std::move(*patched));
            return no_content();
        });

    // ---- Nhss_UEContextManagement (TS 29.563 5.4) ---------------------------------------------
    server.add_route(
        "POST", std::string(kUecmRoot) + "/deregister-sn", [&](const http2::Request& req) {
            http2::Response err;
            const auto body = parse<sbi_gen::DeregistrationRequest>(req, err);
            if (!body) {
                return err;
            }
            if (!imsi_digits(body->imsi)) {
                return body_ie_incorrect("/imsi", "not 5 to 15 digits");
            }
            const auto& reason = body->deregReason.value;
            using R = sbi_gen::DeregistrationReason_Nhss_UECM;
            if (reason != R::UE_INITIAL_AND_SINGLE_REGISTRATION &&
                reason != R::UE_INITIAL_AND_DUAL_REGISTRATION && reason != R::EPS_TO_5GS_MOBILITY &&
                reason != R::EPS_TO_5GS_MOBILITY_WITHOUT_N26_IWK) {
                // 5.4.2.2.2 defines the Cancel Location for these four reasons only.
                return body_ie_incorrect("/deregReason",
                                         "not a deregistration reason this HSS knows");
            }
            const auto cancelled = store.deregister_serving_nodes(body->imsi, reason);
            if (!cancelled) {
                return user_not_found(body->imsi);
            }
            // Step 2a: 204 also when the UE is not registered in EPS. The Cancel Location itself is
            // not sent (no S6a/S6d/Gr/D, see the header).
            spdlog::info(
                "hss: SN deregistration for {} ({}): MME {} SGSN {} MSC/VLR {} registration "
                "deleted; no Cancel Location sent",
                body->imsi,
                reason,
                cancelled->mme ? "yes" : "no",
                cancelled->sgsn ? "yes" : "no",
                cancelled->msc_vlr ? "yes" : "no");
            deregs->Add(1);
            return no_content();
        });

    server.add_route(
        "POST", std::string(kUecmRoot) + "/imei-update", [&](const http2::Request& req) {
            http2::Response err;
            const auto body = parse<sbi_gen::ImeiUpdateInfo>(req, err);
            if (!body) {
                return err;
            }
            if (!imsi_digits(body->imsi)) {
                return body_ie_incorrect("/imsi", "not 5 to 15 digits");
            }
            // ImeiUpdateInfo: oneOf imei ('^[0-9]{14,15}$') / imeisv ('^[0-9]{16}$').
            static const std::regex kImei("^[0-9]{14,15}$");
            static const std::regex kImeisv("^[0-9]{16}$");
            if (body->imei.has_value() == body->imeisv.has_value()) {
                // NOTE 1 of TS 29.500 Table 5.2.7.2-1: both members are named.
                return http2::problem_response(
                    400,
                    "Bad Request",
                    "exactly one of imei and imeisv is required",
                    body->imei ? "MANDATORY_IE_INCORRECT" : "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_body_ie(json::json_pointer("/imei")),
                     sbi_core::invalid_body_ie(json::json_pointer("/imeisv"))});
            }
            if (body->imei && !std::regex_match(*body->imei, kImei)) {
                return body_ie_incorrect("/imei", "not 14 or 15 digits");
            }
            if (body->imeisv && !std::regex_match(*body->imeisv, kImeisv)) {
                return body_ie_incorrect("/imeisv", "not 16 digits");
            }
            const auto previous = store.update_imei(body->imsi, body->imei, body->imeisv);
            if (!previous) {
                return user_not_found(body->imsi);
            }
            // Step 2a: 204 when the HSS had no IMEI(SV) stored, else 200 with the previous one.
            if (!*previous) {
                return no_content();
            }
            sbi_gen::ImeiUpdateResponse out;
            out.previousImei = (*previous)->first;
            out.previousImeisv = (*previous)->second;
            return http2::Response::json(200, json(out).dump());
        });

    server.add_route(
        "POST", std::string(kUecmRoot) + "/roaming-status-update", [&](const http2::Request& req) {
            http2::Response err;
            const auto body = parse<sbi_gen::RoamingStatusUpdateInfo>(req, err);
            if (!body) {
                return err;
            }
            if (!imsi_digits(body->imsi)) {
                return body_ie_incorrect("/imsi", "not 5 to 15 digits");
            }
            if (!store.update_roaming_plmn(body->imsi, json(body->plmnId))) {
                return user_not_found(body->imsi);
            }
            return no_content();
        });

    // ---- Nhss_EventExposure (TS 29.563 5.5) ----------------------------------------------------
    server.add_route(
        "POST", std::string(kEeRoot) + "/{ueId}/ee-subscriptions", [&](const http2::Request& req) {
            const auto& ue_id = req.path_params.at("ueId");
            http2::Response err;
            const auto body = parse<sbi_gen::EeSubscription_Nhss_EE>(req, err);
            if (!body) {
                return err;
            }
            // UeIdOrGroupId: this HSS knows IMSIs only; a group or an unknown IMSI is step 2b.
            const auto imsi = imsi_of_ue_id(ue_id);
            if (!imsi || !store.exists(*imsi)) {
                return user_not_found(ue_id);
            }
            if (body->monitoringConfigurations && body->monitoringConfigurations->is_object() &&
                !body->monitoringConfigurations->empty()) {
                // Step 2e: every event type of the YAML is detected by an MME/SGSN, which this HSS
                // has no interface to (see the header). EeSubscriptionError names each one.
                json failed = json::object();
                for (const auto& [ref, cfg] : body->monitoringConfigurations->items()) {
                    failed[ref] =
                        json{{"eventType", cfg.value("eventType", std::string{})},
                             {"failedCause",
                              sbi_gen::FailedCause_Nhss_EE::UNSUPPORTED_MONITORING_EVENT_TYPE}};
                }
                auto pd = json(sbi_core::make_problem_details(
                    501,
                    "Not Implemented",
                    "this HSS has no MME/SGSN interface to monitor events with",
                    std::string("UNSUPPORTED_MONITORING_EVENT_TYPE")));
                pd["failedMonitoringConfigs"] = failed;
                http2::Response r;
                r.status = 501;
                r.headers.emplace("content-type", "application/problem+json");
                r.body = pd.dump();
                return r;
            }
            const json created_sub = *body;
            const auto id = ee_subscriptions.create(req.token_sub, {ue_id, created_sub});
            if (!id) {
                return store_full("Nhss_EE subscriptions");
            }
            sbi_gen::CreatedEeSubscription_Nhss_EE created;
            created.eeSubscription = *body;
            auto resp = http2::Response::json(201, json(created).dump());
            resp.headers.emplace("location",
                                 self_base + kEeRoot + "/" + ue_id + "/ee-subscriptions/" + *id);
            return resp;
        });

    server.add_route("DELETE",
                     std::string(kEeRoot) + "/{ueId}/ee-subscriptions/{subscriptionId}",
                     [&](const http2::Request& req) {
                         if (!ee_subscriptions.remove(req.path_params.at("ueId"),
                                                      req.path_params.at("subscriptionId"))) {
                             return problem(404,
                                            "Not Found",
                                            "no such EE subscription",
                                            "SUBSCRIPTION_NOT_FOUND");
                         }
                         return no_content();
                     });

    server.add_route(
        "PATCH",
        std::string(kEeRoot) + "/{ueId}/ee-subscriptions/{subscriptionId}",
        [&](const http2::Request& req) {
            const auto& ue_id = req.path_params.at("ueId");
            const auto& id = req.path_params.at("subscriptionId");
            const auto current = ee_subscriptions.get(ue_id, id);
            if (!current) {
                return problem(
                    404, "Not Found", "no such EE subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            auto patched = http2::apply_json_patch_body(req, current->data);
            if (!patched) {
                return patched.error();
            }
            try {
                const auto checked = patched->get<sbi_gen::EeSubscription_Nhss_EE>();
                if (checked.monitoringConfigurations &&
                    !checked.monitoringConfigurations->empty()) {
                    // Step 2c: "If the modification can't be accepted" -- see the POST above.
                    return problem(403,
                                   "Forbidden",
                                   "this HSS cannot monitor any event type (no MME/SGSN "
                                   "interface)",
                                   "MODIFICATION_NOT_ALLOWED");
                }
            } catch (const json::exception& e) {
                return problem(400,
                               "Bad Request",
                               std::string("the patched subscription is not an EeSubscription: ") +
                                   e.what(),
                               http2::dto_error_cause(e));
            }
            ee_subscriptions.replace(ue_id, id, std::move(*patched));
            return no_content();
        });

    // ---- Nhss_ParameterProvision (TS 29.563 5.6) -----------------------------------------------
    // The {ueId}: VarUeId, ExtGroupId or "anyUE" (TS29563_Nhss_PP.yaml). Only an IMSI is checked
    // against this HSS's subscribers; see the header for MSISDN / External Identifier.
    const auto pp_user_check = [&](const std::string& ue_id) -> std::optional<http2::Response> {
        if (ue_id == "anyUE" || ue_id.starts_with("extgroupid-")) {
            return std::nullopt;
        }
        const auto imsi = imsi_of_ue_id(ue_id);
        if (!imsi || !store.exists(*imsi)) {
            return user_not_found(ue_id);
        }
        return std::nullopt;
    };

    server.add_route("PUT",
                     std::string(kPpRoot) + "/{ueId}/pp-data-store/{afInstanceId}",
                     [&](const http2::Request& req) {
                         const auto& ue_id = req.path_params.at("ueId");
                         const auto& af = req.path_params.at("afInstanceId");
                         http2::Response err;
                         const auto body = parse<sbi_gen::PpDataEntry_Nhss_PP>(req, err);
                         if (!body) {
                             return err;
                         }
                         if (auto r = pp_user_check(ue_id)) {
                             return *r;
                         }
                         // 5.6.2.2.1.1 / 5.6.2.3.2: "if MTC Provider information is received in the
                         // request, the HSS shall check whether the MTC Provider is allowed to
                         // perform this operation for the UE; otherwise, the HSS shall skip
                         // authorization check."
                         if (body->mtcProviderInformation) {
                             const auto imsi = imsi_of_ue_id(ue_id);
                             const auto allowed = imsi ? store.allowed_mtc_providers(*imsi)
                                                       : std::optional<std::vector<std::string>>{};
                             if (!allowed ||
                                 std::ranges::find(*allowed, *body->mtcProviderInformation) ==
                                     allowed->end()) {
                                 return problem(403,
                                                "Forbidden",
                                                "MTC provider " + *body->mtcProviderInformation +
                                                    " may not provision parameters for " + ue_id,
                                                "MTC_PROVIDER_NOT_ALLOWED");
                             }
                         }
                         const json entry = *body;
                         const auto created = pp_entries.put(req.token_sub, ue_id, af, entry);
                         if (!created) {
                             return store_full("Nhss_PP entries");
                         }
                         pp_puts->Add(1);
                         if (*created) {
                             return http2::Response::json(201, entry.dump());
                         }
                         return no_content();
                     });

    server.add_route("DELETE",
                     std::string(kPpRoot) + "/{ueId}/pp-data-store/{afInstanceId}",
                     [&](const http2::Request& req) {
                         // 5.6.2.4.2 step 2b: 404 when the entry does not exist. Neither TS 29.500
                         // nor Table 6.5.7.3-1 defines a cause for it.
                         if (!pp_entries.remove(req.path_params.at("ueId"),
                                                req.path_params.at("afInstanceId"))) {
                             return problem(404,
                                            "Not Found",
                                            "no parameter provisioning entry for this AF",
                                            std::nullopt);
                         }
                         return no_content();
                     });

    server.add_route(
        "GET",
        std::string(kPpRoot) + "/{ueId}/pp-data-store/{afInstanceId}",
        [&](const http2::Request& req) {
            const auto entry =
                pp_entries.get(req.path_params.at("ueId"), req.path_params.at("afInstanceId"));
            if (!entry) {
                return problem(
                    404, "Not Found", "no parameter provisioning entry for this AF", std::nullopt);
            }
            return http2::Response::json(200, entry->dump());
        });

    hss::add_ims_routes(server, ims_api);
    hss::add_ims_repository_routes(server, *ims_store, ims_repository, self_base);
    hss::add_ims_event_routes(server, ims_events, ims_events_worker, self_base);
    hss::add_gba_routes(server, gba_api);

    const json profile = registration_profile(instance_id, profile_ipv4, 30, hss_info);
    std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const auto tps_limit = sbi_core::read_tps_limit(config);
    server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("hss: listening on https://{}:{} (TLS 1.3 + mTLS)", bind, port);
    sbi_core::run_multi_threaded(ioc);
    // ADR-0757: stop and join the NRF lifecycle thread before the exit handlers run.
    nrf_lifecycle.request_stop();
    return 0;
}
