#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-0756: UE_COMMUNICATION (TS 23.288 V19.7.0 6.7.3), statistics for one SUPI.
// Input (Table 6.7.3.2-1, "UE communication" from the UPF): the UPF's TS 29.564
// USER_DATA_USAGE_MEASURES NotificationItems (ADR-0661), requested through the SMF's
// Nsmf_EventExposure UPF_EVENT relay (6.7.3.4 step 2c, ADR-0662) and delivered to the NWDAF
// directly by the UPF (step 2f). Each item is one PDU session's CUMULATIVE uplink/downlink octets.
// A communication is a run of consecutive reports in which the session's volume grew
// ("usage-based communication", user-approved 2026-12-07): it starts at the report before the
// first growth and stops at the last report that grew. Start and stop are therefore known only
// to the reporting period.
// Output (Table 6.7.3.3-1): TS 29.520 UeCommunication, one per traffic characterization (DNN,
// S-NSSAI) seen, with the average and variance of start time, duration and UL/DL volume, and the
// periodic communication indicator.

namespace nwdaf {

// One detected communication of one PDU session.
struct Communication {
    std::chrono::system_clock::time_point start;
    std::chrono::system_clock::time_point stop;
    std::uint64_t ul_octets = 0;
    std::uint64_t dl_octets = 0;
    std::string dnn;                      // empty: the report carried none
    std::optional<nlohmann::json> snssai; // the report's Snssai, verbatim
};

// The collected reports of one PDU session, sorted by time, one per time. The octets are
// cumulative.
struct UsageReport {
    std::chrono::system_clock::time_point at;
    std::uint64_t ul = 0;
    std::uint64_t dl = 0;
    // ADR-0942: uplink and downlink per flow description, in the two above too.
    std::map<std::string, std::pair<std::uint64_t, std::uint64_t>> flows{};
};
struct UsageSession {
    std::string dnn;                      // empty: the report carried none
    std::optional<nlohmann::json> snssai; // the report's Snssai, verbatim
    std::vector<UsageReport> reports;     // at least one
};
std::vector<UsageSession> usage_sessions(const std::vector<nlohmann::json>& items,
                                         const std::string& supi);

// What the session sent from one report to the next. A count that went down was reset (e.g. the
// URR was re-created) and counts from zero.
struct UsageGrowth {
    std::uint64_t ul = 0;
    std::uint64_t dl = 0;
};
UsageGrowth usage_growth(const UsageReport& from, const UsageReport& to);

// The same slice: SST and SD, the SD without regard to case.
bool same_snssai(const nlohmann::json& reported, const sbi_gen::Snssai& wanted);

struct UeCommunicationQuery {
    std::string supi;
    std::optional<std::vector<std::string>> dnns;
    std::optional<std::vector<sbi_gen::Snssai>> snssais;
    std::chrono::system_clock::time_point from;
    std::chrono::system_clock::time_point to;
    std::string order_criterion = "START_TIME"; // TS 29.520 UeCommOrderCriterion
    std::string order_direction = "ASCENDING";  // TS 29.520 MatchingDirection
    std::optional<std::int64_t> max_objects;
    // A UE communicates periodically when it has at least 3 communications of one traffic
    // characterization and the standard deviation of the intervals between their starts is at
    // most this fraction of the mean interval (config: ue_communication.periodic_max_cv).
    double periodic_max_cv = 0.1;
};

// TS 29.571 TrafficVolume ("^\d+(\.\d+)? (B|kB|MB|GB|TB)$", x1000 multipliers) in octets.
std::optional<std::uint64_t> traffic_volume_octets(const std::string& volume);

// The USER_DATA_USAGE_MEASURES items of one TS 29.564 NotificationData that name a SUPI, verbatim.
// Tolerant of a malformed body: returns what it can, never throws.
std::vector<nlohmann::json> usage_items(const nlohmann::json& notification_data);

// The communications of `supi` in the collected items (any order), sorted by start.
std::vector<Communication> communications(const std::vector<nlohmann::json>& items,
                                          const std::string& supi);

std::vector<sbi_gen::UeCommunication> ue_communication(const std::vector<nlohmann::json>& items,
                                                       const UeCommunicationQuery& query);

// Why a request for UE_COMMUNICATION cannot be served, or nullopt: the target must be exactly one
// SUPI (UeCommunication carries no UE identity), and Application IDs are refused because the UPF
// measures per PDU session, not per application.
std::optional<std::string>
ue_communication_target_error(const std::optional<sbi_gen::TargetUeInformation>& target);
std::optional<std::string>
ue_communication_app_error(const std::optional<std::vector<std::string>>& app_ids);

// The Nsmf_EventExposure subscription (TS 29.508 NsmfEventExposure) the NWDAF creates at the SMF
// for one SUPI: UPF_EVENT with USER_DATA_USAGE_MEASURES, volume, per flow (which tells the
// session too, ADR-0942), PERIODIC.
nlohmann::json smf_usage_subscription(const std::string& supi,
                                      const std::string& notif_id,
                                      const std::string& notif_uri,
                                      std::int64_t report_period_seconds);

// config.ue_communication: {"report_period_seconds": >0, "periodic_max_cv": >=0}. Absent: the
// defaults (10 s, 0.1). An error message when a value is out of range or the wrong type.
struct UeCommunicationConfig {
    std::int64_t report_period_seconds = 10;
    double periodic_max_cv = 0.1;
};
std::optional<UeCommunicationConfig> parse_ue_communication_config(const nlohmann::json& config,
                                                                   std::string& error);

} // namespace nwdaf
