#include "consent.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <regex>

namespace provisioning {

using nlohmann::json;

namespace {

// Our name, and the UcPurpose of TS29503_Nudm_SDM.yaml.
const std::map<std::string, std::string> kPurposes{{"location", "NW_CAP_EXPOSURE"},
                                                   {"edgeLocation", "EDGEAPP_UE_LOCATION"},
                                                   {"analytics", "ANALYTICS"},
                                                   {"modelTraining", "MODEL_TRAINING"},
                                                   {"energy", "ENERGY"}};

} // namespace

tl::expected<json, std::string> consent_document(const json& request) {
    static const std::regex kSupi("^imsi-[0-9]{5,15}$");
    const auto supi = request.find("supi");
    if (supi == request.end() || !supi->is_string() ||
        !std::regex_match(supi->get<std::string>(), kSupi)) {
        return tl::make_unexpected("supi: imsi- and 5 to 15 digits are needed");
    }
    json given = json::object();
    for (const auto& [name, value] : request.items()) {
        if (name == "supi") {
            continue;
        }
        const auto purpose = kPurposes.find(name);
        if (purpose == kPurposes.end()) {
            return tl::make_unexpected(name + ": not known");
        }
        if (!value.is_boolean()) {
            return tl::make_unexpected(name + ": true or false is needed");
        }
        given[purpose->second] = value.get<bool>() ? "CONSENT_GIVEN" : "CONSENT_NOT_GIVEN";
    }
    if (given.empty()) {
        return tl::make_unexpected("nothing is named that the customer agrees to or not");
    }
    return json{{"userConsentPerPurposeList", std::move(given)}};
}

json consent_shown(const std::string& supi, const json& document) {
    json out{{"supi", supi}};
    const auto given = document.value("userConsentPerPurposeList", json::object());
    for (const auto& [name, purpose] : kPurposes) {
        out[name] = given.value(purpose, std::string{}) == "CONSENT_GIVEN";
    }
    return out;
}

} // namespace provisioning
