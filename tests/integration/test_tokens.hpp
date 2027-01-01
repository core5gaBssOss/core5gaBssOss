#pragma once

// ADR-0499 phases 4-5: the access tokens tests send, requested the way TS 33.501 13.4.1.1.2 asks
// of any consumer -- by a REGISTERED NF instance whose client certificate names its NF type (the
// NRF's check, phase 2). The test identity is one lab AF: certs/af (CN=af, DNS:af, scripts/
// gen-lab-pki.sh) and a fixed NfInstanceId, registered with tokenless NFRegister before its token
// requests. AF is an NFType value no NF in this repo discovers, so the registration does not
// disturb discovery.
//
// - send_token_request(req): for tests that build their own AccessTokenReq form.
// - attach_test_tokens(client): a request sent without an Authorization header gets the token for
//   its API (sbi_core::TokenSource, phase 3). The NEF's northbound APIs (3gpp-*, TS 29.122/29.522)
//   name no producer NF type and mostly no scope; the NEF accepts any NRF token for itself there
//   (decided by the user, 2026-10-17), so they get a token for the NEF with the YAML's scope where
//   one is declared, else the apiName as the (mandatory) scope value -- a label only.

#include "sbi_core/api_catalog.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "spawn_guard.hpp"

namespace nf_test {

inline constexpr const char* kTestAfInstanceId = "6c9e5f3a-1d2b-4c8e-9a10-0000000000af";
inline constexpr const char* kTestNrfBase = "https://127.0.0.1:7777";

inline sbi_core::http2::Client& test_af_client() {
    static sbi_core::http2::Client client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/af/cert.pem",
        .key_path = CERTS_DIR "/af/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    return client;
}

// NFRegister of an NF instance on the NRF now running (retrying while the NRF starts): 201 when
// new; when it is already registered the PUT is an NFUpdate the NRF refuses without a token
// (ADR-0499), which is equally fine here. For test stand-ins too -- a fake AMF must be registered
// for the NRF to issue a token towards AMFs at all (ADR-0499 phase 2).
inline void register_test_nf(const std::string& nf_instance_id, const std::string& nf_type) {
    sbi_core::http2::ClientRequest put;
    put.method = "PUT";
    put.url = std::string(kTestNrfBase) + "/nnrf-nfm/v1/nf-instances/" + nf_instance_id;
    put.headers.emplace("content-type", "application/json");
    put.body = R"({"nfInstanceId":")" + nf_instance_id + R"(","nfType":")" + nf_type +
               R"(","nfStatus":"REGISTERED","ipv4Addresses":["127.0.0.1"]})";
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (test_af_client().send(put).has_value()) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

inline void register_test_af() {
    register_test_nf(kTestAfInstanceId, "AF");
}

// Sends an AccessTokenReq form as the registered test AF (registering it first).
inline tl::expected<sbi_core::http2::ClientResponse, std::string>
send_token_request(const sbi_core::http2::ClientRequest& req) {
    register_test_af();
    // ADR-0499: an NF answers before its own NFRegister lands, and until then the NRF refuses a
    // token for its service (invalid_scope, "no registered <type> offers ..."). A test that waited
    // only for the NF to answer would race that, so this asks again for up to ~5 s.
    auto resp = test_af_client().send(req);
    for (int attempt = 0; attempt < 50 && resp.has_value() && resp->status == 400 &&
                          resp->body.find("no registered") != std::string::npos;
         ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        resp = test_af_client().send(req);
    }
    return resp;
}

// The NRF lists an instance of `nf_type` that offers `service`.
inline bool is_discovered(const std::string& nf_type, const std::string& service) {
    sbi_core::http2::ClientRequest ask;
    ask.method = "POST";
    ask.url = std::string(kTestNrfBase) + "/oauth2/token";
    ask.headers.emplace("content-type", "application/x-www-form-urlencoded");
    ask.body = "grant_type=client_credentials&nfInstanceId=" + std::string(kTestAfInstanceId) +
               "&scope=nnrf-disc&targetNfType=NRF";
    const auto token = send_token_request(ask);
    if (!token.has_value() || token->status != 200) {
        return false;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = std::string(kTestNrfBase) + "/nnrf-disc/v1/nf-instances?target-nf-type=" + nf_type +
              "&requester-nf-type=AF&service-names=" + service;
    req.headers.emplace(
        "authorization",
        "Bearer " + nlohmann::json::parse(token->body).at("access_token").get<std::string>());
    const auto resp = test_af_client().send(req);
    if (!resp.has_value() || resp->status != 200) {
        return false;
    }
    const auto found = nlohmann::json::parse(resp->body).value("nfInstances", nlohmann::json());
    return std::ranges::any_of(found, [&](const auto& one) {
        return one.contains("nfServices") || one.contains("nfServiceList");
    });
}

// ADR-0499: until an NF's own NFRegister lands the NRF gives nobody a token for its services, so a
// request that needs it fails although it already listens. True once the NRF issues a token for
// `scope` of an `nf_type`. The AFs that tests register give a token for any AF, so of an AF the
// service itself has to be there.
inline bool wait_registered(const std::string& nf_type, const std::string& scope) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = std::string(kTestNrfBase) + "/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body = "grant_type=client_credentials&nfInstanceId=" + std::string(kTestAfInstanceId) +
               "&scope=" + scope + "&targetNfType=" + nf_type;
    return wait_until_ready(
        [&] {
            const auto resp = send_token_request(req);
            return resp.has_value() && resp->status == 200 &&
                   (nf_type != "AF" || is_discovered(nf_type, scope));
        },
        std::chrono::seconds(15));
}

inline bool wait_amf_registered() {
    return wait_registered("AMF", "namf-comm");
}
// The AUSF and the AMF of a UE's registration get tokens for the UDM only once it is registered
// too.
inline bool wait_ue_can_register() {
    return wait_amf_registered() && wait_registered("AUSF", "nausf-auth") &&
           wait_registered("UDM", "nudm-ueau");
}

// Sends an AccessTokenReq form as another instance of the lab AF (for tests that tell consumers
// apart by the token's sub): registers `nf_instance_id` as an AF first.
inline tl::expected<sbi_core::http2::ClientResponse, std::string>
send_token_request_as(const sbi_core::http2::ClientRequest& req,
                      const std::string& nf_instance_id) {
    register_test_nf(nf_instance_id, "AF");
    return test_af_client().send(req);
}

inline void attach_test_tokens(sbi_core::http2::Client& client) {
    static const std::string kTokenUrl = std::string(kTestNrfBase) + "/oauth2/token";
    // No back-off: a test's first request may race the NRF's start.
    static sbi_core::TokenSource tokens(
        test_af_client(), kTokenUrl, kTestAfInstanceId, std::chrono::seconds(0));
    static std::mutex northbound_mutex;
    static std::map<std::string, std::unique_ptr<sbi_core::OAuth2Client>> northbound;
    client.set_token_source([](const std::string& url) -> std::optional<std::string> {
        const auto api = sbi_core::api_catalog::api_name_of(url);
        const auto info = sbi_core::api_catalog::find(api);
        const bool northbound_api = api.rfind("3gpp-", 0) == 0;
        if (!northbound_api && (!info || info->nf_type.empty() || info->scope.empty())) {
            return std::nullopt; // no token is due
        }
        if (!northbound_api) {
            if (auto token = tokens.token_for(url)) {
                return token;
            }
            register_test_af(); // refused: not registered (yet, or any more) -- then retry, while
            // the producer may itself still be registering (the NRF issues no token towards an NF
            // type nothing has registered)
            for (int attempt = 0; attempt < 30; ++attempt) {
                if (auto token = tokens.token_for(url)) {
                    return token;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            return std::nullopt;
        }
        sbi_core::OAuth2Client* oauth = nullptr;
        {
            std::lock_guard lock(northbound_mutex);
            auto& slot = northbound[api];
            if (!slot) {
                // The YAML's scope where it declares one (3gpp-akma: nnef-akma:gpsi-access).
                const std::string scope =
                    info && !info->scope.empty() ? std::string(info->scope) : api;
                slot = std::make_unique<sbi_core::OAuth2Client>(
                    test_af_client(), kTokenUrl, kTestAfInstanceId, scope, "NEF");
            }
            oauth = slot.get();
        }
        auto token = oauth->get_bearer_token();
        if (!token) {
            register_test_af();
            for (int attempt = 0; attempt < 30 && !token; ++attempt) {
                token = oauth->get_bearer_token();
                if (!token) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        }
        return token ? std::optional<std::string>(*token) : std::nullopt;
    });
}

} // namespace nf_test
