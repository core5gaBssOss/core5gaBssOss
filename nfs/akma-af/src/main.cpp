// ADR-0906: an application of the operator that knows its customers by AKMA (TS 33.535): a UE signs
// in with a key from its 5G registration, without a password, and reads its own balance. It is the
// internal AF of reference point N62. No API of a 3GPP YAML is served here: Ua* is HTTP Digest in
// TLS (TS 33.535 B.1.2, TS 24.109 annex K), and the resource is TMF654's `bucket`
// (TMF654_PrepayBalanceManagement), read at bss/balance-management. The AAnF is asked over
// Naanf_AKMA, TS 29.535, specs/5G_APIs-REL-19/TS29535_Naanf_AKMA.yaml.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>

#include "app_keys/key_source.hpp"
#include "digest_auth.hpp"
#include "nf_config/nf_config.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake"
#endif

constexpr const char* kBuckets = "/tmf-api/prepayBalanceManagement/v4/bucket";
// ADR-0911: this project's own path, not one of 3GPP: how a messaging system asks a Push-NAF for
// the GBA Push Information of a phone is open in TS 33.223.
constexpr const char* kPush = "/gba-push/v1/keys";

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4) {
    sbi_core::http2::TlsConfig client_tls{
        .cert_path = CERTS_DIR "/akma-af/cert.pem",
        .key_path = CERTS_DIR "/akma-af/key.pem",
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
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);

    constexpr int kHeartbeatSeconds = 30;
    json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "AF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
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
        auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("akma-af: registered with NRF (HTTP {})", put_resp->status);
            // ADR-0499: a token refused before NFRegister is asked for again now.
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("akma-af: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }

    // TS 29.510 5.2.2.3.2; registers again if the NRF no longer knows this instance (ADR-0506).
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .profile = profile,
                                   .log_name = "akma-af",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// What the customer sees of a TMF654 Bucket. The rest names other people: a shared bucket lists its
// members.
json for_customer(const json& bucket) {
    json out = json::object();
    for (const char* name : {"id",
                             "name",
                             "isShared",
                             "remainingValue",
                             "reservedValue",
                             "status",
                             "usageType",
                             "validFor"}) {
        if (bucket.contains(name)) {
            out[name] = bucket.at(name);
        }
    }
    return out;
}

// The buckets of the UE's own and the one it shares; none when they cannot be read.
std::optional<json>
buckets_of(sbi_core::http2::Client& client, const std::string& base, const std::string& supi) {
    json out = json::array();
    std::set<std::string> seen;
    for (const char* filter : {"logicalResource.id", "relatedParty.id"}) {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = base + kBuckets + "?" + filter + "=" + sbi_core::uri::encode_query_value(supi);
        const auto resp = client.send(req);
        if (!resp.has_value() || resp->status != 200) {
            spdlog::error("akma-af: balance-management: {}",
                          resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
            return std::nullopt;
        }
        const auto list = json::parse(resp->body, nullptr, false);
        if (!list.is_array()) {
            return std::nullopt;
        }
        for (const auto& bucket : list) {
            if (bucket.is_object() && seen.insert(bucket.value("id", "")).second) {
                out.push_back(for_customer(bucket));
            }
        }
    }
    return out;
}

} // namespace

int main() {
    sbi_core::init_logging("akma-af");
    sbi_core::init_tracing("akma-af");
    const auto config = nf_config::load("akma-af", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "AKMA_AF_NRF_BASE_URL");
    const auto aanf_base =
        nf_config::require<std::string>(config, "aanf_base_url", "AKMA_AF_AANF_BASE_URL");
    const auto balance_base = nf_config::require<std::string>(
        config, "balance_management_base_url", "AKMA_AF_BALANCE_MANAGEMENT_BASE_URL");
    const auto fqdn = nf_config::require<std::string>(config, "fqdn", "AKMA_AF_FQDN");
    const auto realm = nf_config::require<std::string>(config, "realm_prefix") + "@" + fqdn;
    const auto keep = nf_config::require<int>(config, "context_seconds");
    const auto nonce_seconds = nf_config::require<int>(config, "nonce_seconds");
    const auto timeout = nf_config::require<int>(config, "timeout_ms");
    if (fqdn.empty() || realm.find_first_of("\"\\") != std::string::npos || keep < 1 ||
        nonce_seconds < 1 || timeout < 1) {
        spdlog::critical(
            "akma-af: fqdn, realm_prefix, context_seconds, nonce_seconds or timeout_ms "
            "cannot be used");
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "akma-af",
        nf_config::require<std::string>(config, "advertised_ipv4", "AKMA_AF_ADVERTISED_IPV4"),
        nrf_base);

    sbi_core::init_metrics(metrics_bind_address);
    auto sign_ins = sbi_core::get_meter("akma-af")->CreateUInt64Counter(
        "akma_af_requests_total", "Requests with AKMA credentials by result");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    const sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/akma-af/cert.pem",
        .key_path = CERTS_DIR "/akma-af/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    akma_af::DigestAuth digest_auth(realm, std::chrono::seconds(nonce_seconds));
    // ADR-0911: UEs that have GBA instead of AKMA. TS 24.109 5.2.2.1: this realm says so to the UE.
    const auto gba_bsf_base =
        nf_config::require<std::string>(config, "gba_bsf_base_url", "AKMA_AF_GBA_BSF_BASE_URL");
    akma_af::DigestAuth gba_auth("3GPP-bootstrapping@" + fqdn, std::chrono::seconds(nonce_seconds));
    app_keys::GbaKeySource gba_keys(gba_bsf_base,
                                    nrf_base,
                                    instance_id,
                                    fqdn,
                                    std::chrono::seconds(keep),
                                    std::chrono::milliseconds(timeout),
                                    tls);
    app_keys::KeySource keys(aanf_base,
                             nrf_base,
                             instance_id,
                             fqdn,
                             std::chrono::seconds(keep),
                             std::chrono::milliseconds(timeout),
                             tls);
    sbi_core::http2::Client balances(tls);
    balances.set_timeouts(std::chrono::milliseconds(timeout), std::chrono::milliseconds(timeout));

    boost::asio::io_context ioc;
    // TS 33.535 B.1.2 and TS 33.222 5.3.0 step 1: a UE has no certificate.
    auto server_tls = tls;
    server_tls.require_client_cert = false;
    sbi_core::http2::Server server(ioc, bind_address, port, server_tls);
    server.set_nf_instance_id(instance_id);
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }

    server.add_route(
        "GET",
        kBuckets,
        [&](const sbi_core::http2::Request& req) {
            using Verdict = akma_af::DigestAuth::Verdict;
            const auto now = std::chrono::system_clock::now();
            const auto header = req.headers.find("authorization");
            const auto digest =
                header == req.headers.end() ? std::nullopt : akma_af::parse_digest(header->second);
            const akma_af::DigestRequest request{
                .method = req.method, .target = req.path, .body = req.body};
            const auto b_tid =
                digest && !gba_bsf_base.empty() ? gba_auth.user_of(*digest, request) : std::nullopt;
            // TS 24.109 5.2.1: the UE says in User-Agent that it has GBA.
            const auto agent = req.headers.find("user-agent");
            const bool gba =
                b_tid.has_value() || (!gba_bsf_base.empty() && agent != req.headers.end() &&
                                      agent->second.find("3gpp-gba") != std::string::npos);
            auto& auth = gba ? gba_auth : digest_auth;
            // TS 33.222 5.3.0 step 3.
            const auto challenge = [&](bool stale) {
                auto resp = sbi_core::http2::problem_response(401,
                                                              "Unauthorized",
                                                              gba ? "sign in with GBA credentials"
                                                                  : "sign in with AKMA credentials",
                                                              std::nullopt);
                resp.headers.emplace("www-authenticate", auth.challenge(stale, now));
                return resp;
            };
            const auto count = [&](const char* result) { sign_ins->Add(1, {{"result", result}}); };
            if (header == req.headers.end()) {
                return challenge(false);
            }
            const auto a_kid = digest && !gba ? digest_auth.user_of(*digest, request) : b_tid;
            if (!a_kid.has_value()) {
                count("bad_request");
                return challenge(false);
            }
            const auto protocol = app_keys::digest_protocol(req.tls_cipher_suite);
            const auto context = gba ? gba_keys.get(*a_kid, protocol) : keys.get(*a_kid, protocol);
            if (!context.has_value()) {
                // Step 6: an answer without the realm, so that the UE does not try again with the
                // same key.
                count("no_key");
                spdlog::warn("akma-af: no key for {}: {}",
                             gba ? "a B-TID" : "an A-KID",
                             context.error().why);
                if (context.error().renew) {
                    return challenge(false); // TS 24.109 5.2.5: the UE bootstraps again
                }
                return context.error().refused
                           ? sbi_core::http2::problem_response(
                                 403,
                                 "Forbidden",
                                 gba ? "GBA is not possible for this B-TID"
                                     : "AKMA is not possible for this A-KID",
                                 std::nullopt)
                           : sbi_core::http2::problem_response(503,
                                                               "Service Unavailable",
                                                               "the key cannot be fetched now",
                                                               std::nullopt);
            }
            const auto verdict =
                auth.verify(*digest, request, app_keys::password_of(*context), now);
            if (verdict != Verdict::Ok) {
                count(verdict == Verdict::Stale ? "stale" : "wrong");
                return challenge(verdict == Verdict::Stale);
            }
            count("ok");
            const auto buckets = buckets_of(balances, balance_base, context->supi);
            if (!buckets.has_value()) {
                return sbi_core::http2::problem_response(
                    503, "Service Unavailable", "the balance cannot be read now", std::nullopt);
            }
            auto resp = sbi_core::http2::Response::json(200, buckets->dump());
            resp.headers.emplace("cache-control", "no-store");
            resp.headers.emplace("authentication-info",
                                 akma_af::DigestAuth::authentication_info(
                                     *digest, app_keys::password_of(*context), resp.body));
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    // ADR-0911: the operator's messaging system fetches a key push for one phone and brings it
    // there. On a port of its own: phones have no certificate, and this caller has to have one.
    const auto push_port = nf_config::require<unsigned short>(config, "push_port");
    sbi_core::http2::Server push_server(ioc, bind_address, push_port, tls);
    std::set<std::string> pushers;
    for (const auto& name : nf_config::require<json>(config, "push_callers")) {
        pushers.insert(name.get<std::string>());
    }
    const auto push_seconds = nf_config::require<int>(config, "push_key_seconds");
    if (push_seconds < 1) {
        spdlog::critical("akma-af: push_key_seconds cannot be used");
        return 1;
    }
    push_server.add_route(
        "POST",
        kPush,
        [&, push_seconds](const sbi_core::http2::Request& req) {
            const bool may = pushers.contains(req.peer_cert_cn) ||
                             std::ranges::any_of(req.peer_cert_dns_names, [&](const auto& name) {
                                 return name != "localhost" && pushers.contains(name);
                             });
            if (!may || gba_bsf_base.empty()) {
                return sbi_core::http2::problem_response(
                    403, "Forbidden", "this certificate is not one of push_callers", std::nullopt);
            }
            const auto body = json::parse(req.body, nullptr, false);
            const auto msisdn =
                body.is_object() && body.contains("msisdn") && body.at("msisdn").is_string()
                    ? body.at("msisdn").get<std::string>()
                    : std::string();
            if (msisdn.size() < 5 || msisdn.size() > 15 ||
                msisdn.find_first_not_of("0123456789") != std::string::npos) {
                return sbi_core::http2::problem_response(400,
                                                         "Bad Request",
                                                         "msisdn has to be 5 to 15 digits",
                                                         "MANDATORY_IE_INCORRECT");
            }
            const auto pushed = gba_keys.push(msisdn, std::chrono::seconds(push_seconds));
            sign_ins->Add(1, {{"result", pushed.has_value() ? "pushed" : "not_pushed"}});
            if (!pushed.has_value()) {
                const auto& why = pushed.error();
                spdlog::warn("akma-af: no key to push: {}", why.why);
                return sbi_core::http2::problem_response(why.renew     ? 404
                                                         : why.refused ? 403
                                                                       : 503,
                                                         why.renew     ? "Not Found"
                                                         : why.refused ? "Forbidden"
                                                                       : "Service Unavailable",
                                                         "no key can be pushed to this phone",
                                                         std::nullopt);
            }
            auto resp = sbi_core::http2::Response::json(
                200,
                json{{"gbaPushInfo", pushed->push_info},
                     {"expires", sbi_core::format_rfc3339(pushed->until)}}
                    .dump());
            resp.headers.emplace("cache-control", "no-store");
            return resp;
        },
        sbi_core::http2::RouteAuth::None);

    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4);
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    push_server.start();
    spdlog::info("akma-af: {} listening on https://{}:{}", fqdn, bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
