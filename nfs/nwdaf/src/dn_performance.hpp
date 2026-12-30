#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-0938: DN_PERFORMANCE (TS 23.288 V19.8.0 6.14.3, table 6.14.3-1), statistics of the traffic
// rate per DNN and S-NSSAI for named SUPIs, from the usage reports of the UPF that UE_COMMUNICATION
// collects too (ue_communication.hpp).
//
// A rate is what one PDU session sent and received from one report to the next, both directions
// together. Only a time in which something was sent counts (NOTE 3: "active traffic"), so a rate
// is known only to the reporting period: a burst within it is averaged over it.
//
// Not told, because nothing here measures it: packet delay and packet loss. The delays in the SMF's
// QOS_MON reports are made up for the lab (nfs/smf/src/qos_mon_producer.hpp), and the AF's own
// "Performance Data" (table 6.14.2-1) is not collected.

namespace nwdaf {

struct DnPerformanceQuery {
    std::vector<std::string> supis;
    std::optional<std::vector<std::string>> dnns;
    std::optional<std::vector<sbi_gen::Snssai>> snssais;
    std::vector<std::string> subsets; // TS 29.520 AnalyticsSubset; empty: average and maximum
    std::optional<std::string> order_criterion; // TS 29.520 DnPerfOrderingCriterion
    bool descending = false;
    std::optional<std::int64_t> max_objects;
    std::chrono::system_clock::time_point from;
    std::chrono::system_clock::time_point to;
};

// A query with the filters and requirements of `asked`: the JSON of an EventFilter or of an
// EventSubscription of TS 29.520, which name them alike. Its SUPIs and period are the caller's.
DnPerformanceQuery dn_performance_query(const nlohmann::json& asked);

std::vector<sbi_gen::DnPerfInfo> dn_performance(const std::vector<nlohmann::json>& items,
                                                const DnPerformanceQuery& query);

// The attribute of `asked` that cannot be served, and why. "tgtUe" is the target's.
std::optional<std::pair<std::string, std::string>>
dn_performance_request_error(const nlohmann::json& asked,
                             const std::optional<sbi_gen::TargetUeInformation>& target);

} // namespace nwdaf
