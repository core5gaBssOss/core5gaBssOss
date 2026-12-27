#include "charging.hpp"

#include "sbi_core/datetime.hpp"

#include <chrono>
#include <cstdio>

namespace ddnmf {

using nlohmann::json;

json plmn_json(const Plmn& plmn, int mnc_digits) {
    std::array<char, 8> mcc{};
    std::array<char, 8> mnc{};
    std::snprintf(mcc.data(), mcc.size(), "%03d", plmn.mcc);
    std::snprintf(mnc.data(), mnc.size(), "%0*d", mnc_digits, plmn.mnc);
    return {{"mcc", mcc.data()}, {"mnc", mnc.data()}};
}

json service_part(const Event& event,
                  const json& home_plmn,
                  std::int64_t rating_group,
                  Units units) {
    json info{{"announcingUeHplmnIdentifier", home_plmn},
              {"proseFunctionality", "DIRECT_DISCOVERY"},
              {"directDiscoveryModel", "MODEL_A"},
              {"proseRequestTimestamp",
               sbi_core::format_rfc3339(std::chrono::system_clock::time_point(
                   std::chrono::seconds(event.unix_seconds)))}};
    if (event.kind == EventKind::Announcing) {
        info["proseEventType"] = "ANNOUNCING";
        info["roleOfUE"] = "ANNOUNCING_UE";
        info["announcingPlmnID"] = home_plmn;
    } else {
        info["proseEventType"] =
            event.kind == EventKind::Monitoring ? "MONITORING" : "MATCH_REPORT";
        info["roleOfUE"] = "MONITORING_UE";
        info["monitoringUeHplmnIdentifier"] = home_plmn;
        info["monitoringUEIdentifier"] = event.supi;
    }
    if (event.monitored_plmn.has_value()) {
        info["monitoredPlmnIdentifier"] = home_plmn; // no other is accepted
    }
    if (!event.application_id.empty()) {
        info["proseApplicationID"] = event.application_id;
    }
    if (!event.os_app_id.empty()) {
        info["ApplicationId"] = event.os_app_id;
    }
    json out{{"proSeChargingInformation", std::move(info)}};
    if (rating_group != 0) {
        json usage{{"ratingGroup", rating_group}};
        if (units == Units::Asked) {
            usage["requestedUnit"] = {{"serviceSpecificUnits", 1}};
        } else {
            usage["usedUnitContainer"] =
                json::array({json{{"localSequenceNumber", 1},
                                  {"serviceSpecificUnits", units == Units::Used ? 1 : 0}}});
        }
        out["multipleUnitUsage"] = json::array({std::move(usage)});
    }
    return out;
}

} // namespace ddnmf
