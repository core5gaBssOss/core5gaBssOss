#include "one_time_event.hpp"

#include <vector>

namespace chf {

tl::expected<EventKind, std::string>
event_kind(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request) {
    if (!request.oneTimeEvent.value_or(false)) {
        return EventKind::None;
    }
    if (!request.oneTimeEventType_.has_value() || request.oneTimeEventType_->value == "IEC") {
        return EventKind::Iec;
    }
    if (request.oneTimeEventType_->value == "PEC") {
        return EventKind::Pec;
    }
    return tl::unexpected("oneTimeEventType is neither IEC nor PEC: " +
                          request.oneTimeEventType_->value);
}

bool add_single_sms_usage(sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request,
                          std::int64_t rating_group,
                          SmsPhase phase) {
    if (!request.sMSChargingInformation.has_value() ||
        (request.multipleUnitUsage.has_value() && !request.multipleUnitUsage->empty())) {
        return false;
    }
    sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging usage{};
    usage.ratingGroup = static_cast<decltype(usage.ratingGroup)>(rating_group);
    if (phase == SmsPhase::Initial) {
        usage.requestedUnit.emplace().serviceSpecificUnits = 1;
    } else {
        sbi_gen::UsedUnitContainer_Nchf_ConvergedCharging used{};
        used.localSequenceNumber = 1;
        used.serviceSpecificUnits = request.sMSChargingInformation->sMSresult.has_value() ? 0 : 1;
        usage.usedUnitContainer.emplace().push_back(used);
    }
    request.multipleUnitUsage.emplace().push_back(usage);
    return true;
}

std::optional<std::uint64_t>
event_service_units(const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage) {
    std::optional<std::uint64_t> units;
    if (usage.usedUnitContainer.has_value()) {
        for (const auto& container : *usage.usedUnitContainer) {
            if (container.serviceSpecificUnits.has_value()) {
                units = units.value_or(0) + *container.serviceSpecificUnits;
            }
        }
    }
    if (!units.has_value() && usage.requestedUnit.has_value()) {
        units = usage.requestedUnit->serviceSpecificUnits;
    }
    return units;
}

std::optional<std::uint64_t>
asked_service_units(const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage) {
    if (!usage.requestedUnit.has_value() ||
        usage.requestedUnit->serviceSpecificUnits.value_or(0) == 0) {
        return std::nullopt;
    }
    return usage.requestedUnit->serviceSpecificUnits;
}

} // namespace chf
