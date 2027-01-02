// nfs/nssf: NSSF (Network Slice Selection Function), Nnssf_NSSelection + Nnssf_NSSAIAvailability
// services. Source: specs/5G_APIs-REL-19/TS29531_Nnssf_NSSelection.yaml (v2.4.0) and
// specs/5G_APIs-REL-19/TS29531_Nnssf_NSSAIAvailability.yaml (v1.4.0), commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6. This project's ninth NF -- the first Tier 1 NF built
// after the original NRF -> AMF -> SMF -> UDM -> UDR -> AUSF -> PCF order (docs/DECISIONS.md
// kickoff decisions); user-directed turn to move off UDR's gap-closure backlog (task #106,
// exhausted -- see ADR-0182) onto a whole new, previously-unbuilt NF, chosen from
// docs/CAPABILITY_GAP_ANALYSIS.md's own "still not done" list (nssf/nef/scp/bsf).
//
// In scope, agreed with the user before implementation -- all 8 real operations across both
// services (kNsSelectionApiRoot = /nnssf-nsselection/v2, kNssaiAvailApiRoot =
// /nnssf-nssaiavailability/v1, both defined below):
//   GET    {nsSelection}/network-slice-information            NSSelectionGet
//   PUT    {nssaiAvail}/nssai-availability/{nfId}              NSSAIAvailabilityPut
//   PATCH  {nssaiAvail}/nssai-availability/{nfId}              NSSAIAvailabilityPatch
//   DELETE {nssaiAvail}/nssai-availability/{nfId}              NSSAIAvailabilityDelete
//   POST   {nssaiAvail}/nssai-availability/subscriptions       NSSAIAvailabilityPost
//   DELETE {nssaiAvail}/nssai-availability/subscriptions/{id}  NSSAIAvailabilityUnsubscribe
//   PATCH  {nssaiAvail}/nssai-availability/subscriptions/{id}  NSSAIAvailabilitySubModifyPatch
//   OPTIONS {nssaiAvail}/nssai-availability                    NSSAIAvailabilityOptions
// Plus the real `nssaiAvailabilityNotification` callback this project sends OUT to each
// subscription's own `nfNssaiAvailabilityUri` (POST's own real callback declaration in the YAML).
//
// Real, disclosed simplifications -- stated up front, not discovered in review:
// 1. NSSelectionGet's own real slice-selection DECISION (subscriber entitlement checks against
//    UDM, network-slice-instance load/NRF discovery, NSAG-to-TA mapping) is out of scope for this
//    turn. This implementation seeds a fixed "network-supported NSSAI" catalog at startup
//    (seed_catalog() below -- there is no real write route for this in either YAML; a real
//    deployment's NSSF gets this from local configuration, which this project models as a
//    startup seed, same precedent as nfs/udr's seed()-only stores) and splits whatever S-NSSAI
//    list the caller asks about into allowed/rejected by catalog membership.
//    ADR-0640 (selection.cpp): when the request carries `tai` and an AMF's NSSAIAvailability
//    record covers that TA (`tai`, `taiList` or `taiRangeList`), an S-NSSAI must also be in that
//    TA's `supportedSnssaiList` or it goes to `rejectedNssaiInTa`. With no record for the TA, the
//    catalog decides alone. ADR-0931: `taiRangeList` too. No slice found -> 403
//    SNSSAI_NOT_SUPPORTED (TS 29.531 5.2.2.2.x step 2b), not 200. PDU session answers
//    `nsiInformation` (nrfId = this deployment's single NRF; no per-slice NRF or nsiId).
//    Registration/UE configuration update answer `configuredNssai`. ADR-0931: a registration's 200
//    names `targetAmfSet` or `candidateAmfList` (target_amf.cpp). ADR-0934: the requested
//    S-NSSAIs are compared with the subscribed ones; phones of partner networks
//    (`slice_mappings`), NSSRGs and `nsagInfos`. Not modeled: `targetNssai`,
//    `targetAmfServiceSet`, `nrfAmfSet`, `allowedNssaiOtherAccess`.
// 2. `AllowedNssai.accessType` is a REQUIRED field in the response schema, but NSSelectionGet's
//    own real query parameters (confirmed by direct read of TS29531_Nnssf_NSSelection.yaml) never
//    actually convey which access type the caller is asking about. This project always fills it
//    with "3GPP_ACCESS" -- a real, disclosed default, not an invented field.
// 3. NSSAIAvailabilityPut/Patch authorize the reported S-NSSAIs that this network has (ADR-0931).
//    `restrictedSnssaiList` is from the setting `slice_restrictions` (ADR-0934).
// 4. `nssaiAvailabilityNotification` delivery only fires from NSSAIAvailabilityPut/Patch (a real
//    change to what's authorized). NSSAIAvailabilityDelete does NOT trigger it: the real
//    `NssfEventNotification` schema has no clean field for "this AMF's whole per-TA availability
//    was withdrawn" (its `unavailableNsiList`/`altNssai` fields are NSI/S-NSSAI-replacement
//    shaped, not "an NF instance deregistered") -- a real, disclosed gap rather than an invented
//    mapping onto fields that don't mean that.
// Delivery itself is synchronous, best-effort, non-blocking-to-the-caller -- same precedent as
// nfs/udr's own onDataChange webhook delivery (docs/DECISIONS.md ADR-0171); see that ADR for the
// full reasoning this reuses.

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
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/roaming.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "availability.hpp"
#include "home_nssf.hpp"
#include "mns_core/live.hpp"
#include "mns_core/managed_function.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "selection.hpp"
#include "slice_load.hpp"
#include "stores.hpp"
#include "target_amf.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/nssf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/nssf/CMakeLists.txt)"
#endif

constexpr const char* kNfType = "NSSF";
constexpr const char* kNsSelectionApiRoot = "/nnssf-nsselection/v2";
constexpr const char* kNssaiAvailApiRoot = "/nnssf-nssaiavailability/v1";
constexpr char kAvailabilityFeatures = '3'; // ONSSAI, SUMOD (table 6.2.8-1)
constexpr char kSelectionFeatures = 'c';    // RSIPCE, SIOP (table 6.1.8-1)

// Must match nfs/nrf/src/main.cpp's kNrfInstanceId exactly -- see docs/DECISIONS.md ADR-0018.
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";

// Real, standardized SST values (TS 23.501 Table 5.15.2.2-1: 1 = eMBB, 2 = URLLC) -- not
// fabricated. See this file's own top comment, simplification 1, for why this is a fixed startup
// seed rather than a real per-deployment slice catalog.
std::vector<sbi_gen::Snssai> seed_catalog() {
    sbi_gen::Snssai embb;
    embb.sst = 1;
    sbi_gen::Snssai urllc;
    urllc.sst = 2;
    return {embb, urllc};
}

// `network_slices` and the S-NSSAI of each entry.
struct SliceTable {
    json entries = json::array();
    std::vector<sbi_gen::Snssai> snssais;

    static SliceTable of(json entries) {
        SliceTable table;
        if (entries.empty()) {
            for (const auto& snssai : seed_catalog()) {
                entries.push_back({{"sNssai", snssai}});
            }
        }
        for (const auto& entry : entries) {
            table.snssais.push_back(entry.at("sNssai").get<sbi_gen::Snssai>());
        }
        table.entries = std::move(entries);
        return table;
    }
};

// The value of a JSON query parameter that is present but cannot be read (TS 29.500 table
// 5.2.7.2-1). Before ADR-0931 it was taken as absent, and the answer was about something else.
struct BadQueryParam {
    std::string name;
};

// A query parameter declared `content: application/json` in the YAML (rather than a plain
// `schema:`) carries a JSON-encoded value in the query string -- `req.query_params` is already
// percent-decoded (libs/sbi-core/src/http2_server.cpp's parse_query_string), so this just needs
// nlohmann::json::parse + get<T>() on the raw string value.
template <typename T>
std::optional<T> get_json_query_param(const sbi_core::http2::Request& req,
                                      const std::string& name) {
    auto it = req.query_params.find(name);
    if (it == req.query_params.end()) {
        return std::nullopt;
    }
    try {
        return nlohmann::json::parse(it->second).get<T>();
    } catch (const nlohmann::json::exception&) {
        throw BadQueryParam{name};
    }
}

// nssaiAvailabilityNotification to `{$request.body#/nfNssaiAvailabilityUri}`. Synchronous and best
// effort, as the UDR's onDataChange (ADR-0171). What each subscriber is told: notification_data().
void deliver_nssai_availability_notification(sbi_core::http2::Client& notify_client,
                                             nssf::NssaiAvailabilitySubscriptionStore& subs,
                                             const nssf::Update& update) {
    for (const auto& [sub_id, sub] : subs.list_all()) {
        if (const auto expiry = sub.find("expiry"); expiry != sub.end() && expiry->is_string()) {
            const auto until = sbi_core::parse_rfc3339(expiry->get<std::string>());
            if (until.has_value() && *until <= std::chrono::system_clock::now()) {
                subs.remove(sub_id); // table 6.2.6.2.9-1
                continue;
            }
        }
        const auto data = nssf::notification_data(sub, update);
        if (data.empty()) {
            continue;
        }
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = sub.at("nfNssaiAvailabilityUri").get<std::string>();
        req.headers.emplace(sbi_core::headers::kCallback, "Nnssf_NSSAIAvailability_Notification");
        req.headers.emplace("content-type", "application/json");
        req.body =
            json{{"subscriptionId", sub_id}, {"authorizedNssaiAvailabilityData", data}}.dump();
        if (auto resp = notify_client.send(req); !resp.has_value() || resp->status != 204) {
            spdlog::warn("nssf: nssaiAvailabilityNotification delivery to {} failed or non-204 "
                         "(subscriptionId={})",
                         req.url,
                         sub_id);
        }
    }
}

// Tells the subscribers and answers the AMF, for a record that was put or patched (5.3.2.2.1).
sbi_core::http2::Response availability_changed(sbi_core::http2::Client& notify_client,
                                               nssf::NssaiAvailabilitySubscriptionStore& subs,
                                               const std::vector<sbi_gen::Snssai>& catalog,
                                               const nssf::SliceRestrictions& restrictions,
                                               const std::string& nf_id,
                                               const json& info,
                                               bool changed = true) {
    const nssf::Update update{.nf_id = nf_id,
                              .amf_set = info.value("amfSetId", ""),
                              .authorized = nssf::authorize(info, catalog, restrictions)};
    if (changed) { // an AMF repeats its report (ADR-0932)
        deliver_nssai_availability_notification(notify_client, subs, update);
    }
    if (update.authorized.empty()) {
        sbi_core::http2::Response resp;
        resp.status = 204;
        return resp;
    }
    const auto theirs = info.contains("supportedFeatures")
                            ? std::optional(info["supportedFeatures"].get<std::string>())
                            : std::nullopt;
    return sbi_core::http2::Response::json(
        200,
        json{{"authorizedNssaiAvailabilityData", update.authorized},
             {"supportedFeatures", nssf::common_features(theirs, kAvailabilityFeatures)}}
            .dump());
}

// Runs on a dedicated thread, never on the server's io_context -- same reasoning as
// nfs/ausf/src/main.cpp's run_nrf_lifecycle (docs/DECISIONS.md ADR-0006/ADR-0019). The thread is a
// std::jthread that main() stops and joins before it returns, as the UDR's (ADR-0757): detached, it
// could still be inside OpenSSL while the exit handlers freed OpenSSL's locks.
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& nssf_instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       int port,
                       const std::string& inter_plmn_fqdn) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/nssf/cert.pem",
        .key_path = CERTS_DIR "/nssf/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", nssf_instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", nssf_instance_id},
        {"nfType", kNfType},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("nnssf-nsselection", "v2", "2.4.0", profile_ipv4, port),
              sbi_core::nrf::service_entry(
                  "nnssf-nssaiavailability", "v1", "1.4.0", profile_ipv4, port)})},
    };
    if (!inter_plmn_fqdn.empty()) {
        profile["interPlmnFqdn"] = inter_plmn_fqdn;
    }

    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + nssf_instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("nssf: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("nssf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = nssf_instance_id,
                                   .profile = profile,
                                   .log_name = "nssf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

} // namespace

int main() {
    sbi_core::init_logging("nssf");
    sbi_core::init_tracing("nssf");

    // ADR-0077 (user-directed, mandatory, project-wide): no DB URL/connection/deployment
    // parameter may be a hardcoded literal default in source -- real values live in the
    // checked-in config/nssf.json, with an env var override per key still available.
    const auto config = nf_config::load("nssf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto sbi_bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "NSSF_NRF_BASE_URL");
    // ADR-0518: what the NFProfile registers (ipv4Addresses) -- a literal, or "auto" for the local
    // address toward the NRF -- instead of a hardcoded 127.0.0.1 no other host can reach.
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "nssf",
        nf_config::require<std::string>(config, "advertised_ipv4", "NSSF_ADVERTISED_IPV4"),
        nrf_base);

    sbi_core::init_metrics(metrics_bind_address);

    const std::string nssf_instance_id = sbi_core::generate_uuid_v4();
    spdlog::info("nssf: starting, nfInstanceId={}", nssf_instance_id);

    sbi_core::http2::TlsConfig server_tls{
        .cert_path = CERTS_DIR "/nssf/cert.pem",
        .key_path = CERTS_DIR "/nssf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };

    sbi_core::jwt::Verifier verifier(CERTS_DIR "/nrf-jwt/public.pem", kNrfInstanceId);

    // NSSF's own client identity for delivering nssaiAvailabilityNotification callbacks -- separate
    // sbi_core::http2::Client from run_nrf_lifecycle's (which runs on its own thread; this one is
    // only ever touched from route handlers, which all run on ioc's single thread -- see
    // http2_server.hpp).
    sbi_core::http2::TlsConfig notify_client_tls{
        .cert_path = CERTS_DIR "/nssf/cert.pem",
        .key_path = CERTS_DIR "/nssf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client notify_client(std::move(notify_client_tls));

    // N31 (ADR-0916).
    sbi_core::roaming::Settings networks;
    try {
        networks = sbi_core::roaming::parse_settings(config, "nssf_api_root");
    } catch (const std::exception& e) {
        nf_config::fatal("nssf: " + std::string(e.what()));
    }
    sbi_core::roaming::PartnerClient home_nssfs(
        networks,
        {.token_endpoint = nrf_base + "/oauth2/token",
         .nf_instance_id = nssf_instance_id,
         .nf_type = kNfType,
         .target_nf_type = kNfType,
         .scope = "nnssf-nsselection"},
        [&notify_client](const auto& request) { return notify_client.send(request); });
    const auto partner_nrf = config.value("inter_plmn_nrf_api_root", std::string{});

    // ADR-1111: what this function knows is there after a restart.
    nf_config::NfState state(
        nf_config::state_valkey(config, "NSSF", "nssf"),
        nf_config::optional<std::string>(config, "state_name", "NSSF_STATE_NAME").value_or("nssf"));
    nssf::NssaiAvailabilityStore availability_store{state.map("slices-of-amfs")};
    nssf::NssaiAvailabilitySubscriptionStore subscription_store{state.map("subscriptions"),
                                                                state.first_id()};
    // ADR-0870: the slices of this network and, for each, the NRF and the NSI ID that serve it. A
    // manager can change them (ADR-0935).
    mns::Live<SliceTable> slice_table(
        SliceTable::of(config.value("network_slices", json::array())));
    // ADR-0934: the slices of partner networks here.
    mns::Live<nssf::SliceMappings> slice_mappings({});
    mns::Live<nssf::SliceRestrictions> slice_restrictions({});
    const auto checked = [](const char* key, const auto& read) {
        try {
            read();
        } catch (const std::exception& e) {
            nf_config::fatal("nssf: " + std::string(key) + ": " + e.what());
        }
    };
    checked("slice_mappings", [&] {
        slice_mappings.set(
            {config.value("slice_mappings", json::array()), slice_table.now()->snssais});
    });
    std::vector<json> partner_plmns;
    for (const auto& partner : networks.partners) {
        partner_plmns.push_back(partner.plmn_id);
    }
    checked("slice_restrictions", [&] {
        slice_restrictions.set({config.value("slice_restrictions", json::array()), partner_plmns});
    });
    // ADR-0900: slice load from the NWDAF, N34.
    const auto slice_load_settings =
        nssf::parse_slice_load(config.value("slice_load", json::object()));
    if (!slice_load_settings.has_value()) {
        nf_config::fatal("nssf: slice_load: " + slice_load_settings.error());
    }
    nssf::SliceLoad slice_load(*slice_load_settings);
    // NsiInformation.nrfId: the API URI of the NRF NFDiscovery service (TS 29.531 Table
    // 6.1.6.2.7-1; TS29510_Nnrf_NFDiscovery.yaml server '{apiRoot}/nnrf-disc/v1'). ADR-0640.
    const std::string nrf_disc_api_uri = nrf_base + "/nnrf-disc/v1";
    // ADR-0931: who can serve a phone that registers.
    mns::Live<std::vector<nssf::ServingAmf>> configured_amfs({});
    try {
        configured_amfs.set(nssf::configured_amfs(slice_table.now()->entries));
    } catch (const std::exception& e) {
        nf_config::fatal("nssf: network_slices: amf_sets: " + std::string(e.what()));
    }
    // ADR-1038: the slices of the operator, all three settings or none.
    const auto live_slices = nf_config::on_change(
        {"network_slices", "slice_mappings", "slice_restrictions"}, [&](const json& settings) {
            auto table = SliceTable::of(settings.value("network_slices", json::array()));
            nssf::SliceMappings mappings(settings.value("slice_mappings", json::array()),
                                         table.snssais);
            nssf::SliceRestrictions restrictions(
                settings.value("slice_restrictions", json::array()), partner_plmns);
            auto amfs = nssf::configured_amfs(table.entries);
            spdlog::info("nssf: the slices are now {}", json(table.snssais).dump());
            slice_table.set(std::move(table));
            slice_mappings.set(std::move(mappings));
            slice_restrictions.set(std::move(restrictions));
            configured_amfs.set(std::move(amfs));
        });
    nssf::AmfDirectory amf_directory(
        nrf_disc_api_uri, nssf_instance_id, [&notify_client](const auto& request) {
            return notify_client.send(request);
        });
    const auto self_base = config.value("self_base_url", std::string{});

    auto meter = sbi_core::get_meter("nssf");
    auto ns_selection_counter =
        meter->CreateUInt64Counter("nssf_ns_selection_total", "Total NSSelectionGet calls");
    auto avail_put_counter = meter->CreateUInt64Counter("nssf_nssai_availability_put_total",
                                                        "Total NSSAIAvailabilityPut calls");
    auto avail_patch_counter = meter->CreateUInt64Counter("nssf_nssai_availability_patch_total",
                                                          "Total NSSAIAvailabilityPatch calls");
    auto avail_delete_counter = meter->CreateUInt64Counter("nssf_nssai_availability_delete_total",
                                                           "Total NSSAIAvailabilityDelete calls");
    auto sub_create_counter = meter->CreateUInt64Counter("nssf_nssai_availability_sub_create_total",
                                                         "Total NSSAIAvailabilityPost calls");
    auto sub_delete_counter = meter->CreateUInt64Counter(
        "nssf_nssai_availability_unsubscribe_total", "Total NSSAIAvailabilityUnsubscribe calls");
    auto sub_patch_counter = meter->CreateUInt64Counter(
        "nssf_nssai_availability_sub_patch_total", "Total NSSAIAvailabilitySubModifyPatch calls");

    boost::asio::io_context ioc;
    // 0.0.0.0: same Docker-reachability reasoning as NRF's bind -- see docs/DECISIONS.md ADR-0014.
    sbi_core::http2::Server server(ioc, sbi_bind_address, port, server_tls);
    // ADR-0499 phase 4: every route needs an access token for this NF (aud) and its service
    // (scopes nnssf-nsselection, nnssf-nssaiavailability) unless `oauth2_required` is false -- the
    // NSSF serves no notification route.
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::optional<bool>(config, "oauth2_required", "NSSF_OAUTH2_REQUIRED")
                            .value_or(true),
            .nf_type = kNfType,
            .nf_instance_id = nssf_instance_id,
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

    // --- Nnssf_NSSelection: network-slice-information ---

    server.add_route(
        "GET",
        std::string(kNsSelectionApiRoot) + "/network-slice-information",
        [&slice_table,
         &slice_load,
         &ns_selection_counter,
         &availability_store,
         &nrf_disc_api_uri,
         &networks,
         &home_nssfs,
         &partner_nrf,
         &configured_amfs,
         &amf_directory,
         &slice_mappings,
         &slice_restrictions,
         &nssf_instance_id](const sbi_core::http2::Request& req) {
            // TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0629): invalidParams names each absent one of
            // the two required query parameters (TS29531_Nnssf_NSSelection.yaml), "query <name>".
            std::vector<sbi_core::InvalidParam> missing;
            for (const char* name : {"nf-type", "nf-id"}) {
                if (req.query_params.find(name) == req.query_params.end()) {
                    missing.push_back(sbi_core::invalid_query_param(name));
                }
            }
            if (!missing.empty()) {
                return sbi_core::http2::problem_response(400,
                                                         "Missing mandatory query parameter",
                                                         "nf-type and nf-id are required",
                                                         "MANDATORY_QUERY_PARAM_MISSING",
                                                         std::move(missing));
            }
            ns_selection_counter->Add(1);

            nssf::SelectionRequest sel;
            bool mapping = false; // `requestMapping`
            bool nsag = false;    // `nsagSupported`
            std::vector<sbi_gen::Snssai> for_mapping;
            const auto read_common = [&](const auto& info) {
                sel.phone_mapping =
                    info.mappingOfNssai.value_or(std::vector<sbi_gen::MappingOfSnssai>{});
                sel.phone_knows_nssrg = info.ueSupNssrgInd.value_or(false);
                sel.all_despite_nssrg = info.suppressNssrgInd.value_or(false);
                nsag = info.nsagSupported.value_or(false);
            };
            if (auto reg = get_json_query_param<sbi_gen::SliceInfoForRegistration>(
                    req, "slice-info-request-for-registration");
                reg.has_value()) {
                sel.procedure = nssf::SelectionProcedure::Registration;
                sel.requested = reg->requestedNssai;
                sel.subscribed = reg->subscribedNssai;
                sel.default_configured = reg->defaultConfiguredSnssaiInd.value_or(false);
                mapping = reg->requestMapping.value_or(false);
                for_mapping = reg->sNssaiForMapping.value_or(std::vector<sbi_gen::Snssai>{});
                read_common(*reg);
            } else if (auto pdu = get_json_query_param<sbi_gen::SliceInfoForPDUSession>(
                           req, "slice-info-request-for-pdu-session");
                       pdu.has_value()) {
                sel.procedure = nssf::SelectionProcedure::PduSession;
                sel.requested = std::vector<sbi_gen::Snssai>{pdu->sNssai};
            } else if (auto cu = get_json_query_param<sbi_gen::SliceInfoForUEConfigurationUpdate>(
                           req, "slice-info-request-for-ue-cu");
                       cu.has_value()) {
                sel.procedure = nssf::SelectionProcedure::UeConfigurationUpdate;
                sel.requested = cu->requestedNssai;
                sel.subscribed = cu->subscribedNssai;
                sel.default_configured = cu->defaultConfiguredSnssaiInd.value_or(false);
                read_common(*cu);
            } else if (auto pdn = get_json_query_param<std::vector<sbi_gen::Snssai>>(
                           req, "slice-info-request-for-pdn-connection");
                       pdn.has_value()) {
                sel.procedure = nssf::SelectionProcedure::PdnConnection;
                sel.requested = *pdn;
            } else if (auto other = get_json_query_param<std::vector<sbi_gen::Snssai>>(
                           req, "slice-info-request-for-other-purpose");
                       other.has_value()) {
                sel.procedure = nssf::SelectionProcedure::OtherPurpose;
                sel.requested = *other;
            }
            sel.tai = get_json_query_param<sbi_gen::Tai_CommonData>(req, "tai");

            const bool for_partner = !networks.sent_by_network(req).empty();
            const auto session =
                get_json_query_param<json>(req, "slice-info-request-for-pdu-session");
            const bool home_routed =
                sel.procedure == nssf::SelectionProcedure::PduSession &&
                session->value("roamingIndication", "") == "HOME_ROUTED_ROAMING";
            if (for_partner && (!home_routed || partner_nrf.empty())) {
                return sbi_core::http2::problem_response(
                    403,
                    "Forbidden",
                    "another network gets the NRF for a home routed session only",
                    "SNSSAI_NOT_SUPPORTED");
            }

            sel.overloaded = slice_load.overloaded(std::chrono::steady_clock::now());

            const auto home_plmn = get_json_query_param<json>(req, "home-plmn-id");
            const bool of_partner = home_plmn.has_value() && !networks.is_home(*home_plmn);
            if (mapping && for_mapping.empty()) { // table 6.1.6.2.10-1
                throw BadQueryParam{"slice-info-request-for-registration"};
            }

            const auto table = slice_table.now();
            const auto& network_slices = table->entries;
            const auto& nssai_catalog = table->snssais;
            // ADR-0640: the per-TA S-NSSAI support AMFs report through Nnssf_NSSAIAvailability.
            if (of_partner) { // ADR-0934
                sel.restricted = slice_restrictions.now()->of(*home_plmn, sel.tai);
                if (sel.procedure != nssf::SelectionProcedure::PduSession &&
                    sel.procedure != nssf::SelectionProcedure::OtherPurpose) {
                    sel.visitor = slice_mappings.now()->of(*home_plmn);
                }
                if (sel.procedure == nssf::SelectionProcedure::PdnConnection) {
                    // The subscribed S-NSSAIs (5.2.2.2.5): the home network's.
                    sel.subscribed.emplace();
                    for (const auto& s : *sel.requested) {
                        sel.subscribed->push_back({.subscribedSnssai = s});
                    }
                    sel.requested.reset();
                }
            }
            auto result =
                !mapping ? nssf::decide_slice_selection(
                               nssai_catalog, sel, availability_store.list_all(), nrf_disc_api_uri)
                         : nssf::map_slices(nssai_catalog, for_mapping, sel.visitor);
            if (!result.has_value()) {
                // TS 29.531 5.2.2.2.2-5.2.2.2.5 step 2b, Table 6.1.7.3-1.
                return sbi_core::http2::problem_response(
                    403,
                    "S-NSSAI not supported",
                    "no network slice can be found for the requested slice selection information",
                    "SNSSAI_NOT_SUPPORTED");
            }
            if (sel.procedure == nssf::SelectionProcedure::Registration && !mapping) {
                // 5.2.2.2.2 step 2a: the 200 names the target AMF set or the candidate AMFs. By
                // configuration, else from what the AMFs reported, else from the NRF.
                const auto& amf = req.query_params.find("nf-id")->second;
                if (!nssf::name_target_amf(*result, *configured_amfs.now(), amf) &&
                    !nssf::name_target_amf(
                        *result,
                        nssf::reporting_amfs(availability_store.records(), sel.tai),
                        amf)) {
                    const auto known = amf_directory.find(sel.tai);
                    if (!known.has_value()) {
                        return sbi_core::http2::problem_response(
                            500,
                            "No AMF known",
                            "the NRF cannot be asked which AMFs serve the allowed slices",
                            "SYSTEM_FAILURE");
                    }
                    if (!nssf::name_target_amf(*result, *known, amf)) {
                        return sbi_core::http2::problem_response(
                            403,
                            "S-NSSAI not supported",
                            "no AMF serves an allowed slice in this tracking area",
                            "SNSSAI_NOT_SUPPORTED");
                    }
                }
            }
            if (home_routed && !for_partner && of_partner) {
                return nssf::ask_home_nssf(
                    networks, home_nssfs, *home_plmn, *session, nssf_instance_id);
            }
            if (result->nsiInformation.has_value() && sel.requested.has_value()) {
                const auto same_sd = [](const sbi_gen::Snssai& a, const sbi_gen::Snssai& b) {
                    return nssf::ext_snssai_matches(json(a), b);
                };
                for (std::size_t i = 0; i < network_slices.size(); ++i) {
                    if (!same_sd(nssai_catalog[i], sel.requested->front())) {
                        continue;
                    }
                    if (const auto id = network_slices[i].value("nsi_id", ""); !id.empty()) {
                        result->nsiInformation->nsiId = id;
                    }
                    if (const auto nrf = network_slices[i].value("nrf_disc_uri", "");
                        !nrf.empty()) {
                        result->nsiInformation->nrfId = nrf;
                    }
                }
            }
            if (for_partner) {
                result->nsiInformation->nrfId = partner_nrf + "/nnrf-disc/v1";
            }
            if (result->snssaiInfoRspData.has_value()) {
                for (std::size_t i = 0; i < network_slices.size(); ++i) {
                    const auto id = network_slices[i].value("nsi_id", "");
                    const auto key = nssf::snssai_key(nssai_catalog[i]);
                    if (!id.empty() && result->snssaiInfoRspData->contains(key)) {
                        (*result->snssaiInfoRspData)[key]["nsiIds"] = json::array({id});
                    }
                }
            }
            if (nsag) {
                auto infos = nssf::nsag_infos(availability_store.list_all(),
                                              nssf::usable_slices(nssai_catalog, sel));
                if (!infos.empty()) {
                    result->nsagInfos = std::move(infos);
                }
            }
            const auto features = req.query_params.find("supported-features");
            result->supportedFeatures = nssf::common_features(
                features == req.query_params.end() ? std::nullopt
                                                   : std::optional<std::string>(features->second),
                kSelectionFeatures);
            return sbi_core::http2::Response::json(200, json(*result).dump());
        });

    // --- Nnssf_NSSAIAvailability: nssai-availability/subscriptions (registered before the
    // {nfId}-parametrized routes below; no real segment-count+method collision exists between
    // them here, but literal-before-wildcard stays the project's own defensive convention -- see
    // docs/DECISIONS.md ADR-0168/ADR-0169). ---

    server.add_route(
        "POST",
        std::string(kNssaiAvailApiRoot) + "/nssai-availability/subscriptions",
        [&subscription_store, &sub_create_counter, &self_base](
            const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NssfEventSubscriptionCreateData>(
                req, err);
            if (!body.has_value()) {
                return err;
            }

            sub_create_counter->Add(1);
            const auto id = subscription_store.create(json(*body));

            sbi_gen::NssfEventSubscriptionCreatedData created;
            created.subscriptionId = id;
            created.expiry = body->expiry;
            created.supportedFeatures =
                nssf::common_features(body->supportedFeatures, kAvailabilityFeatures);

            sbi_core::http2::Response resp;
            resp.status = 201;
            resp.headers.emplace("content-type", "application/json");
            resp.headers.emplace("location",
                                 self_base + kNssaiAvailApiRoot +
                                     "/nssai-availability/subscriptions/" + id);
            resp.body = json(created).dump();
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kNssaiAvailApiRoot) + "/nssai-availability/subscriptions/{subscriptionId}",
        [&subscription_store, &sub_delete_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            if (!subscription_store.remove(id)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            sub_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "PATCH",
        std::string(kNssaiAvailApiRoot) + "/nssai-availability/subscriptions/{subscriptionId}",
        [&subscription_store, &sub_patch_counter](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            json patch_ops;
            try {
                patch_ops = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            auto patched = subscription_store.patch(id, patch_ops, [](const json& j) {
                (void)j.get<sbi_gen::NssfEventSubscriptionCreateData>();
            });
            if (!patched.has_value() && patched.error() == nssf::PatchFailure::Unappliable) {
                return sbi_core::http2::problem_response(
                    400,
                    "Bad Request",
                    "the JSON Patch cannot be applied to subscription " + id,
                    "INVALID_MSG_FORMAT");
            }
            if (!patched.has_value()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "No subscription " + id, "SUBSCRIPTION_NOT_FOUND");
            }
            sub_patch_counter->Add(1);

            sbi_gen::NssfEventSubscriptionCreatedData created;
            created.subscriptionId = id;
            const auto now = patched->get<sbi_gen::NssfEventSubscriptionCreateData>();
            created.expiry = now.expiry;
            created.supportedFeatures =
                nssf::common_features(now.supportedFeatures, kAvailabilityFeatures);
            return sbi_core::http2::Response::json(200, json(created).dump());
        });

    // --- Nnssf_NSSAIAvailability: nssai-availability/{nfId} ---

    server.add_route(
        "PUT",
        std::string(kNssaiAvailApiRoot) + "/nssai-availability/{nfId}",
        [&availability_store,
         &subscription_store,
         &notify_client,
         &slice_table,
         &slice_restrictions,
         &avail_put_counter](const sbi_core::http2::Request& req) {
            const auto nf_id = req.path_params.at("nfId");
            sbi_core::http2::Response err;
            auto body = sbi_core::http2::parse_json_body<sbi_gen::NssaiAvailabilityInfo>(req, err);
            if (!body.has_value()) {
                return err;
            }

            avail_put_counter->Add(1);
            const json info = *body;
            const bool changed = availability_store.put(nf_id, info);
            return availability_changed(notify_client,
                                        subscription_store,
                                        slice_table.now()->snssais,
                                        *slice_restrictions.now(),
                                        nf_id,
                                        info,
                                        changed);
        });

    server.add_route(
        "PATCH",
        std::string(kNssaiAvailApiRoot) + "/nssai-availability/{nfId}",
        [&availability_store,
         &subscription_store,
         &notify_client,
         &slice_table,
         &slice_restrictions,
         &avail_patch_counter](const sbi_core::http2::Request& req) {
            const auto nf_id = req.path_params.at("nfId");
            json patch_ops;
            try {
                patch_ops = json::parse(req.body);
            } catch (const json::parse_error& e) {
                return sbi_core::http2::problem_response(
                    400, "Malformed JSON", e.what(), "INVALID_MSG_FORMAT");
            }
            auto patched = availability_store.patch(nf_id, patch_ops, [](const json& j) {
                (void)j.get<sbi_gen::NssaiAvailabilityInfo>();
            });
            if (!patched.has_value()) {
                if (patched.error() == nssf::PatchFailure::Unappliable) {
                    // ADR-0802: the resource exists; the JSON Patch cannot be applied to it.
                    return sbi_core::http2::problem_response(
                        400,
                        "Bad Request",
                        "the JSON Patch cannot be applied to the NSSAI availability data of nfId " +
                            nf_id,
                        "INVALID_MSG_FORMAT");
                }
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No NSSAI availability data for nfId " +
                                                             nf_id,
                                                         "RESOURCE_NOT_FOUND");
            }
            avail_patch_counter->Add(1);
            return availability_changed(notify_client,
                                        subscription_store,
                                        slice_table.now()->snssais,
                                        *slice_restrictions.now(),
                                        nf_id,
                                        *patched);
        });

    server.add_route(
        "DELETE",
        std::string(kNssaiAvailApiRoot) + "/nssai-availability/{nfId}",
        [&availability_store, &avail_delete_counter](const sbi_core::http2::Request& req) {
            const auto nf_id = req.path_params.at("nfId");
            if (!availability_store.remove(nf_id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "No NSSAI availability data for nfId " +
                                                             nf_id,
                                                         "RESOURCE_NOT_FOUND");
            }
            avail_delete_counter->Add(1);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // --- Nnssf_NSSAIAvailability: bare nssai-availability (capability discovery only) ---

    server.add_route("OPTIONS",
                     std::string(kNssaiAvailApiRoot) + "/nssai-availability",
                     [](const sbi_core::http2::Request& req) {
                         sbi_core::http2::Response resp;
                         resp.status = 200;
                         resp.headers.emplace("accept-encoding", "identity");
                         return resp;
                     });

    // ADR-0757: joined (after a stop request) when main() returns, before the exit handlers run.
    std::jthread nrf_lifecycle(run_nrf_lifecycle,
                               nssf_instance_id,
                               nrf_base,
                               profile_ipv4,
                               port,
                               config.value("inter_plmn_fqdn", std::string{}));

    std::jthread load_poller;
    if (slice_load_settings->enabled) {
        load_poller = std::jthread([&](const std::stop_token& stop) {
            slice_load.run(
                stop, notify_client, [&slice_table] { return slice_table.now()->snssais; });
        });
    }

    server.set_interceptor([&networks](const auto& req, const auto& route, const auto& next) {
        const auto handle = [&] {
            try {
                return next(req);
            } catch (const BadQueryParam& bad) {
                return sbi_core::http2::problem_response(400,
                                                         "Query parameter cannot be read",
                                                         bad.name + " is not what the API defines",
                                                         "OPTIONAL_QUERY_PARAM_INCORRECT",
                                                         {sbi_core::invalid_query_param(bad.name)});
            }
        };
        const auto network = networks.sent_by_network(req);
        if (network.empty()) {
            return handle();
        }
        const auto plmn_id = sbi_core::roaming::plmn_of_network_id(network);
        if (!plmn_id.has_value() || networks.partner(*plmn_id) == nullptr ||
            route != std::string(kNsSelectionApiRoot) + "/network-slice-information") {
            return sbi_core::http2::problem_response(
                403, "Forbidden", "not for network " + network, std::nullopt);
        }
        return handle();
    });
    // ADR-0935: a slice manager reads and changes the slices of this NSSF (TS 28.541 5.3.11).
    mns::ManagementSettings management;
    checked("management", [&] {
        management =
            mns::parse_management(config.value("management", json::object()), "NssfFunction");
        if (networks.home_plmns.empty()) {
            throw std::invalid_argument("home_plmns is empty");
        }
    });
    const auto own_plmn = networks.home_plmns.front();
    mns::ManagedFunction managed(
        management.dn,
        "pLMNInfoList",
        [&slice_table, &own_plmn] {
            return json{
                {"pLMNInfoList", mns::plmn_info_list(own_plmn, json(slice_table.now()->snssais))}};
        },
        [&slice_table, &own_plmn](const json& attributes) -> mns::Result<void> {
            const auto list =
                mns::snssais_of(attributes.at("pLMNInfoList"), own_plmn, "pLMNInfoList");
            if (!list.has_value()) {
                return tl::make_unexpected(list.error());
            }
            const auto before = slice_table.now();
            json entries = json::array(); // a slice that stays keeps its NSI ID and NRF
            for (const auto& snssai : *list) {
                const auto known = std::ranges::find_if(before->entries, [&](const json& entry) {
                    return nssf::snssai_key(entry.at("sNssai").get<sbi_gen::Snssai>()) ==
                           nssf::snssai_key(snssai.get<sbi_gen::Snssai>());
                });
                entries.push_back(known != before->entries.end() ? *known
                                                                 : json{{"sNssai", snssai}});
            }
            slice_table.set(SliceTable::of(std::move(entries)));
            spdlog::info("nssf: a manager set the slices to {}", json(*list).dump());
            return {};
        });
    if (!management.managers.empty()) {
        mns::add_prov_routes(server,
                             managed,
                             management.managers,
                             "https://" + profile_ipv4 + ":" + std::to_string(port));
    }
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("nssf: listening on https://{}:{} (TLS 1.3 + mTLS)", sbi_bind_address, port);
    spdlog::info("nssf: Prometheus metrics at http://{}/metrics", metrics_bind_address);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
