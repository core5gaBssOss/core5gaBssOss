// ADR-0743: USER_DATA_CONGESTION (TS 23.288 6.8) from the collected OAM throughput, with the
// configured throughput-to-congestion-level mapping. Records are built by the SIMULATED OAM
// source's own generator (ADR-0740) and parsed by the NWDAF collector (ADR-0741).

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <fstream>

#include "oam_collect.hpp"
#include "pm_generator.hpp"
#include "qos_sustainability.hpp"
#include "sim_config.hpp"
#include "user_data_congestion.hpp"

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

// The lab's two cells, 15-minute periods 18:45-19:15. Cell 1 (about 93.5 Mbit/s at 18:45, the
// evening scenario cuts it to about 29 Mbit/s at 19:00); cell 2 (scale 0.6, about 56 Mbit/s).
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

nwdaf::UserDataCongestionConfig lab_config() {
    auto cfg = nwdaf::parse_user_data_congestion_config(read_json(NWDAF_CONFIG));
    EXPECT_TRUE(cfg.has_value() && cfg->has_value());
    return **cfg;
}

nwdaf::UserDataCongestionQuery query() {
    nwdaf::UserDataCongestionQuery q;
    q.from = at("2026-12-03T18:00:00Z");
    q.to = at("2026-12-03T20:00:00Z");
    return q;
}

std::vector<nwdaf::OamCell> lab_cells() {
    return nwdaf::parse_oam_cells(read_json(NWDAF_CONFIG));
}

std::int64_t level_of(const sbi_gen::UserDataCongestionInfo& i) {
    return *i.congestionInfo.nsi.congLevel;
}

std::string cell_of(const sbi_gen::UserDataCongestionInfo& i) {
    return i.networkArea.ncgis->front().nrCellId;
}

TEST(NwdafUserDataCongestion, ConfigIsValidatedAndTheHighestMatchingLevelWins) {
    const auto cfg = lab_config();
    EXPECT_EQ(nwdaf::congestion_level(90000, cfg), 0);
    EXPECT_EQ(nwdaf::congestion_level(60000, cfg), 1);
    EXPECT_EQ(nwdaf::congestion_level(30000, cfg), 2);
    EXPECT_EQ(nwdaf::congestion_level(10000, cfg), 3);
    EXPECT_FALSE(nwdaf::parse_user_data_congestion_config(json::object())->has_value());
    EXPECT_FALSE(nwdaf::parse_user_data_congestion_config(
                     json{{"user_data_congestion", {{"levels", json::array()}}}})
                     .has_value());
    EXPECT_FALSE(nwdaf::parse_user_data_congestion_config(
                     json{{"user_data_congestion",
                           {{"levels", json::array({{{"level", 1}, {"below", "70Mbps"}}})}}}})
                     .has_value());
}

TEST(NwdafUserDataCongestion, EveryCellAndPeriodGetsALevel) {
    const auto infos =
        nwdaf::user_data_congestion(lab_records(), lab_cells(), lab_config(), query());
    ASSERT_EQ(infos.size(), 4U); // 2 cells x 2 periods, ordered by time window
    std::map<std::pair<std::string, std::string>, std::int64_t> levels;
    for (const auto& i : infos) {
        EXPECT_EQ(i.congestionInfo.congType.value, "USER_PLANE");
        levels[{cell_of(i), i.congestionInfo.timeIntev.startTime}] = level_of(i);
    }
    const auto t1845 = sbi_core::format_rfc3339(at("2026-12-03T18:45:00Z"));
    const auto t1900 = sbi_core::format_rfc3339(at("2026-12-03T19:00:00Z"));
    EXPECT_EQ((levels[{"000000010", t1845}]), 0);
    EXPECT_EQ((levels[{"000000010", t1900}]), 2); // the evening congestion scenario
    EXPECT_EQ((levels[{"000000020", t1845}]), 1);
    EXPECT_EQ((levels[{"000000020", t1900}]), 1);
    EXPECT_LE(*sbi_core::parse_rfc3339(infos.front().congestionInfo.timeIntev.startTime),
              *sbi_core::parse_rfc3339(infos.back().congestionInfo.timeIntev.startTime));
    // A valid TS 29.520 UserDataCongestionInfo: the required members are present.
    const json j = infos.front();
    EXPECT_TRUE(j.contains("networkArea") && j["congestionInfo"].contains("timeIntev") &&
                j["congestionInfo"]["nsi"].contains("congLevel"));
    EXPECT_FALSE(j["congestionInfo"].contains("confidence")); // statistics
}

TEST(NwdafUserDataCongestion, ThresholdsOrderingAreaAndLimit) {
    auto q = query();
    q.thresholds = std::vector{sbi_gen::ThresholdLevel{.congLevel = 2}};
    auto infos = nwdaf::user_data_congestion(lab_records(), lab_cells(), lab_config(), q);
    ASSERT_EQ(infos.size(), 1U);
    EXPECT_EQ(cell_of(infos[0]), "000000010");

    q = query();
    q.order_criterion = sbi_gen::UserDataConOrderCrit::NETWORK_STATUS_INDICATION;
    q.order_direction = sbi_gen::MatchingDirection::DESCENDING;
    infos = nwdaf::user_data_congestion(lab_records(), lab_cells(), lab_config(), q);
    ASSERT_EQ(infos.size(), 4U);
    EXPECT_EQ(level_of(infos.front()), 2);
    EXPECT_EQ(level_of(infos.back()), 0);
    q.max_objects = 1;
    EXPECT_EQ(nwdaf::user_data_congestion(lab_records(), lab_cells(), lab_config(), q).size(), 1U);

    q = query();
    q.area = sbi_gen::NetworkAreaInfo_Npcf_BDTPolicyControl{};
    q.area->ncgis = std::vector{lab_cells()[1].ncgi};
    infos = nwdaf::user_data_congestion(lab_records(), lab_cells(), lab_config(), q);
    ASSERT_EQ(infos.size(), 2U);
    EXPECT_EQ(cell_of(infos[0]), "000000020");
}

TEST(NwdafUserDataCongestion, PerSliceUsesTheSnssaiSubcounter) {
    auto q = query();
    q.snssais = std::vector{sbi_gen::Snssai{.sst = 2, .sd = "000001"}};
    const auto infos = nwdaf::user_data_congestion(lab_records(), lab_cells(), lab_config(), q);
    ASSERT_EQ(infos.size(), 2U); // only cell 1 carries sst 2
    for (const auto& i : infos) {
        EXPECT_EQ(i.snssai->sst, 2);
        EXPECT_EQ(cell_of(i), "000000010");
    }
}

TEST(NwdafUserDataCongestion, AThresholdWithoutCongLevelIsRefused) {
    sbi_gen::EventSubscription_Nnwdaf_EventsSubscription es;
    es.event.value = sbi_gen::NwdafEvent::USER_DATA_CONGESTION;
    EXPECT_FALSE(nwdaf::user_data_congestion_request_error(es));
    es.congThresholds = std::vector{sbi_gen::ThresholdLevel{.nfLoadLevel = 50}};
    EXPECT_TRUE(nwdaf::user_data_congestion_request_error(es));
}

} // namespace
