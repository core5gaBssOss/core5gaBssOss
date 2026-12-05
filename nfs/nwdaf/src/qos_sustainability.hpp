#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-0742: QOS_SUSTAINABILITY (TS 23.288 6.9), statistics, RAN UE throughput threshold only.
// Input: the OAM records the NWDAF collected into the `oam_pm` timeline (ADR-0741) -- TS 28.552
// 5.1.1.3.1 DRB.UEThpDl / 5.1.1.3.3 DRB.UEThpUl per NRCellDU and granularity period. Today these
// come from the SIMULATED OAM source (ADR-0740), and every record says so.
// Output: TS 29.520 QosSustainabilityInfo -- per granularity period, S-NSSAI and requested
// ranUeThrouThd, the NR cells (areaInfo.ncgis) whose throughput was below that threshold.

namespace nwdaf {

// An OAM-measured cell and the identities the analytics output names it by (config: oam_cells).
struct OamCell {
    std::string dn; // the measObjDn of its NRCellDU
    sbi_gen::Ncgi ncgi;
    std::optional<sbi_gen::Tai_CommonData> tai;
};

struct QosSustainabilityQuery {
    std::vector<std::string> thresholds; // TS 29.571 BitRate strings (ranUeThrouThds)
    std::optional<std::int64_t> five_qi; // qosRequ.5qi
    std::optional<std::vector<sbi_gen::Snssai>> snssais;
    std::optional<sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl> area;
    std::string direction = "DL"; // which TS 28.552 throughput the threshold is compared with
    std::chrono::system_clock::time_point from;
    std::chrono::system_clock::time_point to;
    std::optional<std::int64_t> max_objects;
};

bool cell_in_area(const OamCell& cell,
                  const std::optional<sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl>& area);

// The (S-NSSAI, value) pairs of one throughput record: the S-NSSAI subcounters (.SNSSAI) when
// slices are given, else the 5QI subcounter (.QOS) when a 5QI is, else the cell total. Throws
// nlohmann::json::exception on a malformed record.
std::vector<std::pair<std::optional<nlohmann::json>, double>>
throughput_values(const nlohmann::json& record,
                  const std::optional<std::vector<sbi_gen::Snssai>>& snssais,
                  const std::optional<std::int64_t>& five_qi);

// TS 29.571 BitRate ("^\d+(\.\d+)? (bps|Kbps|Mbps|Gbps|Tbps)$") in kbit/s, the TS 28.552 unit.
std::optional<double> bitrate_kbps(const std::string& bitrate);

// Why this subscription's QOS_SUSTAINABILITY cannot be served, or nullopt.
std::optional<std::string>
qos_sustainability_request_error(const sbi_gen::EventSubscription_Nnwdaf_EventsSubscription& es);

std::vector<sbi_gen::QosSustainabilityInfo>
qos_sustainability(const std::vector<nlohmann::json>& oam_records,
                   const std::vector<OamCell>& cells,
                   const QosSustainabilityQuery& query);

// config.oam_cells: [{"dn", "ncgi": Ncgi, "tai": Tai}] (absent: none).
std::vector<OamCell> parse_oam_cells(const nlohmann::json& config);

} // namespace nwdaf
