#include "hss_client.hpp"

#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <utility>

#include "TS29562_Nhss_imsSDM.hpp"
#include "TS29562_Nhss_imsUECM.hpp"
#include "ims_sip/identity.hpp"

namespace icscf {
namespace {

using nlohmann::json;
using namespace std::chrono_literals;

tl::unexpected<HssError> malformed(const std::string& what) {
    return tl::unexpected(
        HssError{.kind = HssError::Kind::kFailed, .detail = "malformed HSS answer: " + what});
}

Assistance to_assistance(const sbi_gen::ScscfSelectionAssistanceInformation& info) {
    Assistance out;
    out.names = info.scscfNames.value_or(std::vector<std::string>{});
    if (info.scscfCapabilityList) {
        const auto& list = *info.scscfCapabilityList;
        if (list.mandatoryCapabilityList) {
            out.mandatory.assign(list.mandatoryCapabilityList->begin(),
                                 list.mandatoryCapabilityList->end());
        }
        if (list.optionalCapabilityList) {
            out.optional.assign(list.optionalCapabilityList->begin(),
                                list.optionalCapabilityList->end());
        }
    }
    return out;
}

bool usable(const Assistance& assistance) {
    for (const auto& name : assistance.names) {
        if (!ims_sip::valid_sip_uri(name)) {
            return false;
        }
    }
    return true;
}

} // namespace

SbiHss::SbiHss(sbi_core::http2::TlsConfig tls, std::string hss_base)
    : client_(std::move(tls)), hss_base_(std::move(hss_base)) {
    client_.set_timeouts(2s, 5s);
}

tl::expected<std::string, HssError> SbiHss::call(sbi_core::http2::ClientRequest request) {
    request.url.insert(0, hss_base_);
    const auto response = client_.send(request);
    if (!response) {
        return tl::unexpected(
            HssError{.kind = HssError::Kind::kFailed, .detail = response.error()});
    }
    if (response->status == 200) {
        return response->body;
    }
    const auto problem = json::parse(response->body, nullptr, false);
    const std::string cause = problem.is_object() ? problem.value("cause", "") : "";
    auto kind = HssError::Kind::kFailed;
    if (response->status == 404 && cause != "DATA_NOT_FOUND") {
        kind = HssError::Kind::kUnknownUser;
    } else if (response->status >= 400 && response->status < 500 && response->status != 401 &&
               response->status != 429) { // those two are about us, not about the user
        kind = HssError::Kind::kRefused;
    }
    return tl::unexpected(HssError{
        .kind = kind, .detail = "HSS answered " + std::to_string(response->status) + " " + cause});
}

tl::expected<Location, HssError>
SbiHss::authorize(const std::string& impu, const std::optional<Registration>& registration) {
    using Type = sbi_gen::AuthorizationType;
    sbi_gen::AuthorizationRequest body;
    body.authorizationType.value =
        registration && registration->deregistration ? Type::DEREGISTRATION : Type::REGISTRATION;
    if (registration) {
        body.impi = registration->impi;
        if (!registration->visited_network.empty()) {
            body.visitedNetworkIdentifier = registration->visited_network;
        }
    }
    sbi_core::http2::ClientRequest request;
    request.method = "POST";
    request.url = "/nhss-ims-uecm/v1/" + sbi_core::uri::encode_path_segment(impu) + "/authorize";
    request.headers.emplace("content-type", "application/json");
    request.body = json(body).dump();
    const auto answer = call(std::move(request));
    if (!answer) {
        return tl::unexpected(answer.error());
    }
    try {
        const auto result = json::parse(*answer).get<sbi_gen::AuthorizationResponse>();
        Location out;
        if (result.cscfServerName) {
            if (!ims_sip::valid_sip_uri(*result.cscfServerName)) {
                return malformed("cscfServerName");
            }
            out.server_name = *result.cscfServerName;
        } else if (result.scscfSelectionAssistanceInfo) {
            out.assistance = to_assistance(*result.scscfSelectionAssistanceInfo);
            if (!usable(out.assistance)) {
                return malformed("scscfNames");
            }
        } else {
            return malformed("neither cscfServerName nor scscfSelectionAssistanceInfo");
        }
        return out;
    } catch (const json::exception& error) {
        return malformed(error.what());
    }
}

tl::expected<Assistance, HssError> SbiHss::assistance(const std::string& impu) {
    sbi_core::http2::ClientRequest request;
    request.method = "GET";
    request.url = "/nhss-ims-sdm/v1/" + sbi_core::uri::encode_path_segment("impu-" + impu) +
                  "/ims-data/location-data/scscf-selection-assistance-info";
    const auto answer = call(std::move(request));
    if (!answer) {
        // TS 29.562 table 6.2.3: DATA_NOT_FOUND "indicates that any S-CSCF can be selected".
        if (answer.error().detail.ends_with("404 DATA_NOT_FOUND")) {
            return Assistance{};
        }
        return tl::unexpected(answer.error());
    }
    try {
        auto out =
            to_assistance(json::parse(*answer).get<sbi_gen::ScscfSelectionAssistanceInformation>());
        return usable(out) ? tl::expected<Assistance, HssError>(std::move(out))
                           : malformed("scscfNames");
    } catch (const json::exception& error) {
        return malformed(error.what());
    }
}

} // namespace icscf
