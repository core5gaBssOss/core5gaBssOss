// nfs/adm: the AIoT Data Management function. The AIOTF asks it for the profiles of Ambient IoT
// devices, for what an application may do with them, and for what authenticates a device
// (ADR-0979).
//
// Stage 2: TS 23.369 V19.5.0 4.5.9 and 7.5, TS 33.369 V19.4.0 5.2 and 6.1. Stage 3: TS 29.369
// V19.2.0 (TS29369_Nadm_DM.yaml, TS29369_Nadm_Sec.yaml); specs/5G_APIs-REL-19, forge.3gpp.org
// REL-19, commit bca84b6.
//
// DISCLOSED, not hidden: the root keys are in a file that the operator provides; how they get into
// a device and into the network is out of the scope of 3GPP (TS 24.369 4.2.1). T-IDs are answered
// with 501: they are derived from a random number that GetTidRequest of this YAML does not have,
// and there is no operation to update a stored one (both come with TS 29.369 V19.3.0).
// Subscriptions to changes of a profile (TS 23.369 7.5.4) are not in the YAML.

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
#include <openssl/rand.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "TS29369_Nadm_DM.hpp"
#include "TS29369_Nadm_Sec.hpp"
#include "aiot/keys.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "device_keys.hpp"
#include "nf_config/nf_config.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/adm/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/adm/CMakeLists.txt)"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kData = "/nadm-dm/v1";
constexpr const char* kSecurity = "/nadm-sec/v1";
constexpr const char* kUdr = "/nudr-dr/v2/aiot-data";

sbi_core::http2::TlsConfig adm_tls() {
    return {.cert_path = CERTS_DIR "/adm/cert.pem",
            .key_path = CERTS_DIR "/adm/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(adm_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "adm",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("adm: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("adm: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

Response unknown_device() {
    return problem_response(404, "Not Found", "the AIoT device is not known", "DATA_NOT_FOUND");
}
Response wrong(const char* attribute, const std::string& why) {
    return problem_response(
        400,
        "Bad Request",
        std::string(attribute) + ": " + why,
        "MANDATORY_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(std::string("/") + attribute), why)});
}

// `Bytes` of TS29571_CommonData.yaml.
std::optional<aiot::Bytes> octets(const json& value) {
    return value.is_string() ? aka_crypto::eap::base64_decode(value.get<std::string>())
                             : std::nullopt;
}

// The UDR, where the profiles are (TS 23.369 4.5.8).
class Profiles {
public:
    explicit Profiles(std::string udr_base) : udr_base_(std::move(udr_base)) {}

    Response ask(const std::string& method, const std::string& path, const json& body = {}) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = udr_base_ + kUdr + path;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json-patch+json");
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        if (!resp.has_value()) {
            spdlog::warn("adm: the UDR did not answer: {}", resp.error());
            return problem_response(
                500, "Internal Server Error", "the UDR did not answer", "SYSTEM_FAILURE");
        }
        if (resp->status == 200) {
            return Response::json(200, resp->body);
        }
        if (resp->status == 204) {
            Response out;
            out.status = 204;
            return out;
        }
        if (resp->status == 404) {
            return problem_response(404, "Not Found", "the UDR has no such data", "DATA_NOT_FOUND");
        }
        spdlog::warn("adm: the UDR answered {} to {} {}", resp->status, method, path);
        return problem_response(
            500, "Internal Server Error", "the UDR did not do it", "SYSTEM_FAILURE");
    }

private:
    const std::string udr_base_;
    sbi_core::http2::Client client_{adm_tls()};
};

// RFC 7396 on the members of a profile, as the RFC 6902 patch that the UDR takes: an object that is
// merged is written whole when it is not there yet, so its members are put into `now`.
json patch_of(json now, const json& merge) {
    auto out = json::array();
    const json before = now;
    now.merge_patch(merge);
    for (const auto& [name, unused] : merge.items()) {
        const auto path = "/" + name;
        if (!now.contains(name)) {
            if (before.contains(name)) {
                out.push_back({{"op", "remove"}, {"path", path}});
            }
        } else if (!before.contains(name) || before.at(name) != now.at(name)) {
            out.push_back({{"op", "add"}, {"path", path}, {"value", now.at(name)}});
        }
    }
    return out;
}

} // namespace

int main() {
    sbi_core::init_logging("adm");
    sbi_core::init_tracing("adm");
    const auto config = nf_config::load("adm", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "ADM_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address =
        nf_config::require<std::string>(config, "metrics_bind_address", "ADM_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "ADM_NRF_BASE_URL");
    const auto udr_base =
        nf_config::require<std::string>(config, "udr_base_url", "ADM_UDR_BASE_URL");
    const auto most_answers = nf_config::require<std::size_t>(config, "max_authentication_vectors");
    // Beside the certificates, which are kept as secrets, too. An absolute path is taken as it is.
    const auto keys_file = std::filesystem::path(CERTS_DIR "/adm") /
                           nf_config::require<std::string>(config, "device_keys_file");
    const auto keys = adm::DeviceKeys::read(keys_file.string());
    if (!keys.has_value() || most_answers < 1) {
        spdlog::critical("adm: the settings cannot be used: {}",
                         keys.has_value() ? "max_authentication_vectors"
                                          : "device_keys_file: " + keys.error());
        return 1;
    }
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "adm",
        nf_config::require<std::string>(config, "advertised_ipv4", "ADM_ADVERTISED_IPV4"),
        nrf_base);

    sbi_core::init_metrics(metrics_bind_address);
    auto requests_total = sbi_core::get_meter("adm")->CreateUInt64Counter(
        "adm_requests_total", "Requests by operation and result");
    const auto instance_id = sbi_core::generate_uuid_v4();
    Profiles profiles(udr_base);
    sbi_core::install_default_token_source(adm_tls(), nrf_base + "/oauth2/token", instance_id);

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, adm_tls());
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "ADM",
            .nf_instance_id = instance_id,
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
                    requests_total->Add(1,
                                        {{"operation", std::string(operation)},
                                         {"result", std::to_string(resp.status)}});
                    return resp;
                });
        };

    // Nadm_DM, TS 29.369 5.2.
    const std::string all = std::string(kData) + "/aiot-device-profile-data";
    const std::string one = all + "/{aiotDevPermId}";
    const auto of_device = [](const Request& req) {
        return "/aiot-device-profile-data/" +
               sbi_core::uri::encode_path_segment(req.path_params.at("aiotDevPermId"));
    };
    route("GET", one, "Query", [&](const Request& req) {
        return profiles.ask("GET", of_device(req));
    });
    route("PATCH", one, "Update", [&](const Request& req) {
        const auto type = req.headers.find("content-type");
        if (type == req.headers.end() ||
            !type->second.starts_with("application/merge-patch+json")) {
            return problem_response(415,
                                    "Unsupported Media Type",
                                    "application/merge-patch+json is needed",
                                    std::nullopt);
        }
        const auto merge = json::parse(req.body, nullptr, /*allow_exceptions=*/false);
        if (!merge.is_object()) {
            return problem_response(
                400, "Bad Request", "the body is no JSON object", "INVALID_MSG_FORMAT");
        }
        if (merge.contains("aiotDevPermId") &&
            merge.at("aiotDevPermId") != req.path_params.at("aiotDevPermId")) {
            return wrong("aiotDevPermId", "another device than that of the path");
        }
        const auto now = profiles.ask("GET", of_device(req));
        if (now.status != 200) {
            return now;
        }
        const auto before = json::parse(now.body);
        auto after = before;
        after.merge_patch(merge);
        try {
            (void)after.get<sbi_gen::AiotDevProfileData>();
        } catch (const std::exception& e) {
            return problem_response(400, "Bad Request", e.what(), "MANDATORY_IE_INCORRECT");
        }
        const auto patch = patch_of(before, merge);
        if (patch.empty()) {
            Response nothing_to_do;
            nothing_to_do.status = 204;
            return nothing_to_do;
        }
        return profiles.ask("PATCH", of_device(req), patch);
    });
    route("GET", all, "Query", [&](const Request& req) {
        const auto ids = req.query_params.find("requester-aiot-devices-id");
        if (ids == req.query_params.end() || ids->second.empty()) {
            return problem_response(
                400,
                "Bad Request",
                "requester-aiot-devices-id is needed",
                "MANDATORY_QUERY_PARAM_MISSING",
                {sbi_core::invalid_query_param("requester-aiot-devices-id", "missing")});
        }
        return profiles.ask("GET",
                            "/aiot-device-profile-data?requester-aiot-devices-id=" +
                                sbi_core::uri::encode_query_value(ids->second));
    });
    route("PATCH", all, "Update", [](const Request&) {
        return problem_response(501,
                                "Not Implemented",
                                "TS29369_Nadm_DM.yaml does not say which devices are changed",
                                std::nullopt);
    });
    route("GET", std::string(kData) + "/af-authorization-data", "Query", [&](const Request& req) {
        const auto resp = profiles.ask("GET", "/af-authorization-data");
        const auto af = req.query_params.find("af-id");
        if (resp.status != 200 || af == req.query_params.end()) {
            return resp;
        }
        const auto data = json::parse(resp.body, nullptr, /*allow_exceptions=*/false);
        const auto entry = data.value("afAuthData", json::object()).value(af->second, json());
        if (entry.is_null()) {
            return problem_response(
                404, "Not Found", "nothing is known of this AF", "DATA_NOT_FOUND");
        }
        return Response::json(200, json{{"afAuthData", {{af->second, entry}}}}.dump());
    });

    // Nadm_Sec, TS 33.369 6.1, TS 29.369 5.3.
    route("POST", std::string(kSecurity) + "/get-rand", "RandGet", [](const Request&) {
        aiot::Rand rand{};
        if (RAND_bytes(rand.data(), static_cast<int>(rand.size())) != 1) {
            return problem_response(
                500, "Internal Server Error", "no random number", "SYSTEM_FAILURE");
        }
        return Response::json(200, json{{"randN", aka_crypto::to_hex(rand)}}.dump());
    });
    route("POST",
          std::string(kSecurity) + "/get-authentication",
          "AuthenticationGet",
          [&](const Request& req) {
              Response no;
              const auto body =
                  sbi_core::http2::parse_json_body<sbi_gen::GetAuthenticationRequest>(req, no);
              if (!body.has_value()) {
                  return no;
              }
              const json asked = *body;
              const auto rand_n = aka_crypto::from_hex<16>(asked.at("randN").get<std::string>());
              if (!rand_n.has_value()) {
                  return wrong("randN", "not 32 hexadecimal digits");
              }
              std::vector<aiot::Bytes> devices;
              if (asked.contains("aiotDevPermId")) {
                  const auto device = octets(asked.at("aiotDevPermId"));
                  if (device.has_value() && keys->key_of(*device) != nullptr) {
                      devices.push_back(*device);
                  }
              } else if (asked.contains("filteringInfo")) {
                  const auto information = octets(asked.at("filteringInfo"));
                  const auto filter = aiot::parse_filter(information.value_or(aiot::Bytes{}));
                  if (!filter.has_value()) {
                      return wrong("filteringInfo", filter.error());
                  }
                  devices = keys->devices(&*filter);
              } else { // all were paged (TS 23.369 6.2.2 step 1)
                  devices = keys->devices(nullptr);
              }
              if (devices.empty()) {
                  return unknown_device();
              }
              const auto& rands = asked.at("randDlist");
              if (devices.size() > most_answers / rands.size()) {
                  return problem_response(
                      413,
                      "Content Too Large",
                      "too many devices for one request (max_authentication_vectors)",
                      std::nullopt);
              }
              auto sets = json::array();
              for (const auto& text : rands) {
                  const auto rand_d = aka_crypto::from_hex<16>(text.get<std::string>());
                  if (!rand_d.has_value()) {
                      return wrong("randDlist", "not 32 hexadecimal digits");
                  }
                  auto set = json::array();
                  for (const auto& device : devices) {
                      set.push_back({{"xres",
                                      aka_crypto::to_hex(aiot::response(
                                          *keys->key_of(device), *rand_n, *rand_d, device))},
                                     {"aiotDevPermId", aka_crypto::eap::base64_encode(device)}});
                  }
                  sets.push_back({{"randD", text}, {"authDataSet", std::move(set)}});
              }
              return Response::json(200, json{{"authDataSets", std::move(sets)}}.dump());
          });
    route("POST",
          std::string(kSecurity) + "/get-session-key",
          "SessionKeyGet",
          [&](const Request& req) {
              Response no;
              const auto body =
                  sbi_core::http2::parse_json_body<sbi_gen::GetSessionKeyRequest>(req, no);
              if (!body.has_value()) {
                  return no;
              }
              const json asked = *body;
              const auto rand_n = aka_crypto::from_hex<16>(asked.at("randN").get<std::string>());
              const auto rand_d = aka_crypto::from_hex<16>(asked.at("randD").get<std::string>());
              if (!rand_n.has_value() || !rand_d.has_value()) {
                  return wrong(rand_n.has_value() ? "randD" : "randN", "not 32 hexadecimal digits");
              }
              const auto device = octets(asked.at("aiotDevPermId"));
              const auto* key = device.has_value() ? keys->key_of(*device) : nullptr;
              if (key == nullptr) {
                  return unknown_device();
              }
              return Response::json(
                  200,
                  json{{"kAiotf", aka_crypto::to_hex(aiot::session_key(*key, *rand_n, *rand_d))}}
                      .dump());
          });
    route("POST", std::string(kSecurity) + "/get-tid", "TidGet", [](const Request&) {
        return problem_response(501,
                                "Not Implemented",
                                "GetTidRequest does not have the RANDAIOT_n of the T-ID",
                                std::nullopt);
    });

    auto data = sbi_core::nrf::service_entry("nadm-dm", "v1", "1.0.1", profile_ipv4, port);
    data["allowedNfTypes"] = {"AIOTF", "NEF"};
    auto security = sbi_core::nrf::service_entry("nadm-sec", "v1", "1.0.1", profile_ipv4, port);
    security["allowedNfTypes"] = {"AIOTF"}; // it answers with keys
    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "ADM"},
                       {"nfStatus", "REGISTERED"},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30},
                       {"nfServices", json::array({data, security})}};
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    spdlog::info(
        "adm: listening on https://{}:{}, keys of {} devices", bind_address, port, keys->size());
    sbi_core::run_multi_threaded(ioc);
    return 0;
}
