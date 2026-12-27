#include "hss_client.hpp"

#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <utility>

#include "TS29503_Nudm_UEAU_grp.hpp"
#include "TS29562_Nhss_imsSDM.hpp"
#include "TS29562_Nhss_imsUECM.hpp"
#include "aka_crypto/hex.hpp"

namespace scscf {
namespace {

using nlohmann::json;
using namespace std::chrono_literals;

tl::unexpected<HssError> malformed(const std::string& what) {
    return tl::unexpected(HssError{.refused = false, .detail = "malformed HSS answer: " + what});
}

std::string registration_type(Assignment assignment) {
    using Type = sbi_gen::ImsRegistrationType;
    switch (assignment) {
        case Assignment::kInitial:
            return Type::INITIAL_REGISTRATION;
        case Assignment::kReRegistration:
            return Type::RE_REGISTRATION;
        case Assignment::kUserDeregistration:
            return Type::USER_DEREGISTRATION;
        case Assignment::kTimeoutDeregistration:
            return Type::TIMEOUT_DEREGISTRATION;
        case Assignment::kAdministrativeDeregistration:
            return Type::ADMINISTRATIVE_DEREGISTRATION;
        case Assignment::kAuthenticationFailure:
            return Type::AUTHENTICATION_FAILURE;
        case Assignment::kAuthenticationTimeout:
            return Type::AUTHENTICATION_TIMEOUT;
    }
    std::unreachable();
}

// The {imsUeId} of a public identity.
std::string ims_ue_id(const std::string& impu) {
    return sbi_core::uri::encode_path_segment("impu-" + impu);
}

} // namespace

SbiHss::SbiHss(sbi_core::http2::TlsConfig tls, Config config)
    : client_(std::move(tls)), config_(std::move(config)) {
    // A UE retransmits for 32 s (RFC 3261 timer F) and a registration makes up to three calls.
    client_.set_timeouts(2s, 5s);
}

tl::expected<std::string, HssError>
SbiHss::call(const std::string& method, const std::string& path, const std::string& body) {
    sbi_core::http2::ClientRequest request;
    request.method = method;
    request.url = config_.hss_base + path;
    if (!body.empty()) {
        request.headers.emplace("content-type", "application/json");
        request.body = body;
    }
    const auto response = client_.send(request);
    if (!response) {
        return tl::unexpected(HssError{.refused = false, .detail = response.error()});
    }
    if (response->status >= 200 && response->status < 300) {
        return response->body;
    }
    const auto problem = json::parse(response->body, nullptr, false);
    const std::string cause = problem.is_object() ? problem.value("cause", "") : "";
    // 401 is about our own access token, not about the user.
    return tl::unexpected(HssError{
        .refused = response->status >= 400 && response->status < 500 && response->status != 401,
        .detail = "HSS answered " + std::to_string(response->status) + " " + cause});
}

tl::expected<AuthVector, HssError>
SbiHss::auth_vector(const std::string& impi, const std::optional<Resynchronisation>& resync) {
    sbi_gen::SipAuthenticationInfoRequest request;
    request.cscfServerName = config_.server_name;
    // TS 29.562 has one scheme for IMS AKA; the vector serves AKAv1-MD5 and AKAv2-SHA-256 alike.
    request.sipAuthenticationScheme.value = sbi_gen::SipAuthenticationScheme::DIGEST_AKAV1_MD5;
    request.sipNumberAuthItems = 1;
    if (resync) {
        request.resynchronizationInfo = sbi_gen::ResynchronizationInfo_Nhss_imsUEAU{
            .rand = aka_crypto::to_hex(resync->rand), .auts = aka_crypto::to_hex(resync->auts)};
    }
    const auto body = call("POST",
                           "/nhss-ims-ueau/v1/" + sbi_core::uri::encode_path_segment(impi) +
                               "/security-information/generate-sip-auth-data",
                           json(request).dump());
    if (!body) {
        return tl::unexpected(body.error());
    }
    try {
        const auto result = json::parse(*body).get<sbi_gen::SipAuthenticationInfoResult>();
        if (!result.n3gAkaAvs || result.n3gAkaAvs->empty()) {
            return malformed("no 3gAkaAvs");
        }
        const auto& av = result.n3gAkaAvs->front();
        const auto rand = aka_crypto::from_hex<16>(av.rand);
        const auto autn = aka_crypto::from_hex<16>(av.autn);
        const auto ck = aka_crypto::from_hex<16>(av.ck);
        const auto ik = aka_crypto::from_hex<16>(av.ik);
        auto xres = aka_crypto::from_hex(av.xres);
        if (!rand || !autn || !ck || !ik || !xres || xres->size() < 4) {
            return malformed("authentication vector");
        }
        return AuthVector{
            .rand = *rand, .autn = *autn, .ck = *ck, .ik = *ik, .xres = std::move(*xres)};
    } catch (const json::exception& error) {
        return malformed(error.what());
    }
}

tl::expected<void, HssError>
SbiHss::assign(const std::string& impi, const std::string& impu, Assignment assignment) {
    sbi_gen::ScscfRegistration request;
    request.impi = impi;
    request.imsRegistrationType.value = registration_type(assignment);
    request.cscfServerName = config_.server_name;
    request.scscfInstanceId = config_.instance_id;
    request.deregCallbackUri = config_.dereg_callback_uri;
    const auto body = call("PUT",
                           "/nhss-ims-uecm/v1/" + ims_ue_id(impu) + "/scscf-registration",
                           json(request).dump());
    if (!body) {
        return tl::unexpected(body.error());
    }
    return {};
}

tl::expected<Profile, HssError> SbiHss::profile(const std::string& impu) {
    const auto body =
        call("GET", "/nhss-ims-sdm/v1/" + ims_ue_id(impu) + "/ims-data/profile-data", "");
    if (!body) {
        return tl::unexpected(body.error());
    }
    try {
        const auto data = json::parse(*body).get<sbi_gen::ImsProfileData>();
        Profile out;
        for (const auto& service : data.imsServiceProfiles) {
            ServiceProfile kept;
            if (service.ifcs) {
                kept.ifcs = service.ifcs->ifcList.value_or(std::vector<sbi_gen::Ifc>{});
                kept.shared_ifc_sets =
                    service.ifcs->cscfFilterSetIdList.value_or(std::vector<std::int64_t>{});
            }
            for (const auto& id : service.publicIdentifierList) {
                kept.identities.push_back(id.publicIdentity.imsPublicId);
                if (id.publicIdentity.identityType.value != sbi_gen::IdentityType::DISTINCT_IMPU) {
                    continue; // P-Associated-URI lists no wildcarded identity
                }
                out.identities.push_back({.uri = id.publicIdentity.imsPublicId,
                                          .display_name = id.displayName.value_or(""),
                                          .barred = id.barringIndicator.value_or(false)});
            }
            out.services.push_back(std::move(kept));
        }
        if (out.identities.empty()) {
            return malformed("no distinct public identity in the profile");
        }
        if (data.chargingInfo) {
            out.ecf = data.chargingInfo->primaryEventChargingFunctionName.value_or("");
            out.ccf = data.chargingInfo->primaryChargingCollectionFunctionName.value_or("");
        }
        return out;
    } catch (const json::exception& error) {
        return malformed(error.what());
    }
}

} // namespace scscf
