#include "charging.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <set>
#include <stdexcept>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // ChargingDataRequest (TS32291_Nchf_ConvergedCharging.yaml)

namespace ees {

using nlohmann::json;

tl::expected<ChargingSettings, std::string> parse_charging(const json& setting) {
    static const std::set<std::string> kKnown{"enabled",
                                              "chf_base_url",
                                              "mode",
                                              "registration_rating_group",
                                              "discovery_rating_group",
                                              "relocation_rating_group",
                                              "relocation_status_rating_group",
                                              "relocation_events_rating_group",
                                              "location_rating_group",
                                              "session_with_qos_rating_group",
                                              "client_information_rating_group",
                                              "timeout_ms",
                                              "retry_interval_ms",
                                              "workers",
                                              "max_queued"};
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    for (const auto& [key, value] : setting.items()) {
        if (!kKnown.contains(key)) {
            return tl::unexpected("unknown setting " + key);
        }
    }
    ChargingSettings out;
    try {
        const auto positive = [&](const char* name, std::int64_t fallback) {
            const auto value = setting.value(name, fallback);
            if (value < 1) {
                throw std::invalid_argument(std::string(name) + " must be at least 1");
            }
            return value;
        };
        const auto rating_group = [&](const char* name) {
            const auto value = setting.value(name, std::int64_t{0});
            if (value < 0 || value > 0xFFFFFFFFLL) {
                throw std::invalid_argument(std::string(name) + " is out of range");
            }
            return value;
        };
        out.enabled = setting.value("enabled", false);
        out.chf_base_url = setting.value("chf_base_url", "");
        const auto mode = setting.value("mode", "PEC");
        if (mode != "PEC" && mode != "IEC") {
            return tl::unexpected("mode must be PEC or IEC");
        }
        out.ask_first = mode == "IEC";
        out.registration_rating_group = rating_group("registration_rating_group");
        out.discovery_rating_group = rating_group("discovery_rating_group");
        out.relocation_rating_group = rating_group("relocation_rating_group");
        out.relocation_status_rating_group = rating_group("relocation_status_rating_group");
        out.relocation_events_rating_group = rating_group("relocation_events_rating_group");
        out.location_rating_group = rating_group("location_rating_group");
        out.session_with_qos_rating_group = rating_group("session_with_qos_rating_group");
        out.client_information_rating_group = rating_group("client_information_rating_group");
        out.sending.timeout = std::chrono::milliseconds(positive("timeout_ms", 3000));
        out.sending.retry_interval = std::chrono::milliseconds(positive("retry_interval_ms", 2000));
        out.sending.workers = static_cast<std::size_t>(positive("workers", 2));
        out.sending.max_queued = static_cast<std::size_t>(positive("max_queued", 10000));
    } catch (const std::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    if (out.enabled && !out.chf_base_url.starts_with("https://") &&
        !out.chf_base_url.starts_with("http://")) {
        return tl::unexpected("chf_base_url is needed");
    }
    // Without units the CHF has nothing to check the account for.
    if (out.enabled && out.ask_first &&
        (out.registration_rating_group == 0 || out.discovery_rating_group == 0)) {
        return tl::unexpected(
            "mode IEC needs registration_rating_group and discovery_rating_group");
    }
    return out;
}

json charging_request(const ServiceEvent& event,
                      const std::string& ees_instance_id,
                      std::int64_t rating_group,
                      std::optional<int> result) {
    json info{{"aPIName", event.service.api}, {"aPIDirection", "INVOCATION"}};
    if (!event.ue.empty()) {
        info["externalIndividualIdentifier"] = event.ue;
    }
    if (result.has_value()) {
        info["aPIResultCode"] = *result;
    }
    json body{
        {"subscriberIdentifier", event.account},
        {"nfConsumerIdentification", {{"nodeFunctionality", "EES"}, {"nFName", ees_instance_id}}},
        {"invocationTimeStamp", sbi_core::format_rfc3339(event.at)},
        {"invocationSequenceNumber", 1},
        {"oneTimeEvent", true},
        {"oneTimeEventType", result.has_value() ? "PEC" : "IEC"},
        {"easid", event.eas_id},
        {event.service.exposed ? "exposedEdgeEnablingServiceChargingInformation"
                               : "directEdgeEnablingServiceChargingInformation",
         info}};
    if (!event.provider.empty()) {
        body["eASProviderIdentifier"] = event.provider;
    }
    if (rating_group != 0) {
        json usage{{"ratingGroup", rating_group}};
        if (result.has_value()) {
            const bool done = *result >= 200 && *result < 300;
            usage["usedUnitContainer"] =
                json::array({{{"localSequenceNumber", 1}, {"serviceSpecificUnits", done ? 1 : 0}}});
        } else {
            usage["requestedUnit"] = {{"serviceSpecificUnits", 1}};
        }
        body["multipleUnitUsage"] = json::array({usage});
    }
    // Read back through the generated DTO, so a wrong shape fails here.
    return body.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>();
}

Charging::Charging(ChargingSettings settings,
                   std::string ees_instance_id,
                   const std::string& nrf_base,
                   sbi_core::http2::TlsConfig tls)
    : settings_(std::move(settings)), ees_instance_id_(std::move(ees_instance_id)),
      events_(settings_.sending, "ees", ees_instance_id_, nrf_base, std::move(tls)) {}

sbi_core::ChargingEvent Charging::to_send(const ServiceEvent& event,
                                          std::optional<int> result) const {
    return {.chf_base_url = settings_.chf_base_url,
            .body = charging_request(
                        event, ees_instance_id_, settings_.*event.service.rating_group, result)
                        .dump(),
            .idempotency_key = sbi_core::generate_uuid_v4(),
            .what = std::string(event.service.api) + " of " + event.account};
}

bool Charging::asks_first(const ServiceEvent& event) const {
    return settings_.ask_first && settings_.*event.service.rating_group != 0;
}

Charging::Answer Charging::before(const ServiceEvent& event) {
    if (!settings_.enabled || !asks_first(event)) {
        return Answer::Granted;
    }
    const auto answer = events_.ask(to_send(event, std::nullopt));
    if (answer.has_value() && answer->status == 201) {
        return Answer::Granted;
    }
    // Any other answer than a refusal is a CHF that does not work (TS 32.291 table 6.1.7.3-1).
    if (answer.has_value() && answer->status == 403) {
        spdlog::warn("ees: the CHF refuses {} for {}", event.service.api, event.account);
        return Answer::Refused;
    }
    spdlog::error("ees: no charging of {} for {}: {}",
                  event.service.api,
                  event.account,
                  answer ? std::to_string(answer->status) + " " + answer->body : answer.error());
    return Answer::NoAnswer;
}

void Charging::after(const ServiceEvent& event, int result) {
    if (!asks_first(event)) {
        report(event, result);
    }
}

void Charging::report(const ServiceEvent& event, int result) {
    if (settings_.enabled) {
        events_.report(to_send(event, result));
    }
}

} // namespace ees
