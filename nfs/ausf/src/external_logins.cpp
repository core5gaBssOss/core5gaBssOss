#include "external_logins.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <fmt/chrono.h>

#include "TS29503_Nudm_UEAU_grp.hpp"
#include "TS29509_Nausf_UEAuthentication.hpp"
#include "TS29526_Nnssaaf_AIW.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace ausf {
namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Response;

// RFC 3748 4 and the EAP method types of IANA's registry.
constexpr std::uint8_t kEapRequest = 1, kEapFailure = 4, kTypeTls = 13, kTypeTtls = 21;

Response no_answer(const char* from) {
    return problem_response(504,
                            "Gateway Timeout",
                            std::string("no usable answer from the ") + from,
                            "UPSTREAM_SERVER_ERROR");
}

// What the NSSAAF's refusal is for the AMF: TS 29.509 table 6.1.7.3-1.
Response refusal(int status) {
    if (status == 404) {
        return problem_response(
            404, "Not Found", "the NSSAAF does not know this UE or login", "USER_NOT_FOUND");
    }
    return no_answer("NSSAAF");
}

// AuthType has no value for other EAP methods; NONE is the one TS 29.503 6.3.6.3.3 has for "not
// signalled".
std::string auth_type_of(const std::vector<std::uint8_t>& eap) {
    switch (eap.size() > 4 ? eap[4] : 0) {
        case kTypeTls:
            return sbi_gen::AuthType_Nausf_UEAuthentication::EAP_TLS;
        case kTypeTtls:
            return sbi_gen::AuthType_Nausf_UEAuthentication::EAP_TTLS;
        default:
            return sbi_gen::AuthType_Nudm_UEAU::NONE;
    }
}

std::optional<sbi_core::http2::ClientRequest>
request(sbi_core::OAuth2Client& oauth, const char* method, std::string url, const json& body) {
    auto token = oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("ausf: no token for {}: {}", url, token.error());
        return std::nullopt;
    }
    sbi_core::http2::ClientRequest out;
    out.method = method;
    out.url = std::move(url);
    out.headers.emplace("content-type", "application/json");
    out.headers.emplace("authorization", "Bearer " + *token);
    out.body = body.dump();
    return out;
}

template <typename T> std::optional<T> read(const std::string& body) {
    try {
        return json::parse(body).get<T>();
    } catch (const json::exception& e) {
        spdlog::error("ausf: malformed answer: {}", e.what());
        return std::nullopt;
    }
}

} // namespace

ExternalLogins::ExternalLogins(std::string nssaaf_base,
                               std::string udm_base,
                               std::string own_id,
                               const sbi_core::http2::TlsConfig& tls,
                               const std::string& nrf_base,
                               sbi_core::OAuth2Client& udm_oauth)
    : nssaaf_base_(std::move(nssaaf_base)), udm_base_(std::move(udm_base)),
      own_id_(std::move(own_id)), client_(tls),
      nssaaf_oauth_(client_, nrf_base + "/oauth2/token", own_id_, "nnssaaf-aiw", "NSSAAF"),
      udm_oauth_(udm_oauth) {}

tl::expected<ExternalLogins::Begun, Response> ExternalLogins::begin(const std::string& supi) const {
    if (nssaaf_base_.empty()) {
        spdlog::error("ausf: {} needs an AAA server, but nssaaf_base_url is not set", supi);
        return tl::make_unexpected(no_answer("NSSAAF"));
    }
    sbi_gen::AuthInfo body;
    body.supi = supi; // no eapIdRsp: the NSSAAF makes the EAP identity from the SUPI
    const auto req = request(
        nssaaf_oauth_, "POST", nssaaf_base_ + "/nnssaaf-aiw/v1/authentications", json(body));
    const auto resp = req ? client_.send(*req) : tl::make_unexpected(std::string("no token"));
    if (!resp.has_value() || resp->status != 201) {
        spdlog::warn("ausf: Nnssaaf_AIW_Authenticate for {} failed ({})",
                     supi,
                     resp ? std::to_string(resp->status) : resp.error());
        return tl::make_unexpected(refusal(resp ? resp->status : 0));
    }
    const auto answer = read<sbi_gen::AuthContext>(resp->body);
    const auto eap = answer && answer->eapMessage
                         ? aka_crypto::eap::base64_decode(*answer->eapMessage)
                         : std::nullopt;
    if (!eap.has_value() || eap->empty()) {
        return tl::make_unexpected(no_answer("NSSAAF"));
    }
    if (eap->front() == kEapFailure) {
        return tl::make_unexpected(problem_response(
            403, "Forbidden", "the AAA server rejects the UE", "AUTHENTICATION_REJECTED"));
    }
    if (eap->front() != kEapRequest) {
        return tl::make_unexpected(no_answer("NSSAAF"));
    }
    return Begun{
        .id = answer->authCtxId, .eap = *answer->eapMessage, .auth_type = auth_type_of(*eap)};
}

tl::expected<ExternalLogins::Step, Response> ExternalLogins::go_on(const AuthContext& login,
                                                                   const std::string& eap) const {
    sbi_gen::AuthConfirmationData body;
    body.supi = login.supi;
    body.eapMessage = eap;
    const auto req = request(nssaaf_oauth_,
                             "PUT",
                             nssaaf_base_ + "/nnssaaf-aiw/v1/authentications/" +
                                 sbi_core::uri::encode_path_segment(login.nssaaf_login),
                             json(body));
    const auto resp = req ? client_.send(*req) : tl::make_unexpected(std::string("no token"));
    if (!resp.has_value() || resp->status != 200) {
        spdlog::warn("ausf: Nnssaaf_AIW_Authenticate for {} ended ({})",
                     login.supi,
                     resp ? std::to_string(resp->status) : resp.error());
        return tl::make_unexpected(refusal(resp ? resp->status : 0));
    }
    const auto answer = read<sbi_gen::AuthConfirmationResponse>(resp->body);
    if (!answer.has_value()) {
        return tl::make_unexpected(no_answer("NSSAAF"));
    }
    Step step;
    step.eap = answer->eapMessage;
    if (!answer->authResult.has_value()) {
        return step;
    }
    step.ended = true;
    if (answer->authResult->value != sbi_gen::AuthStatus::EAP_SUCCESS) {
        return step;
    }
    // Step 14: the most significant 256 bits of the MSK.
    const auto msk = answer->msk ? aka_crypto::from_hex<64>(*answer->msk) : std::nullopt;
    if (!msk.has_value() || answer->supi.empty()) {
        spdlog::error("ausf: the NSSAAF reports a success of {} without an MSK", login.supi);
        return tl::make_unexpected(no_answer("NSSAAF"));
    }
    if (answer->supi != login.supi) { // it was anonymous: steps 11 to 13
        if (auto refused = refused_by_udm(answer->supi, login.serving_network_name)) {
            return tl::make_unexpected(std::move(*refused));
        }
    }
    step.supi = answer->supi;
    std::copy_n(msk->begin(), 32, step.kausf.emplace().begin());
    return step;
}

std::optional<Response>
ExternalLogins::refused_by_udm(const std::string& supi,
                               const std::string& serving_network_name) const {
    sbi_gen::AuthEvent event;
    event.nfInstanceId = own_id_;
    event.success = true;
    event.timeStamp =
        fmt::format("{:%Y-%m-%dT%H:%M:%SZ}",
                    std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    event.authType.value = sbi_gen::AuthType_Nudm_UEAU::NONE;
    event.servingNetworkName = serving_network_name;
    const auto req = request(udm_oauth_,
                             "POST",
                             udm_base_ + "/nudm-ueau/v1/" +
                                 sbi_core::uri::encode_path_segment(supi) + "/auth-events",
                             json(event));
    const auto resp = req ? client_.send(*req) : tl::make_unexpected(std::string("no token"));
    if (resp.has_value() && resp->status == 201) {
        return std::nullopt;
    }
    spdlog::warn("ausf: the UDM does not confirm {} ({})",
                 supi,
                 resp ? std::to_string(resp->status) : resp.error());
    if (resp.has_value() && resp->status == 404) {
        return problem_response(404, "Not Found", "no subscription of " + supi, "USER_NOT_FOUND");
    }
    return no_answer("UDM");
}

} // namespace ausf
