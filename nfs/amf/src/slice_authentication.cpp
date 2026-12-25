#include "slice_authentication.hpp"

#include <spdlog/spdlog.h>

#include "aka_crypto/eap_aka_prime.hpp"
#include "slice_admission.hpp"

namespace amf {

using nlohmann::json;

namespace {

constexpr const char* kPath = "/nnssaaf-nssaa/v1/slice-authentications";

std::vector<std::uint8_t> eap_failure(const std::vector<std::uint8_t>& response) {
    constexpr std::uint8_t kFailure = 4; // RFC 3748 4.2
    return {kFailure, response.size() > 1 ? response[1] : std::uint8_t{0}, 0, 4};
}

} // namespace

tl::expected<SliceAuthenticationSettings, std::string>
parse_slice_authentication(const json& setting) {
    SliceAuthenticationSettings out;
    try {
        out.enabled = setting.value("enabled", false);
        const auto in_range = [&](const char* name, std::int64_t fallback, std::int64_t most) {
            const auto value = setting.value(name, fallback);
            if (value < 1 || value > most) {
                throw std::out_of_range(std::string(name) + " must be 1 to " +
                                        std::to_string(most));
            }
            return value;
        };
        out.t3575 = std::chrono::milliseconds(in_range("t3575_ms", 15000, 600000));
        out.t3555 = std::chrono::milliseconds(in_range("t3555_ms", 6000, 600000));
        out.timeout = std::chrono::milliseconds(in_range("timeout_ms", 20000, 60000));
        out.retry = std::chrono::seconds(in_range("retry_seconds", 60, 86400));
    } catch (const std::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

std::vector<std::uint8_t> eap_identity_request() {
    constexpr std::uint8_t kRequest = 1, kIdentity = 1;
    return {kRequest, 1, 0, 5, kIdentity};
}

SliceAuthentication::SliceAuthentication(SliceAuthenticationSettings settings,
                                         std::string nssaaf_base,
                                         const std::string& nrf_base,
                                         std::string amf_instance_id,
                                         sbi_core::http2::TlsConfig tls)
    : settings_(settings), nssaaf_base_(std::move(nssaaf_base)),
      amf_instance_id_(std::move(amf_instance_id)), client_(std::move(tls)),
      oauth_(client_, nrf_base + "/oauth2/token", amf_instance_id_, "nnssaaf-nssaa", "NSSAAF") {
    client_.set_timeouts(std::chrono::milliseconds(5000), settings_.timeout);
}

SliceLoginStep SliceAuthentication::next(SliceLogin& login, const std::vector<std::uint8_t>& eap) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf: no NSSAAF token: {}", token.error());
        return {};
    }
    const bool first = login.context_uri.empty();
    json body{{"gpsi", login.gpsi}, {"snssai", to_json(login.slice)}};
    body[first ? "eapIdRsp" : "eapMessage"] = aka_crypto::eap::base64_encode(eap);
    if (first) {
        body["amfInstanceId"] = amf_instance_id_;
    }
    sbi_core::http2::ClientRequest req;
    req.method = first ? "POST" : "PUT";
    req.url = first ? nssaaf_base_ + kPath : login.context_uri;
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace("authorization", "Bearer " + *token);
    req.body = body.dump();
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status >= 500 || resp->status == 404 || resp->status == 401) {
        spdlog::error("amf: the NSSAAF does not check slice {}: {}",
                      to_string(Nssai{login.slice}),
                      resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return {};
    }
    if (resp->status != (first ? 201 : 200)) { // 403 SLICE_AUTH_REJECTED
        return {.result = SliceLoginResult::Failure, .eap = eap_failure(eap)};
    }
    const auto answer = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    const auto text = [&](const char* name) {
        return answer.is_object() && answer.contains(name) && answer.at(name).is_string()
                   ? answer.at(name).get<std::string>()
                   : std::string{};
    };
    const auto message = aka_crypto::eap::base64_decode(text("eapMessage"));
    if (const auto result = text("authResult"); !result.empty()) {
        const bool success = result == "EAP_SUCCESS";
        SliceLoginStep out{.result =
                               success ? SliceLoginResult::Success : SliceLoginResult::Failure,
                           .eap = message.value_or(std::vector<std::uint8_t>{})};
        if (out.eap.empty()) {
            out.eap = eap_failure(eap);
            out.eap[0] = success ? 3 : 4;
        }
        return out;
    }
    if (first) {
        // The Location is absolute (TS 29.501 4.4.1); a path alone is taken at the same server.
        const auto location = resp->headers.find("location");
        if (location != resp->headers.end()) {
            login.context_uri = location->second.starts_with("/") ? nssaaf_base_ + location->second
                                                                  : location->second;
        }
    }
    if (login.context_uri.empty() || !message.has_value() || message->empty()) {
        spdlog::error("amf: an answer of the NSSAAF without an EAP message or its context");
        return {};
    }
    return {.result = SliceLoginResult::GoesOn, .eap = *message};
}

} // namespace amf
