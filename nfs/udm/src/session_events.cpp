#include "session_events.hpp"

#include <cstdint>
#include <stdexcept>
#include <utility>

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

namespace {

constexpr const char* kLocation = "LOCATION_REPORTING";

// The reference and the configuration of the location event.
std::optional<std::pair<std::string, json>> location_event(const json& subscription) {
    const auto configurations = subscription.find("monitoringConfigurations");
    if (configurations != subscription.end() && configurations->is_object()) {
        for (const auto& [reference, configuration] : configurations->items()) {
            if (configuration.value("eventType", std::string{}) == kLocation) {
                return std::pair(reference, configuration);
            }
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<json> amf_subscription(const json& subscription,
                                     const std::string& supi,
                                     const std::string& udm_instance_id) {
    const auto wanted = location_event(subscription);
    if (!wanted.has_value()) {
        return std::nullopt;
    }
    json event{{"type", "LOCATION_REPORT"}};
    if (wanted->second.value("immediateFlag", false)) {
        event["immediateFlag"] = true;
    }
    json mode{{"trigger", "CONTINUOUS"}};
    if (const auto options = subscription.find("reportingOptions"); options != subscription.end()) {
        if (options->contains("maxNumOfReports")) {
            if (options->at("maxNumOfReports") == 1) {
                mode["trigger"] = "ONE_TIME";
            } else {
                mode["maxReports"] = options->at("maxNumOfReports");
            }
        }
        if (options->contains("expiry")) {
            mode["expiry"] = options->at("expiry");
        }
    }
    return json{{"subscription",
                 {{"eventList", json::array({std::move(event)})},
                  {"eventNotifyUri", subscription.at("callbackReference")},
                  {"notifyCorrelationId", subscription.value("notifyCorrelationId", wanted->first)},
                  {"nfId", udm_instance_id},
                  {"supi", supi},
                  {"options", std::move(mode)}}}};
}

json location_reports(const json& subscription, const json& answer) {
    auto out = json::array();
    const auto wanted = location_event(subscription);
    const auto reports = answer.is_object() ? answer.find("reportList") : answer.end();
    if (!wanted.has_value() || reports == answer.end() || !reports->is_array()) {
        return out;
    }
    std::int64_t reference = 0;
    try {
        reference = std::stoll(wanted->first);
    } catch (const std::exception&) {
        return out; // ReferenceId is a Uint64: a non-numeric key has none
    }
    for (const auto& report : *reports) {
        if (report.contains("location") && report.contains("timeStamp")) {
            out.push_back({{"referenceId", reference},
                           {"eventType", kLocation},
                           {"timeStamp", report.at("timeStamp")},
                           {"report", {{"location", report.at("location")}}}});
        }
    }
    return out;
}

} // namespace udm
