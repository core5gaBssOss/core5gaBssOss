#include "slice_status.hpp"

#include <algorithm>
#include <utility>

namespace nef::slice_status {

using nlohmann::json;
using sbi_gen::MonitoringEventSubscription;
using sbi_gen::MonitoringType;

tl::expected<AfServices, std::string> parse_af_services(const json& setting) {
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    AfServices out;
    for (const auto& [service, slice] : setting.items()) {
        try {
            out[service] = slice.get<sbi_gen::Snssai>();
        } catch (const json::exception& e) {
            return tl::unexpected(service + ": " + e.what());
        }
    }
    return out;
}

bool is_slice_status(const MonitoringEventSubscription& subscription) {
    const auto& type = subscription.monitoringType.value;
    return type == MonitoringType::NUM_OF_REGD_UES ||
           type == MonitoringType::NUM_OF_ESTD_PDU_SESSIONS;
}

bool is_one_time(const MonitoringEventSubscription& subscription) {
    return subscription.maximumNumberOfReports == 1 && subscription.immediateRep.value_or(false);
}

tl::expected<sbi_gen::SACEventSubscription, InvalidAttribute>
at_nsacf(const MonitoringEventSubscription& subscription,
         const AfServices& services,
         const std::string& nef_instance_id,
         const std::string& callback) {
    sbi_gen::SACEventSubscription out{};
    out.nfId = nef_instance_id;
    out.eventNotifyUri = callback;
    out.event.eventType.value = subscription.monitoringType.value; // the same names in both APIs
    out.event.immediateFlag = subscription.immediateRep;
    if (subscription.snssai.has_value()) {
        out.event.eventFilter.push_back(*subscription.snssai);
    } else if (subscription.afServiceId.has_value()) {
        const auto slice = services.find(*subscription.afServiceId);
        if (slice == services.end()) {
            return tl::unexpected(
                InvalidAttribute{"/afServiceId", "unknown AF service identifier"});
        }
        out.event.eventFilter.push_back(slice->second);
    } else {
        return tl::unexpected(InvalidAttribute{"/snssai", "snssai or afServiceId is needed", true});
    }
    if (subscription.maximumNumberOfReports.has_value()) {
        out.maxReports = *subscription.maximumNumberOfReports;
    }
    if (subscription.monitorExpireTime.has_value()) {
        out.expiry = *subscription.monitorExpireTime;
    }
    if (is_one_time(subscription)) {
        return out;
    }
    const bool ues = subscription.monitoringType.value == MonitoringType::NUM_OF_REGD_UES;
    if (subscription.tgtNsThreshold.has_value()) {
        const auto& threshold = *subscription.tgtNsThreshold;
        if (!(ues ? threshold.numericValNumUes.has_value() || threshold.percValueNumUes.has_value()
                  : threshold.numericValNumPduSess.has_value() ||
                        threshold.percValueNumPduSess.has_value())) {
            return tl::unexpected(
                InvalidAttribute{"/tgtNsThreshold", "no threshold for this monitoringType"});
        }
        out.event.eventTrigger.emplace().value = sbi_gen::SACEventTrigger::THRESHOLD;
        out.event.notifThreshold = threshold;
    } else if (subscription.repPeriod.has_value()) {
        if (*subscription.repPeriod < 1) {
            return tl::unexpected(InvalidAttribute{"/repPeriod", "must be at least 1 s"});
        }
        out.event.eventTrigger.emplace().value = sbi_gen::SACEventTrigger::PERIODIC;
        out.event.notificationPeriod = *subscription.repPeriod;
    } else {
        return tl::unexpected(
            InvalidAttribute{"/tgtNsThreshold", "tgtNsThreshold or repPeriod is needed", true});
    }
    return out;
}

sbi_gen::MonitoringEventReport af_report(const sbi_gen::SACEventReportItem& item,
                                         const MonitoringEventSubscription& subscription) {
    sbi_gen::MonitoringEventReport out{};
    out.monitoringType = subscription.monitoringType;
    out.eventTime = item.timeStamp;
    out.afServiceId = subscription.afServiceId;
    out.nSStatusInfo = item.sliceStautsInfo;
    if (!out.nSStatusInfo.has_value() || !subscription.nsRepFormat.has_value()) {
        return out;
    }
    const bool percentage = subscription.nsRepFormat->value == sbi_gen::SACRepFormat::PERCENTAGE;
    for (auto* reached : {&out.nSStatusInfo->reachedNumUes, &out.nSStatusInfo->reachedNumPduSess}) {
        if (!reached->has_value()) {
            continue;
        }
        auto& info = **reached;
        if (!percentage) {
            info.percValueNumUes.reset();
            info.percValueNumPduSess.reset();
        } else if (info.percValueNumUes.has_value() || info.percValueNumPduSess.has_value()) {
            info.numericValNumUes.reset();
            info.numericValNumPduSess.reset();
        } // a slice without a maximum has no percentage: the number stays
    }
    return out;
}

} // namespace nef::slice_status
