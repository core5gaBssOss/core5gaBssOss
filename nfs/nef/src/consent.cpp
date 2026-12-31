#include "consent.hpp"

#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <utility>

namespace nef {

Consent::Consent(Settings settings, influence::Broker& core, std::string udm_base_url)
    : settings_(std::move(settings)), core_(core), udm_base_url_(std::move(udm_base_url)) {}

std::optional<std::pair<int, std::string>>
Consent::refused_edge_server(const std::string& caller, const nlohmann::json& subscription) const {
    if (!settings_.for_location || !settings_.edge_servers.contains(caller)) {
        return std::nullopt;
    }
    // TS 29.122 5.3.4: UserConsentRevocation is feature 27, in the 7th digit from the right.
    const auto features = subscription.value("supportedFeatures", std::string{});
    const auto digit = features.size() < 7 ? '0' : features[features.size() - 7];
    if ((std::stoi(std::string(1, digit), nullptr, 16) & 0x4) == 0) {
        return std::pair(403, "CONSENT_REVOCATION_NOT_SUPPORTED");
    }
    if (subscription.value("revocationNotifUri", std::string{}).empty()) {
        return std::pair(400, "MANDATORY_IE_MISSING");
    }
    return std::nullopt;
}

std::string Consent::purpose_of(const std::string& caller) const {
    return settings_.edge_servers.contains(caller) ? "EDGEAPP_UE_LOCATION" : "NW_CAP_EXPOSURE";
}

std::optional<bool> Consent::to_location(const std::string& gpsi, const std::string& caller) {
    if (!settings_.for_location) {
        return true;
    }
    using sbi_core::uri::encode_path_segment;
    const auto sdm = udm_base_url_ + "/nudm-sdm/v2/";
    const auto who =
        core_.ask("GET", sdm + encode_path_segment(gpsi) + "/id-translation-result", nullptr);
    if (!who.has_value()) {
        return who.error().status == 404 ? std::optional(false) : std::nullopt;
    }
    const auto supi = who->at("body").value("supi", std::string{});
    const auto given = core_.ask("GET", sdm + encode_path_segment(supi) + "/uc-data", nullptr);
    if (!given.has_value()) {
        return given.error().status == 404 ? std::optional(false) : std::nullopt;
    }
    return given->at("body")
               .value("userConsentPerPurposeList", nlohmann::json::object())
               .value(purpose_of(caller), std::string{}) == "CONSENT_GIVEN";
}

} // namespace nef
