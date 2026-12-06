// ADR-0742: QOS_SUSTAINABILITY (TS 23.288 6.9) from the collected OAM throughput -- RAN UE
// throughput thresholds. Records are built by the SIMULATED OAM source's own generator
// (ADR-0740) and turned into collection records by the NWDAF's collector (ADR-0741), so the
// test runs on exactly what the lab produces.

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <fstream>

#include "oam_collect.hpp"
#include "pm_generator.hpp"
#include "qos_sustainability.hpp"
#include "sim_config.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json read_json(const char* path) {
    std::ifstream in(path);
    return json::parse(in);
}

std::chrono::system_clock::time_point at(const char* t) {
    return *sbi_core::parse_rfc3339(t);
}

// The lab's two simulated cells, 15-minute periods from 18:45 to 19:15: config/oam-pm.json's
// scenario cuts cell 1's DL throughput to 0.3x from 19:00 to 19:30.
std::vector<json> lab_records() {
    auto sim = oam_pm::parse_sim_config(read_json(OAM_PM_CONFIG));
    EXPECT_TRUE(sim.has_value());
    const oam_pm::JobSpec job{.job_id = "j",
                              .objects = {0, 1},
                              .measurements = {"DRB.UEThpDl"},
                              .granularity_seconds = 900};
    const auto file =
        oam_pm::build_pm_file(*sim, job, at("2026-12-03T18:45:00Z"), at("2026-12-03T19:15:00Z"));
    auto records = nwdaf::records_from_pm_file(file);
    EXPECT_TRUE(records.has_value());
    return *records;
}

nwdaf::QosSustainabilityQuery query(std::vector<std::string> thresholds) {
    nwdaf::QosSustainabilityQuery q;
    q.thresholds = std::move(thresholds);
    q.from = at("2026-12-03T18:00:00Z");
    q.to = at("2026-12-03T20:00:00Z");
    return q;
}

std::vector<nwdaf::OamCell> lab_cells() {
    return nwdaf::parse_oam_cells(read_json(NWDAF_CONFIG));
}

TEST(NwdafQosSustainability, BitRateIsTs29571s) {
    EXPECT_DOUBLE_EQ(*nwdaf::bitrate_kbps("40 Mbps"), 40000.0);
    EXPECT_DOUBLE_EQ(*nwdaf::bitrate_kbps("1.5 Gbps"), 1.5e6);
    EXPECT_DOUBLE_EQ(*nwdaf::bitrate_kbps("500 bps"), 0.5);
    EXPECT_FALSE(nwdaf::bitrate_kbps("40Mbps"));
    EXPECT_FALSE(nwdaf::bitrate_kbps("40 mbps"));
}

TEST(NwdafQosSustainability, OnlyRanUeThroughputThresholdsAreServed) {
    sbi_gen::EventSubscription_Nnwdaf_EventsSubscription es;
    es.event.value = sbi_gen::NwdafEvent::QOS_SUSTAINABILITY;
    EXPECT_TRUE(nwdaf::qos_sustainability_request_error(es));
    es.ranUeThrouThds = std::vector<std::string>{"40 Mbps"};
    EXPECT_FALSE(nwdaf::qos_sustainability_request_error(es));
    es.ranUeThrouThds = std::vector<std::string>{"fast"};
    EXPECT_TRUE(nwdaf::qos_sustainability_request_error(es));
}

TEST(NwdafQosSustainability, TheCongestedCellIsReportedInTheCongestedPeriodOnly) {
    const auto infos = nwdaf::qos_sustainability(lab_records(), lab_cells(), query({"40 Mbps"}));
    // Cell 1 at 19:00: 85000 x 1.15 x 0.3 kbit/s (+/-10%) < 40000. Cell 2 (scale 0.6, about
    // 56000) and cell 1 at 18:45 (about 93500) stay above.
    ASSERT_EQ(infos.size(), 1U);
    const auto& info = infos.front();
    EXPECT_EQ(*sbi_core::parse_rfc3339(*info.startTs), at("2026-12-03T19:00:00Z"));
    EXPECT_EQ(*sbi_core::parse_rfc3339(*info.endTs), at("2026-12-03T19:15:00Z"));
    EXPECT_EQ(*info.ranUeThrouThd, "40 Mbps");
    ASSERT_EQ(info.areaInfo->ncgis->size(), 1U);
    EXPECT_EQ(info.areaInfo->ncgis->front().nrCellId, "000000010");
    EXPECT_FALSE(info.snssai.has_value());
    // The body is a valid TS 29.520 QosSustainabilityInfo (one of the thresholds present).
    const json j = info;
    EXPECT_TRUE(j.contains("ranUeThrouThd"));
    EXPECT_FALSE(j.contains("confidence")); // statistics, not predictions
}

TEST(NwdafQosSustainability, AHigherThresholdCatchesBothCellsAndEveryPeriod) {
    const auto infos = nwdaf::qos_sustainability(lab_records(), lab_cells(), query({"200 Mbps"}));
    ASSERT_EQ(infos.size(), 2U); // 18:45 and 19:00
    EXPECT_EQ(infos[0].areaInfo->ncgis->size(), 2U);
    EXPECT_EQ(infos[1].areaInfo->ncgis->size(), 2U);
}

TEST(NwdafQosSustainability, SliceAnd5qiUseTheirSubcounters) {
    auto by_slice = query({"20 Mbps"});
    by_slice.snssais = std::vector{sbi_gen::Snssai{.sst = 2, .sd = "000001"}};
    // Cell 1's sst 2 subcounter (factor 0.5): about 14700 at 19:00; cell 2 has no sst 2.
    const auto slice = nwdaf::qos_sustainability(lab_records(), lab_cells(), by_slice);
    ASSERT_EQ(slice.size(), 1U);
    EXPECT_EQ(slice[0].snssai->sst, 2);
    auto by_5qi = query({"20 Mbps"});
    by_5qi.five_qi = 7; // cell 1's 5QI 7 subcounter (factor 0.4): about 11700 at 19:00
    EXPECT_EQ(nwdaf::qos_sustainability(lab_records(), lab_cells(), by_5qi).size(), 1U);
    by_5qi.five_qi = 1; // no such subcounter
    EXPECT_TRUE(nwdaf::qos_sustainability(lab_records(), lab_cells(), by_5qi).empty());
}

TEST(NwdafQosSustainability, TheAreaOfInterestAndPeriodLimitTheCells) {
    auto q = query({"200 Mbps"});
    q.area = sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl{};
    q.area->ncgis = std::vector{lab_cells()[1].ncgi};
    auto infos = nwdaf::qos_sustainability(lab_records(), lab_cells(), q);
    ASSERT_EQ(infos.size(), 2U);
    EXPECT_EQ(infos[0].areaInfo->ncgis->front().nrCellId, "000000020");
    q.area->ncgis.reset();
    q.area->tais = std::vector{*lab_cells()[0].tai}; // both cells are in TA 000001
    EXPECT_EQ(nwdaf::qos_sustainability(lab_records(), lab_cells(), q)[0].areaInfo->ncgis->size(),
              2U);
    auto late = query({"200 Mbps"});
    late.from = at("2026-12-03T19:00:00Z");
    EXPECT_EQ(nwdaf::qos_sustainability(lab_records(), lab_cells(), late).size(), 1U);
    late.max_objects = 0;
    EXPECT_TRUE(nwdaf::qos_sustainability(lab_records(), lab_cells(), late).empty());
}

} // namespace
