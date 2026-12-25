#pragma once

// ADR-0899: how many UEs are in an area, for an AF (TS 29.522 4.4.2, TS 29.122 4.4.2.2.3): the
// MonitoringEvent subscription NUMBER_OF_UES_IN_AN_AREA, answered by the AMFs over N51,
// Namf_EventExposure UES_IN_AREA_REPORT (TS 29.518). What goes over the wire is in main.cpp.

#include <cstdint>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "TS26510_CommonData_grp.hpp"
#include "TS29122_MonitoringEvent.hpp"
#include "monitoring_mapping.hpp"

namespace nef::area_count {

bool is_area_count(const sbi_gen::MonitoringEventSubscription& subscription);

// The request for each AMF: one report in the answer, from the last known locations.
tl::expected<sbi_gen::AmfCreateEventSubscription, InvalidAttribute>
at_amf(const sbi_gen::MonitoringEventSubscription& subscription,
       const std::string& nef_instance_id,
       const std::string& callback);

// The number in an AMF's answer, if it holds one.
std::optional<std::int64_t> count_of(const sbi_gen::AmfCreatedEventSubscription& answer);

sbi_gen::MonitoringEventReport af_report(std::int64_t ues,
                                         const sbi_gen::MonitoringEventSubscription& subscription);

} // namespace nef::area_count
