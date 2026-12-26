#include "session_events.hpp"

namespace udm {

using nlohmann::json;

std::optional<json> smf_subscription(const json& subscription,
                                     const std::string& supi,
                                     const std::string& udm_instance_id) {
    const auto configurations = subscription.find("monitoringConfigurations");
    if (configurations == subscription.end() || !configurations->is_object()) {
        return std::nullopt;
    }
    for (const auto& [reference, configuration] : configurations->items()) {
        const auto type = configuration.value("eventType", std::string{});
        // TS 29.503 table 6.4.6.3.3-1: the last two are deprecated names of the same event.
        if (type != "PDN_CONNECTIVITY_STATUS" && type != "PDU_SES_EST" && type != "PDU_SES_REL") {
            continue;
        }
        json out{
            {"supi", supi},
            {"nfId", udm_instance_id},
            {"notifId", subscription.value("notifyCorrelationId", reference)},
            {"notifUri", subscription.at("callbackReference")},
            {"eventSubs", json::array({{{"event", "PDU_SES_EST"}}, {{"event", "PDU_SES_REL"}}})}};
        if (const auto cfg = configuration.find("pduSessionStatusCfg");
            cfg != configuration.end() && cfg->contains("dnn")) {
            out["dnn"] = cfg->at("dnn");
        }
        if (const auto options = subscription.find("reportingOptions");
            options != subscription.end()) {
            if (options->contains("maxNumOfReports")) {
                out["maxReportNbr"] = options->at("maxNumOfReports");
            }
            if (options->contains("expiry")) {
                out["expiry"] = options->at("expiry");
            }
        }
        return out;
    }
    return std::nullopt;
}

} // namespace udm
