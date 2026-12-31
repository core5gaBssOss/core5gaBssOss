// NSSAAF, TS 23.501 V19.8.0 6.2.17, TS 29.526 V19.4.0 (ADR-0907): the login of a phone at a slice
// with the AAA server of the slice's owner. Nnssaaf_NSSAA is generated from
// specs/5G_APIs-REL-19/TS29526_Nnssaaf_NSSAA.yaml. Towards the AAA server it speaks RADIUS, TS
// 29.561 V19.7.0 clause 16. Nnssaaf_AIW (N83, ADR-0908), from TS29526_Nnssaaf_AIW.yaml: the
// primary authentication of a phone with the AAA server of its credentials holder, TS 33.501
// V19.7.0 I.2.2.2.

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
#include "sbi_core/uri.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>

#include "TS29526_Nnssaaf_AIW.hpp"
#include "TS29526_Nnssaaf_NSSAA.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "nf_config/nf_config.hpp"
#include "slice_logins.hpp"
#include "withdrawals.hpp"

namespace {

using nlohmann::json;
using nssaaf::SliceLogins;
using sbi_core::http2::problem_response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kPrimaryLogins = "/nnssaaf-aiw/v1/authentications";
constexpr const char* kLogins = "/nnssaaf-nssaa/v1/slice-authentications";

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       std::uint16_t port) {
    sbi_core::http2::Client http_client({.cert_path = CERTS_DIR "/nssaaf/cert.pem",
                                         .key_path = CERTS_DIR "/nssaaf/key.pem",
                                         .ca_path = CERTS_DIR "/ca/ca.crt",
                                         .verify = {}});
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
    // ADR-0499 phase 3.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);

    constexpr int kHeartbeatSeconds = 30;
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "NSSAAF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        {"nfServices",
         json::array(
             {sbi_core::nrf::service_entry("nnssaaf-nssaa", "v1", "1.3.0", profile_ipv4, port),
              sbi_core::nrf::service_entry("nnssaaf-aiw", "v1", "1.2.0", profile_ipv4, port)})},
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
        const auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("nssaaf: registered with NRF (HTTP {})", put_resp->status);
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("nssaaf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .profile = profile,
                                   .log_name = "nssaaf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// The `aaa_servers` of a slice or a realm. Throws when a setting cannot be used.
std::vector<nssaaf::AaaServer> read_servers(const json& item) {
    std::vector<nssaaf::AaaServer> out;
    for (const auto& server : item.at("aaa_servers")) {
        const auto name = server.at("secret_file").get<std::string>();
        const auto path = name.starts_with('/') ? name : std::string(CERTS_DIR) + "/" + name;
        std::ifstream file(path);
        std::string secret;
        if (!std::getline(file, secret) || secret.empty()) {
            throw std::runtime_error("no secret in " + path);
        }
        out.push_back({.host = server.at("host").get<std::string>(),
                       .port = server.value("port", std::uint16_t{1812}),
                       .secret = {secret.begin(), secret.end()}});
    }
    if (out.empty()) {
        throw std::runtime_error("no aaa_servers for " + item.dump());
    }
    return out;
}

std::vector<nssaaf::RealmAaa> read_realms(const json& config) {
    std::vector<nssaaf::RealmAaa> out;
    for (const auto& item : config) {
        out.push_back(
            {.realm = item.at("realm").get<std::string>(), .servers = read_servers(item)});
        if (out.back().realm.empty()) {
            throw std::runtime_error("a realm without a name");
        }
    }
    return out;
}

std::vector<nssaaf::SliceAaa> read_slices(const json& config) {
    std::vector<nssaaf::SliceAaa> out;
    for (const auto& item : config) {
        nssaaf::SliceAaa entry;
        const auto slice = nssaaf::slice_from_json(item);
        if (!slice.has_value()) {
            throw std::runtime_error("not an S-NSSAI: " + item.dump());
        }
        entry.slice = *slice;
        entry.servers = read_servers(item);
        out.push_back(std::move(entry));
    }
    return out;
}

// Tells the AMF of the UE that the slice is taken back: TS 23.502 4.2.9.4 steps 3 and 4.
class AmfNotices {
public:
    AmfNotices(sbi_core::http2::Client& client, std::string udm_base, std::string nrf_base)
        : client_(client), udm_base_(std::move(udm_base)), nrf_base_(std::move(nrf_base)) {}

    // False: it could not be done now.
    bool revoke(const std::string& gpsi, const nssaaf::radius::SliceId& slice) {
        std::set<std::pair<std::string, std::string>> amfs;                     // with the SUPI
        for (const char* access : {"amf-3gpp-access", "amf-non-3gpp-access"}) { // N59
            const auto answer =
                get(udm_base_ + "/nudm-uecm/v1/" + sbi_core::uri::encode_path_segment(gpsi) +
                    "/registrations/" + access);
            if (!answer.has_value()) {
                return false;
            }
            if (answer->is_object() && answer->contains("amfInstanceId")) {
                amfs.emplace(answer->at("amfInstanceId").get<std::string>(),
                             answer->value("supi", ""));
            }
        }
        if (amfs.empty()) {
            spdlog::info("nssaaf: withdrawal for a UE that is not registered");
        }
        bool all = true;
        for (const auto& [amf, supi] : amfs) {
            all = notify(amf, supi, gpsi, slice) && all;
        }
        return all;
    }

private:
    // Null when there is no such thing; nothing when nobody answers.
    std::optional<json> get(const std::string& url) {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = url;
        const auto resp = client_.send(req);
        if (resp.has_value() && resp->status == 404) {
            return std::make_optional<json>();
        }
        if (!resp.has_value() || resp->status != 200) {
            spdlog::error("nssaaf: {}: {}",
                          url.substr(0, url.find('?')),
                          resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
            return std::nullopt;
        }
        auto body = json::parse(resp->body, nullptr, false);
        if (body.is_discarded()) {
            return std::nullopt;
        }
        return std::make_optional<json>(std::move(body));
    }

    // The callback URI is the default one of the AMF's profile.
    std::optional<std::string> callback_of(const std::string& amf) {
        const auto found = get(nrf_base_ +
                               "/nnrf-disc/v1/nf-instances?target-nf-type=AMF"
                               "&requester-nf-type=NSSAAF&target-nf-instance-id=" +
                               sbi_core::uri::encode_query_value(amf));
        if (!found.has_value() || !found->is_object()) {
            return std::nullopt;
        }
        for (const auto& profile : found->value("nfInstances", json::array())) {
            if (profile.value("nfInstanceId", "") != amf) {
                continue;
            }
            for (const auto& entry :
                 profile.value("defaultNotificationSubscriptions", json::array())) {
                if (entry.value("notificationType", "") == "NSSAA_REVOC_NOTIFICATION") {
                    return entry.value("callbackUri", "");
                }
            }
        }
        return std::nullopt;
    }

    bool notify(const std::string& amf,
                const std::string& supi,
                const std::string& gpsi,
                const nssaaf::radius::SliceId& slice) {
        const auto uri = callback_of(amf);
        if (!uri.has_value() || uri->empty()) {
            spdlog::error("nssaaf: AMF {} has no callback for a withdrawal at the NRF", amf);
            return false;
        }
        json body{
            {"notifType", "SLICE_REVOCATION"}, {"gpsi", gpsi}, {"snssai", nssaaf::to_json(slice)}};
        if (!supi.empty()) {
            body["supi"] = supi;
        }
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = *uri;
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
        const auto resp = client_.send(req);
        // 404: the AMF does not have the UE any more, so not the slice either.
        if (resp.has_value() && (resp->status == 204 || resp->status == 404)) {
            return true;
        }
        spdlog::error("nssaaf: AMF {}: {}",
                      amf,
                      resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return false;
    }

    sbi_core::http2::Client& client_;
    const std::string udm_base_, nrf_base_;
};

// Table 6.1.7.3-1 of TS 29.526.
sbi_core::http2::Response refused(SliceLogins::Refusal why) {
    using Refusal = SliceLogins::Refusal;
    switch (why) {
        case Refusal::NoSuchLogin:
            return problem_response(404, "Not Found", "no such login", "CONTEXT_NOT_FOUND");
        case Refusal::SliceNotServed:
            return problem_response(
                403, "Forbidden", "no AAA server for this slice and UE", "SLICE_AUTH_REJECTED");
        case Refusal::RealmNotServed:
            return problem_response(
                404, "Not Found", "no AAA server for the realm of this SUPI", "USER_NOT_FOUND");
        case Refusal::Unreachable:
            return problem_response(504,
                                    "Gateway Timeout",
                                    "the AAA server cannot be reached",
                                    "UPSTREAM_SERVER_ERROR");
        case Refusal::NoAnswer:
            return problem_response(
                504, "Gateway Timeout", "the AAA server does not answer", "TIMED_OUT_REQUEST");
        case Refusal::TooMany:
            return problem_response(
                503, "Service Unavailable", "too many logins at once", "NF_CONGESTION");
        case Refusal::NotEap:
            break;
    }
    return problem_response(400, "Bad Request", "not an EAP response", "MANDATORY_IE_INCORRECT");
}

std::string text_of(const nssaaf::radius::Bytes& eap) {
    return aka_crypto::eap::base64_encode(eap);
}

} // namespace

int main() {
    sbi_core::init_logging("nssaaf");
    sbi_core::init_tracing("nssaaf");
    const auto config = nf_config::load("nssaaf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "NSSAAF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "NSSAAF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "NSSAAF_NRF_BASE_URL");
    const auto udm_base =
        nf_config::require<std::string>(config, "udm_base_url", "NSSAAF_UDM_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "NSSAAF_SELF_BASE_URL");
    const auto radius_bind = nf_config::require<std::string>(config, "radius_bind_address");
    const auto radius_port = nf_config::require<unsigned short>(config, "radius_disconnect_port");

    SliceLogins::Settings settings;
    settings.nas_identifier = nf_config::require<std::string>(config, "radius_nas_identifier");
    settings.times.answer =
        std::chrono::milliseconds(nf_config::require<int>(config, "radius_timeout_ms"));
    settings.times.attempts = nf_config::require<int>(config, "radius_attempts");
    settings.keep = std::chrono::seconds(nf_config::require<int>(config, "login_seconds"));
    settings.most = nf_config::require<std::size_t>(config, "max_logins");
    try {
        settings.slices = read_slices(nf_config::require<json>(config, "slices"));
        settings.realms = read_realms(config.value("realms", json::array()));
    } catch (const std::exception& e) {
        spdlog::critical("nssaaf: slices or realms: {}", e.what());
        return 1;
    }
    if (settings.times.answer.count() < 1 || settings.times.attempts < 1 ||
        settings.keep.count() < 1 || settings.most < 1 || settings.nas_identifier.empty() ||
        settings.nas_identifier.size() > 253) {
        spdlog::critical("nssaaf: radius_timeout_ms, radius_attempts, login_seconds, max_logins or "
                         "radius_nas_identifier cannot be used");
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "nssaaf",
        nf_config::require<std::string>(config, "advertised_ipv4", "NSSAAF_ADVERTISED_IPV4"),
        nrf_base);

    sbi_core::init_metrics(metrics_bind_address);
    auto logins_total = sbi_core::get_meter("nssaaf")->CreateUInt64Counter(
        "nssaaf_slice_logins_total", "Slice logins that ended, by result");
    auto primary_total = sbi_core::get_meter("nssaaf")->CreateUInt64Counter(
        "nssaaf_primary_logins_total", "Primary authentications that ended, by result");
    auto withdrawals_total = sbi_core::get_meter("nssaaf")->CreateUInt64Counter(
        "nssaaf_slice_withdrawals_total", "Withdrawals by AAA servers, by result");

    const std::string instance_id = sbi_core::generate_uuid_v4();
    const sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/nssaaf/cert.pem",
        .key_path = CERTS_DIR "/nssaaf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client client(tls);
    AmfNotices amf_notices(client, udm_base, nrf_base);
    const auto slices = settings.slices;
    SliceLogins logins(std::move(settings));

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, tls);
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "NSSAAF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }

    const auto count = [&](const char* result) { logins_total->Add(1, {{"result", result}}); };
    const auto wrong = [](const char* attribute) {
        return problem_response(
            400,
            "Bad Request",
            std::string(attribute) + " cannot be read",
            "MANDATORY_IE_INCORRECT",
            {sbi_core::InvalidParam{"/" + std::string(attribute), "malformed"}});
    };

    server.add_route("POST", kLogins, [&](const sbi_core::http2::Request& req) {
        // EapMessage is nullable: the UE was not asked for its EAP identity.
        auto plain = json::parse(req.body, nullptr, false);
        auto request = req;
        if (plain.is_object() && plain.contains("eapIdRsp") && plain.at("eapIdRsp").is_null()) {
            plain["eapIdRsp"] = "";
            request.body = plain.dump();
        }
        sbi_core::http2::Response err;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::SliceAuthInfo>(request, err);
        if (!body.has_value()) {
            return err;
        }
        const auto slice = nssaaf::slice_from_json(json(body->snssai));
        const auto eap = aka_crypto::eap::base64_decode(body->eapIdRsp);
        if (!slice.has_value() || !eap.has_value()) {
            return wrong(slice.has_value() ? "eapIdRsp" : "snssai");
        }
        const auto step = logins.begin(body->gpsi, *slice, *eap);
        if (!step.has_value()) {
            count("not_done");
            return refused(step.error());
        }
        if (step->result != SliceLogins::Result::Goes_On) {
            count("failure");
            return problem_response(403,
                                    "Forbidden",
                                    "the AAA server rejects the UE for this slice",
                                    "SLICE_AUTH_REJECTED");
        }
        sbi_gen::SliceAuthContext out;
        out.gpsi = body->gpsi;
        out.snssai = body->snssai;
        out.authCtxId = step->id;
        out.eapMessage = text_of(step->eap);
        auto resp = sbi_core::http2::Response::json(201, json(out).dump());
        resp.headers.emplace("location", self_base + kLogins + "/" + step->id);
        return resp;
    });

    server.add_route(
        "PUT", std::string(kLogins) + "/{authCtxId}", [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::SliceAuthConfirmationData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto slice = nssaaf::slice_from_json(json(body->snssai));
            const auto eap = aka_crypto::eap::base64_decode(body->eapMessage);
            if (!slice.has_value() || !eap.has_value()) {
                return wrong(slice.has_value() ? "eapMessage" : "snssai");
            }
            const auto step =
                logins.go_on(req.path_params.at("authCtxId"), body->gpsi, *slice, *eap);
            if (!step.has_value()) {
                count("not_done");
                return refused(step.error());
            }
            sbi_gen::SliceAuthConfirmationResponse out;
            out.gpsi = body->gpsi;
            out.snssai = body->snssai;
            out.eapMessage = text_of(step->eap);
            if (step->result != SliceLogins::Result::Goes_On) {
                const bool success = step->result == SliceLogins::Result::Success;
                count(success ? "success" : "failure");
                out.authResult.emplace().value =
                    success ? sbi_gen::AuthStatus::EAP_SUCCESS : sbi_gen::AuthStatus::EAP_FAILURE;
            }
            return sbi_core::http2::Response::json(200, json(out).dump());
        });

    // Nnssaaf_AIW, TS 29.526 5.3.2.2.
    const auto primary_count = [&](const char* result) {
        primary_total->Add(1, {{"result", result}});
    };
    server.add_route("POST", kPrimaryLogins, [&](const sbi_core::http2::Request& req) {
        sbi_core::http2::Response err;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::AuthInfo>(req, err);
        if (!body.has_value()) {
            return err;
        }
        const auto eap = aka_crypto::eap::base64_decode(body->eapIdRsp.value_or(""));
        if (!eap.has_value()) {
            return wrong("eapIdRsp");
        }
        const auto step = logins.begin_primary(body->supi, *eap);
        if (!step.has_value()) {
            primary_count("not_done");
            return refused(step.error());
        }
        if (step->result != SliceLogins::Result::Goes_On) {
            primary_count("failure"); // the EAP message says so, AuthContext has no result
        }
        sbi_gen::AuthContext out;
        out.supi = body->supi;
        out.authCtxId = step->id;
        out.eapMessage = text_of(step->eap);
        auto resp = sbi_core::http2::Response::json(201, json(out).dump());
        resp.headers.emplace("location", self_base + kPrimaryLogins + "/" + step->id);
        return resp;
    });
    server.add_route(
        "PUT",
        std::string(kPrimaryLogins) + "/{authCtxId}",
        [&](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response err;
            const auto body =
                sbi_core::http2::parse_json_body<sbi_gen::AuthConfirmationData>(req, err);
            if (!body.has_value()) {
                return err;
            }
            const auto eap = aka_crypto::eap::base64_decode(body->eapMessage);
            if (!eap.has_value()) {
                return wrong("eapMessage");
            }
            const auto step =
                logins.go_on_primary(req.path_params.at("authCtxId"), body->supi, *eap);
            if (!step.has_value()) {
                primary_count("not_done");
                return refused(step.error());
            }
            sbi_gen::AuthConfirmationResponse out;
            out.supi = body->supi;
            out.eapMessage = text_of(step->eap);
            if (step->result == SliceLogins::Result::Success) {
                out.supi = step->supi;
                out.msk = aka_crypto::to_hex(step->msk);
            }
            if (step->result != SliceLogins::Result::Goes_On) {
                const bool success = step->result == SliceLogins::Result::Success;
                primary_count(success ? "success" : "failure");
                out.authResult.emplace().value =
                    success ? sbi_gen::AuthStatus::EAP_SUCCESS : sbi_gen::AuthStatus::EAP_FAILURE;
            }
            return sbi_core::http2::Response::json(200, json(out).dump());
        });

    std::unique_ptr<nssaaf::Withdrawals> withdrawals;
    if (radius_port != 0) {
        try {
            withdrawals = std::make_unique<nssaaf::Withdrawals>(
                radius_bind,
                radius_port,
                slices,
                [&](const std::string& gpsi, const nssaaf::radius::SliceId& slice) {
                    const bool done = amf_notices.revoke(gpsi, slice);
                    withdrawals_total->Add(1, {{"result", done ? "done" : "failed"}});
                    return done ? std::nullopt
                                : std::optional<std::uint32_t>(nssaaf::kResourcesUnavailable);
                });
        } catch (const std::exception& e) {
            spdlog::critical("nssaaf: {}", e.what());
            return 1;
        }
    }

    const std::jthread nrf_lifecycle(
        run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4, std::uint16_t{port});
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info(
        "nssaaf: {} slice(s), listening on https://{}:{}", slices.size(), bind_address, port);
    sbi_core::run_multi_threaded(ioc);
    withdrawals.reset();
    return 0;
}
