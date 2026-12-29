// ADR-0943: NSI_LOAD_LEVEL (TS 23.288 V19.8.0 6.3), the load of slices and their instance. No
// processes, no network.

#include "nsi_load.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json report(int sst, const char* group, const char* field, int count) {
    return {{"report",
             {{"eventFilter", {{"sst", sst}}}, {"sliceStautsInfo", {{group, {{field, count}}}}}}}};
}

json ues(int sst, int count) {
    return report(sst, "reachedNumUes", "numericValNumUes", count);
}

const std::map<std::string, nwdaf::SliceQuota> kQuotas{{"1", {100, 0, "nsi-a"}},
                                                       {"2", {10, 100, ""}}};
const std::vector<json> kReports{
    ues(1, 10),
    ues(1, 30),
    ues(2, 5),
    report(2, "reachedNumPduSess", "numericValNumPduSess", 80),
    ues(3, 1),
};

std::vector<sbi_gen::NsiLoadLevelInfo> told(const json& asked) {
    return nwdaf::nsi_load_level(kReports, kQuotas, asked);
}

json slice(int sst, const char* nsi_id = nullptr) {
    json one{{"snssai", {{"sst", sst}}}};
    if (nsi_id != nullptr) {
        one["nsiIds"] = json::array({nsi_id});
    }
    return one;
}

json refused(const json& asked) {
    const auto bad = nwdaf::nsi_load_request_error(asked);
    return bad ? json(bad->first) : json();
}

} // namespace

TEST(NwdafNsiLoad, LevelAndCountsOfTheSliceAndItsInstance) {
    const auto infos = told({{"nsiIdInfos", json::array({slice(1, "nsi-a")})}});
    ASSERT_EQ(infos.size(), 1U);
    EXPECT_EQ(json(infos[0]),
              json({{"loadLevelInformation", 20},
                    {"snssai", {{"sst", 1}}},
                    {"nsiId", "nsi-a"},
                    {"numOfUes", {{"number", 20.0}, {"variance", 100.0}}}}));
    EXPECT_TRUE(told({{"nsiIdInfos", json::array({slice(1, "other")})}}).empty());

    const auto any =
        told({{"anySlice", true}, {"listOfAnaSubsets", json::array({"NUM_OF_PDU_SESS_ESTBL"})}});
    ASSERT_EQ(any.size(), 2U) << "slice 3 has no maximum";
    EXPECT_FALSE(any[0].numOfUes.has_value());
    EXPECT_FALSE(any[1].nsiId.has_value()) << "not named by the operator";
    EXPECT_EQ(any[1].loadLevelInformation, 65) << "50, then 80 percent";
    ASSERT_TRUE(any[1].numOfPduSess.has_value());
    EXPECT_DOUBLE_EQ(any[1].numOfPduSess->number, 80.0);
}

TEST(NwdafNsiLoad, AThresholdSelectsOrIsTold) {
    json sub{{"nsiIdInfos", json::array({slice(1), slice(2)})},
             {"nsiLevelThrds", json::array({21, 65})}};
    auto infos = told(sub);
    nwdaf::apply_nsi_thresholds(infos, sub);
    ASSERT_EQ(infos.size(), 1U);
    EXPECT_EQ(infos[0].snssai.sst, 2);

    sub["listOfAnaSubsets"] = json::array({"EXCEED_LOAD_LEVEL_THR_IND"});
    infos = told(sub);
    nwdaf::apply_nsi_thresholds(infos, sub);
    ASSERT_EQ(infos.size(), 2U);
    EXPECT_EQ(infos[0].exceedLoadLevelThrInd, std::optional(false));
    EXPECT_EQ(infos[1].exceedLoadLevelThrInd, std::optional(true));
}

TEST(NwdafNsiLoad, WhatIsNotKnownIsRefused) {
    const json good{{"nsiIdInfos", json::array({slice(1)})}};
    EXPECT_TRUE(refused(good).is_null());
    EXPECT_EQ(refused(json::object()), "nsiIdInfos");
    const auto with = [&](const char* name, const json& value) {
        auto asked = good;
        asked[name] = value;
        return refused(asked);
    };
    EXPECT_EQ(with("anySlice", true), "nsiIdInfos") << "one or the other";
    EXPECT_EQ(with("networkArea", json::object()), "networkArea");
    EXPECT_EQ(with("nfTypes", json::array({"AMF"})), "nfTypes");
    EXPECT_EQ(with("listOfAnaSubsets", json::array({"RES_USAGE"})), "listOfAnaSubsets");
    EXPECT_EQ(with("listOfAnaSubsets", json::array({"EXCEED_LOAD_LEVEL_THR_IND"})),
              "listOfAnaSubsets")
        << "without a threshold";
    EXPECT_EQ(with("nsiLevelThrds", json::array({1, 2})), "nsiLevelThrds");
    EXPECT_TRUE(with("nsiLevelThrds", json::array({1})).is_null());
    EXPECT_EQ(with("matchingDir", "DESCENDING"), "matchingDir");
}
