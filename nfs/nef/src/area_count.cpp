#include "area_count.hpp"

#include "sbi_core/datetime.hpp"

#include <chrono>
#include <utility>

namespace nef::area_count {

using sbi_gen::MonitoringEventSubscription;

bool is_area_count(const MonitoringEventSubscription& subscription) {
    return subscription.monitoringType.value == sbi_gen::MonitoringType::NUMBER_OF_UES_IN_AN_AREA;
}

tl::expected<sbi_gen::AmfCreateEventSubscription, InvalidAttribute>
at_amf(const MonitoringEventSubscription& subscription,
       const std::string& nef_instance_id,
       const std::string& callback) {
    const auto invalid = [](const char* attribute, const char* reason, bool missing = false) {
        return tl::unexpected(InvalidAttribute{attribute, reason, missing});
    };
    if (!subscription.locationType.has_value()) {
        return invalid("/locationType", "is needed", true);
    }
    const auto& type = subscription.locationType->value;
    if (type != sbi_gen::LocationType_MonitoringEvent::LAST_KNOWN_LOCATION &&
        type != sbi_gen::LocationType_MonitoringEvent::CURRENT_OR_LAST_KNOWN_LOCATION) {
        return invalid("/locationType", "only the last known location is counted");
    }
    if (subscription.externalGroupId.has_value()) {
        return invalid("/externalGroupId", "the UEs of a group are not counted separately");
    }
    if (subscription.subType.has_value()) {
        return invalid("/subType", "this filter is not supported");
    }
    if (subscription.sesEstInd.value_or(false)) {
        return invalid("/sesEstInd", "this filter is not supported");
    }
    if (!subscription.locationArea5G.has_value()) {
        return invalid("/locationArea5G", "is needed", true);
    }
    const auto& area = *subscription.locationArea5G;
    const auto filled = [](const auto& list) { return list.has_value() && !list->empty(); };
    // Part of an area would give a wrong number.
    if (!area.nwAreaInfo.has_value() || filled(area.geographicAreas) ||
        filled(area.civicAddresses) || filled(area.nwAreaInfo->ecgis) ||
        filled(area.nwAreaInfo->gRanNodeIds) ||
        !(filled(area.nwAreaInfo->tais) || filled(area.nwAreaInfo->ncgis))) {
        return invalid("/locationArea5G", "only tais and ncgis of nwAreaInfo are supported");
    }
    if (subscription.maximumNumberOfReports != 1 && !subscription.repPeriod.has_value()) {
        return invalid("/repPeriod", "repPeriod or maximumNumberOfReports 1 is needed", true);
    }
    if (subscription.repPeriod.has_value() && *subscription.repPeriod < 1) {
        return invalid("/repPeriod", "must be at least 1 s");
    }

    sbi_gen::PresenceInfo where;
    where.trackingAreaList = area.nwAreaInfo->tais;
    where.ncgiList = area.nwAreaInfo->ncgis;
    sbi_gen::AmfEventArea in;
    in.presenceInfo = std::move(where);
    sbi_gen::AmfEvent event;
    event.type.value = sbi_gen::AmfEventType::UES_IN_AREA_REPORT;
    event.immediateFlag = true;
    event.areaList = std::vector{std::move(in)};
    sbi_gen::AmfCreateEventSubscription out;
    out.subscription.eventList.push_back(std::move(event));
    out.subscription.eventNotifyUri = callback;
    out.subscription.notifyCorrelationId = "area";
    out.subscription.nfId = nef_instance_id;
    out.subscription.anyUE = true;
    out.subscription.options.emplace().trigger.value = sbi_gen::AmfEventTrigger::ONE_TIME;
    return out;
}

std::optional<std::int64_t> count_of(const sbi_gen::AmfCreatedEventSubscription& answer) {
    if (answer.reportList.has_value()) {
        for (const auto& report : *answer.reportList) {
            if (report.type.value == sbi_gen::AmfEventType::UES_IN_AREA_REPORT) {
                return report.numberOfUes;
            }
        }
    }
    return std::nullopt;
}

sbi_gen::MonitoringEventReport af_report(std::int64_t ues,
                                         const MonitoringEventSubscription& subscription) {
    sbi_gen::MonitoringEventReport out{};
    out.monitoringType = subscription.monitoringType;
    out.eventTime = sbi_core::format_rfc3339(std::chrono::system_clock::now());
    out.uePerLocationReport.emplace().ueCount = ues;
    return out;
}

} // namespace nef::area_count
