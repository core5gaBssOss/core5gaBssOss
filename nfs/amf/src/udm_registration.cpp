#include "udm_registration.hpp"

#include <spdlog/spdlog.h>

#include <fmt/format.h>
#include <set>
#include <stdexcept>
#include <utility>

#include "TS26510_CommonData_grp.hpp"
#include "peer_uris.hpp"

namespace amf {

using nlohmann::json;

namespace {

// 5GMM causes, TS 24.501 table 9.11.3.2.1.
constexpr std::uint8_t kIllegalUe = 3;
constexpr std::uint8_t kFiveGsServicesNotAllowed = 7;
constexpr std::uint8_t kIdentityCannotBeDerived = 9;
constexpr std::uint8_t kRoamingNotAllowedInTa = 13;
constexpr std::uint8_t kNoSuitableCells = 15;
constexpr std::uint8_t kN1ModeNotAllowed = 27;
constexpr std::uint8_t kNon3GppAccessNotAllowed = 72;
constexpr std::uint8_t kProtocolErrorUnspecified = 111;

std::string cause_of(const sbi_core::http2::ClientResponse& response) {
    const auto problem = json::parse(response.body, nullptr, /*allow_exceptions=*/false);
    return problem.is_object() && problem.contains("cause") && problem.at("cause").is_string()
               ? problem.at("cause").get<std::string>()
               : std::string();
}

} // namespace

tl::expected<UdmRegistrationSettings, std::string> parse_udm_registration(const json& setting) {
    UdmRegistrationSettings out;
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    static const std::set<std::string> kKnown{"enabled", "no_answer", "timeout_ms", "t3522_ms"};
    for (const auto& [key, value] : setting.items()) {
        if (!kKnown.contains(key)) {
            return tl::unexpected("unknown setting " + key);
        }
    }
    try {
        out.enabled = setting.value("enabled", out.enabled);
        const auto no_answer = setting.value("no_answer", std::string("allow"));
        if (no_answer != "allow" && no_answer != "reject") {
            return tl::unexpected("no_answer must be \"allow\" or \"reject\"");
        }
        out.reject_unanswered = no_answer == "reject";
        const auto milliseconds = [&](const char* name, std::chrono::milliseconds fallback) {
            const auto value = setting.value(name, static_cast<std::int64_t>(fallback.count()));
            if (value < 1) {
                throw std::invalid_argument(std::string(name) + " must be at least 1");
            }
            return std::chrono::milliseconds(value);
        };
        out.timeout = milliseconds("timeout_ms", out.timeout);
        out.t3522 = milliseconds("t3522_ms", out.t3522);
    } catch (const std::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    return out;
}

json guami_json(std::string_view mcc,
                std::string_view mnc,
                std::uint8_t region_id,
                std::uint16_t set_id,
                std::uint8_t pointer) {
    const auto amf_id = (static_cast<std::uint32_t>(region_id) << 16) |
                        ((static_cast<std::uint32_t>(set_id) & 0x3FF) << 6) |
                        (static_cast<std::uint32_t>(pointer) & 0x3F);
    return json{{"plmnId", {{"mcc", mcc}, {"mnc", mnc}}}, {"amfId", fmt::format("{:06x}", amf_id)}};
}

json udm_registration_body(const UdmRegistrationRequest& request) {
    const auto fill = [&](auto registration) {
        registration.amfInstanceId = request.amf_instance_id;
        registration.deregCallbackUri = request.dereg_callback_uri;
        request.guami.get_to(registration.guami);
        registration.ratType = request.rat_type.empty() ? "NR" : request.rat_type;
        registration.pei = request.pei;
        return registration;
    };
    if (request.access == Access::NonThreeGpp) {
        auto body = fill(sbi_gen::AmfNon3GppAccessRegistration{});
        // REGISTRATION ACCEPT never offers voice over non-3GPP access here.
        body.imsVoPs.value = "HOMOGENEOUS_NON_SUPPORT";
        return body;
    }
    auto body = fill(sbi_gen::Amf3GppAccessRegistration{});
    body.initialRegistrationInd = request.initial;
    // One setting for the whole AMF, so the same in every tracking area.
    body.imsVoPs.emplace();
    body.imsVoPs->value =
        request.ims_voice_over_ps ? "HOMOGENEOUS_SUPPORT" : "HOMOGENEOUS_NON_SUPPORT";
    return body;
}

std::optional<std::uint8_t>
udm_refusal_cause(int status, std::string_view problem_cause, Access access) {
    if (status == 403) {
        if (problem_cause == "UNKNOWN_5GS_SUBSCRIPTION") {
            return kN1ModeNotAllowed;
        }
        if (problem_cause == "ACCESS_NOT_ALLOWED") {
            return access == Access::NonThreeGpp ? kNon3GppAccessNotAllowed : kNoSuitableCells;
        }
        if (problem_cause == "RAT_NOT_ALLOWED") {
            return kNoSuitableCells;
        }
        if (problem_cause == "NO_PS_SUBSCRIPTION") {
            return kFiveGsServicesNotAllowed;
        }
        if (problem_cause == "ROAMING_NOT_ALLOWED") {
            return kRoamingNotAllowedInTa;
        }
        return kProtocolErrorUnspecified;
    }
    if (status == 404 && problem_cause == "USER_NOT_FOUND") {
        return kIllegalUe;
    }
    if (status == 404 && problem_cause == "CONTEXT_NOT_FOUND") {
        return kIdentityCannotBeDerived;
    }
    if (status == 422) {
        return kProtocolErrorUnspecified;
    }
    return std::nullopt;
}

NetworkDeregistrationAction network_deregistration_action(std::string_view reason) {
    // TS 23.502 4.2.2.2.2 step 14d: the UE is at another AMF. It has registered anew there, so its
    // sessions end; or it has moved, and they go on.
    if (reason == "UE_INITIAL_REGISTRATION" ||
        reason == "5GS_TO_EPS_MOBILITY_UE_INITIAL_REGISTRATION") {
        return {.tell_ue = false, .re_register = false, .release_sessions = true};
    }
    if (reason == "UE_REGISTRATION_AREA_CHANGE" || reason == "5GS_TO_EPS_MOBILITY") {
        return {.tell_ue = false, .re_register = false, .release_sessions = false};
    }
    if (reason == kSilentPhone) { // TS 24.501 5.3.7: implicitly, there is no one to tell
        return {.tell_ue = false, .re_register = false, .release_sessions = true};
    }
    // 4.2.2.3.3: SUBSCRIPTION_WITHDRAWN and the other decisions of the operator.
    return {.tell_ue = true,
            .re_register = reason == "REREGISTRATION_REQUIRED",
            .release_sessions = true};
}

UdmRegistration::UdmRegistration(UdmRegistrationSettings settings,
                                 std::string udm_base,
                                 const std::string& nrf_base,
                                 std::string amf_instance_id,
                                 json guami,
                                 bool ims_voice_over_ps,
                                 sbi_core::http2::TlsConfig tls)
    : settings_(settings), udm_base_(std::move(udm_base)),
      amf_instance_id_(std::move(amf_instance_id)), guami_(std::move(guami)),
      ims_voice_over_ps_(ims_voice_over_ps), client_(std::move(tls)),
      oauth_(client_, nrf_base + "/oauth2/token", amf_instance_id_, "nudm-uecm", "UDM") {
    client_.set_timeouts(settings_.timeout, settings_.timeout);
}

tl::expected<sbi_core::http2::ClientResponse, std::string>
UdmRegistration::send(const char* method,
                      const char* content_type,
                      const std::string& supi,
                      Access access,
                      const json& body) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        return tl::unexpected("no token: " + token.error());
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = peer_uris::udm_amf_registration(udm_base_, supi, access);
    req.headers.emplace("content-type", content_type);
    req.headers.emplace("authorization", "Bearer " + *token);
    req.body = body.dump();
    return client_.send(req);
}

std::optional<std::uint8_t> UdmRegistration::register_amf(UdmRegistrationRequest request) {
    request.amf_instance_id = amf_instance_id_;
    request.guami = guami_;
    request.ims_voice_over_ps = ims_voice_over_ps_;
    const auto resp = send(
        "PUT", "application/json", request.supi, request.access, udm_registration_body(request));
    if (resp.has_value() && resp->status / 100 == 2) {
        spdlog::info("amf: the UDM knows this AMF as the one of SUPI {} ({})",
                     request.supi,
                     sbi_name(request.access));
        return std::nullopt;
    }
    if (resp.has_value()) {
        if (const auto cause = udm_refusal_cause(
                static_cast<int>(resp->status), cause_of(*resp), request.access)) {
            spdlog::warn(
                "amf: the UDM refuses SUPI {}: {} {}", request.supi, resp->status, resp->body);
            return cause;
        }
    }
    spdlog::warn("amf: the UDM did not take the registration of SUPI {} ({}), registration {}",
                 request.supi,
                 resp.has_value() ? std::to_string(resp->status) + " " + resp->body : resp.error(),
                 settings_.reject_unanswered ? "refused" : "goes on");
    return settings_.reject_unanswered ? std::optional(kProtocolErrorUnspecified) : std::nullopt;
}

void UdmRegistration::purge(const std::string& supi, Access access) {
    const json body{{"guami", guami_}, {"purgeFlag", true}};
    std::string why;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto resp = send("PATCH", "application/merge-patch+json", supi, access, body);
        if (resp.has_value() && resp->status / 100 == 2) {
            spdlog::info("amf: SUPI {} purged at the UDM", supi);
            return;
        }
        // 403: another AMF is registered by now. 404: the UDM has forgotten it. Both are fine.
        if (resp.has_value() && (resp->status == 403 || resp->status == 404)) {
            spdlog::info("amf: nothing to purge at the UDM for SUPI {}: {}", supi, cause_of(*resp));
            return;
        }
        why = resp.has_value() ? std::to_string(resp->status) + " " + resp->body : resp.error();
    }
    spdlog::error("amf: SUPI {} not purged at the UDM: {}", supi, why);
}

} // namespace amf
