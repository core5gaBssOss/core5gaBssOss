#pragma once

// ADR-0898: network slice status for an AF (TS 29.522 4.4.2, feature NSAC): the MonitoringEvent
// subscription of TS 29.122 for NUM_OF_REGD_UES and NUM_OF_ESTD_PDU_SESSIONS, served by the NSACF
// over N82, Nnsacf_SliceEventExposure (TS 29.536). What goes over the wire is in main.cpp.

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <tl/expected.hpp>

#include "TS29122_MonitoringEvent.hpp"
#include "TS26510_CommonData_grp.hpp"

namespace nef::slice_status {

// The `af_services` setting: the slice behind each AF service identifier, for an AF that is not
// told the S-NSSAI (TS 29.522 4.4.2 step 3).
using AfServices = std::map<std::string, sbi_gen::Snssai>;

tl::expected<AfServices, std::string> parse_af_services(const nlohmann::json& setting);

// Whether the NSACF serves this monitoring type.
bool is_slice_status(const sbi_gen::MonitoringEventSubscription& subscription);

// One report in the answer and no subscription (TS 29.522 4.4.2 NOTE 3).
bool is_one_time(const sbi_gen::MonitoringEventSubscription& subscription);

struct Invalid {
    std::string attribute; // a JSON pointer
    std::string reason;
    bool missing = false;
};

// What the NEF asks of the NSACF for it.
tl::expected<sbi_gen::SACEventSubscription, Invalid>
at_nsacf(const sbi_gen::MonitoringEventSubscription& subscription,
         const AfServices& services,
         const std::string& nef_instance_id,
         const std::string& callback);

// The AF's report of an NSACF report: the number, or the percentage when the AF asked for that.
sbi_gen::MonitoringEventReport af_report(const sbi_gen::SACEventReportItem& item,
                                         const sbi_gen::MonitoringEventSubscription& subscription);

} // namespace nef::slice_status
