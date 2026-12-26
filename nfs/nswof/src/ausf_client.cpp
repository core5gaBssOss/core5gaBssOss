#include "ausf_client.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <utility>

#include "TS29509_Nausf_UEAuthentication.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace nswof {
namespace {

using nlohmann::json;

// TS 33.501 S.3.2 step 5. TS 29.503 has a pattern for ServingNetworkName that this does not match;
// the key derivation of both sides needs exactly this text (TS 24.502 6.3a), so it is what we send.
constexpr const char* kAccessNetworkIdentity = "5G:NSWO";

} // namespace

Ausf::Error error_of(int status, const std::string& body) {
    // Only these are about the phone (TS 29.509 tables 6.1.3.2.3.1-3 and 6.1.3.4.3.1-3). A 401 or
    // another 403 is about this NSWOF, for one that the NRF does not know yet.
    if (status == 400 || status == 404 || status == 501) {
        return Ausf::Error::Rejected;
    }
    if (status == 403) {
        const auto problem = json::parse(body, nullptr, false);
        const auto cause =
            problem.is_object() && problem.contains("cause") && problem["cause"].is_string()
                ? problem["cause"].get<std::string>()
                : std::string();
        for (const char* one : {"AUTHENTICATION_REJECTED",
                                "SERVING_NETWORK_NOT_AUTHORIZED",
                                "INVALID_HN_PUBLIC_KEY_IDENTIFIER",
                                "INVALID_SCHEME_OUTPUT"}) {
            if (cause == one) {
                return Ausf::Error::Rejected;
            }
        }
    }
    return Ausf::Error::Unavailable;
}

SbiAusf::SbiAusf(std::string base,
                 std::chrono::milliseconds timeout,
                 const sbi_core::http2::TlsConfig& tls)
    : base_(std::move(base)), client_(tls) {
    client_.set_timeouts(timeout, timeout);
}

tl::expected<std::string, Ausf::Error>
SbiAusf::post(const std::string& url, const std::string& body, int expected) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = url;
    req.headers.emplace("content-type", "application/json");
    req.body = body;
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::error("nswof: the AUSF did not answer: {}", resp.error());
        return tl::make_unexpected(Error::Unavailable);
    }
    if (resp->status != expected) {
        spdlog::warn("nswof: the AUSF answered {}: {}", resp->status, resp->body);
        return tl::make_unexpected(error_of(resp->status, resp->body));
    }
    return std::move(resp->body);
}

tl::expected<Ausf::Step, Ausf::Error> SbiAusf::begin(const std::string& suci) {
    sbi_gen::AuthenticationInfo ask{};
    ask.supiOrSuci = suci;
    ask.servingNetworkName = kAccessNetworkIdentity;
    ask.nswoInd = true;
    const auto answer = post(base_ + "/nausf-auth/v1/ue-authentications", json(ask).dump(), 201);
    if (!answer.has_value()) {
        return tl::make_unexpected(answer.error());
    }
    try {
        const auto ctx = json::parse(*answer).get<sbi_gen::UEAuthenticationCtx>();
        const auto eap = aka_crypto::eap::base64_decode(ctx.n5gAuthData.get<std::string>());
        const auto href = ctx._links.at("eap-session").at("href").get<std::string>();
        if (!eap.has_value() || eap->empty() || href.empty()) {
            throw std::invalid_argument("no EAP packet or no eap-session");
        }
        return Step{.session = href.starts_with('/') ? base_ + href : href, .eap = *eap, .msk = {}};
    } catch (const std::exception& e) {
        spdlog::error("nswof: the AUSF's answer cannot be used: {}", e.what());
        return tl::make_unexpected(Error::Unavailable);
    }
}

tl::expected<Ausf::Step, Ausf::Error> SbiAusf::go_on(const std::string& session,
                                                     const Bytes& packet) {
    sbi_gen::EapSession ask{};
    ask.eapPayload = aka_crypto::eap::base64_encode(packet);
    const auto answer = post(session, json(ask).dump(), 200);
    if (!answer.has_value()) {
        return tl::make_unexpected(answer.error());
    }
    try {
        const auto got = json::parse(*answer).get<sbi_gen::EapSession>();
        const auto eap = aka_crypto::eap::base64_decode(got.eapPayload);
        if (!eap.has_value() || eap->empty()) {
            throw std::invalid_argument("no EAP packet");
        }
        Step out{.session = {}, .eap = *eap, .msk = {}};
        if (!got.authResult.has_value() ||
            got.authResult->value ==
                sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_ONGOING) {
            out.session = session;
        } else if (got.authResult->value ==
                   sbi_gen::AuthResult_Nausf_UEAuthentication::AUTHENTICATION_SUCCESS) {
            const auto msk = got.msk ? aka_crypto::from_hex(*got.msk) : std::nullopt;
            if (!msk.has_value() || msk->size() != 64) {
                throw std::invalid_argument("success without a key for the WLAN");
            }
            out.msk = *msk;
        }
        return out;
    } catch (const std::exception& e) {
        spdlog::error("nswof: the AUSF's answer cannot be used: {}", e.what());
        return tl::make_unexpected(Error::Unavailable);
    }
}

} // namespace nswof
