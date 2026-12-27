// ADR-0941: DISPERSION (TS 23.288 V19.8.0 6.10), where and on which slice phones use their data.
// No processes, no network.

#include "sbi_core/datetime.hpp"

#include "dispersion.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}

json cell(const std::string& id) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"nrCellId", id}};
}

const std::string kHome = "00000000a";
const std::string kWork = "00000000b";

json entered(const std::string& supi, const std::string& second, const std::string& id) {
    const json where{{"tai", tai(id == kHome ? "00000A" : "00000B")}, {"ncgi", cell(id)}};
    return {{"reportList",
             json::array({{{"type", "LOCATION_REPORT"},
                           {"supi", supi},
                           {"timeStamp", "2026-12-27T10:00:" + second + "Z"},
                           {"location", {{"nrLocation", where}}}}})}};
}

json used(const std::string& supi, const std::string& second, int octets, int sst = 1) {
    return {
        {"eventType", "USER_DATA_USAGE_MEASURES"},
        {"ueIpv4Addr", "10.45.0." + std::to_string(sst)},
        {"timeStamp", "2026-12-27T10:00:" + second + "Z"},
        {"startTime", "2026-12-27T09:00:00Z"},
        {"supi", supi},
        {"dnn", "internet"},
        {"snssai", {{"sst", sst}}},
        {"userDataUsageMeasurements",
         json::array({{{"volumeMeasurement",
                        {{"ulVolume", "0 B"}, {"dlVolume", std::to_string(octets) + " B"}}}}})}};
}

// a: 1000 octets at home, then 1000 of which a quarter at home, on slice 1; 2000 at work on
// slice 2. b: 1000 octets on slice 1, nobody knows where.
const std::vector<json> kUsage{used("a", "10", 7),
                               used("a", "20", 1007),
                               used("a", "40", 2007),
                               used("a", "30", 0, 2),
                               used("a", "50", 2000, 2),
                               used("b", "10", 0),
                               used("b", "20", 1000)};
const std::vector<json> kPlaces{entered("a", "05", kHome), entered("a", "25", kWork)};

json told(const json& asked,
          const std::vector<std::string>& supis = {"a"},
          std::optional<std::int64_t> most = {}) {
    const auto infos = nwdaf::dispersion(kUsage,
                                         kPlaces,
                                         asked,
                                         supis,
                                         {*sbi_core::parse_rfc3339("2026-12-27T10:00:00Z"),
                                          *sbi_core::parse_rfc3339("2026-12-27T10:00:59Z"),
                                          most},
                                         {});
    return infos.empty() ? json() : json(infos.front());
}

json refused(const json& asked, const json& target = {{"supis", json::array({"a"})}}) {
    const auto bad =
        nwdaf::dispersion_request_error(asked, target.get<sbi_gen::TargetUeInformation>(), {});
    return bad ? json(bad->first) : json();
}

json requirement(json more) {
    more["disperType"] = "DVDA";
    return {{"disperReqs", json::array({std::move(more)})}};
}

json criterion(const char* name, int threshold, const char* match) {
    return {{"disperClass", name}, {"classThreshold", threshold}, {"thresMatch", match}};
}

} // namespace

TEST(NwdafDispersion, TheDataIsDividedAmongTheCells) {
    const auto info = told(json::object());
    EXPECT_EQ(info.at("tsDuration"), 40);
    EXPECT_EQ(info.at("disperType"), "DVDA");
    const auto& cells = info.at("disperCollects");
    ASSERT_EQ(cells.size(), 2U);
    EXPECT_EQ(cells.at(0),
              json({{"ueLoc", {{"nrLocation", {{"tai", tai("00000A")}, {"ncgi", cell(kHome)}}}}},
                    {"disperAmount", 1250},
                    {"disperClass", "TRAVELLER"},
                    {"usageRank", 2}}));
    EXPECT_EQ(cells.at(1).at("disperAmount"), 2750);
    EXPECT_EQ(cells.at(1).at("disperClass"), "CAMPER") << "69 %";
    EXPECT_EQ(cells.at(1).at("usageRank"), 1);
}

TEST(NwdafDispersion, SlicesAndAreasAreFiltered) {
    const auto slice = told({{"snssais", json::array({{{"sst", 2}}})}}).at("disperCollects");
    ASSERT_EQ(slice.size(), 1U);
    EXPECT_EQ(slice.at(0).at("snssai"), json({{"sst", 2}}));
    EXPECT_EQ(slice.at(0).at("disperAmount"), 2000);
    for (const auto& area : {json{{"tais", json::array({tai("00000a")})}},
                             json{{"ncgis", json::array({cell("00000000A")})}}}) {
        const auto home = told({{"networkArea", area}}).at("disperCollects");
        ASSERT_EQ(home.size(), 1U) << area;
        EXPECT_EQ(home.at(0).at("disperAmount"), 1250);
    }
    EXPECT_TRUE(told({{"snssaia", json::array({{{"sst", 3}}})}}).is_null());
}

TEST(NwdafDispersion, SeveralUesAreAddedUp) {
    const auto slices = told({{"snssais", json::array({{{"sst", 1}}, {{"sst", 2}}})}}, {"a", "b"})
                            .at("disperCollects");
    ASSERT_EQ(slices.size(), 2U);
    EXPECT_EQ(slices.at(0),
              json({{"snssai", {{"sst", 1}}},
                    {"supis", {"a", "b"}},
                    {"disperAmount", 3000},
                    {"usageRank", 1},
                    {"ueRatio", 100}}));
    EXPECT_EQ(slices.at(1).at("ueRatio"), 50);
    // b's data is at no cell, but in the whole: 2750 of 5000 octets.
    EXPECT_EQ(told(json::object(), {"a", "b"}).at("disperCollects").at(1).at("usageRank"), 1);
    EXPECT_TRUE(told(json::object(), {"b"}).is_null());
}

TEST(NwdafDispersion, OrderSubsetsNumberAndClassesAreAsAsked) {
    const auto amounts = [](const json& info) {
        json out = json::array();
        for (const auto& one : info.at("disperCollects")) {
            out.push_back(one.at("disperAmount"));
        }
        return out;
    };
    EXPECT_EQ(
        amounts(told(requirement({{"dispOrderCriter", "DISPERSION"}, {"order", "DESCENDING"}}))),
        json::array({2750, 1250}));
    EXPECT_EQ(amounts(told(
                  requirement({{"dispOrderCriter", "RANKING"}, {"order", "ASCENDING"}}), {"a"}, 1)),
              json::array({2750}));
    EXPECT_EQ(amounts(told(requirement(
                  {{"classCriters", json::array({criterion("FIXED", 60, "ASCENDING")})}}))),
              json::array({2750}));
    const auto only = told({{"listOfAnaSubsets", json::array({"RANKING"})}}).at("disperCollects");
    EXPECT_FALSE(only.at(0).contains("disperAmount"));
    EXPECT_FALSE(only.at(0).contains("disperClass"));
    EXPECT_TRUE(only.at(0).contains("usageRank"));
}

TEST(NwdafDispersion, WhatIsNotKnownIsRefused) {
    EXPECT_TRUE(refused(json::object()).is_null());
    EXPECT_EQ(refused(json::object(), {{"anyUe", true}}), "tgtUe");
    EXPECT_EQ(refused({{"appIds", json::array({"x"})}}), "appIds");
    EXPECT_EQ(refused({{"locGranularity", "TA_LEVEL"}}), "locGranularity");
    EXPECT_EQ(refused({{"networkArea", {{"gRanNodeIds", json::array()}}}}), "networkArea");
    EXPECT_EQ(refused({{"listOfAnaSubsets", json::array({"PERCENTILE_RANKING"})}}),
              "listOfAnaSubsets");
    const json two{{"supis", json::array({"a", "b"})}};
    EXPECT_EQ(refused({{"listOfAnaSubsets", json::array({"DISPER_CLASS"})}}, two),
              "listOfAnaSubsets");
    EXPECT_EQ(refused({{"disperReqs", json::array({{{"disperType", "TDA"}}})}}), "disperReqs");
    const auto classes = [](const json& one) {
        return requirement({{"classCriters", json::array({one})}});
    };
    EXPECT_TRUE(refused(classes(criterion("TRAVELLER", 20, "DESCENDING"))).is_null());
    EXPECT_EQ(refused(classes(criterion("TRAVELLER", 20, "ASCENDING"))), "disperReqs");
    EXPECT_EQ(refused(classes(criterion("TOP_HEAVY", 90, "ASCENDING"))), "disperReqs");
    EXPECT_EQ(refused(classes(criterion("FIXED", 30, "ASCENDING"))), "disperReqs")
        << "below the camper's";
    EXPECT_EQ(refused(classes(criterion("FIXED", 96, "ASCENDING")), two), "disperReqs");
}

TEST(NwdafDispersion, TheThresholdsAreChecked) {
    std::string error;
    EXPECT_EQ(nwdaf::parse_dispersion_config(json::object(), error)->fixed_above, 95);
    const auto ok = [&](const json& given) {
        return nwdaf::parse_dispersion_config({{"dispersion", given}}, error).has_value();
    };
    EXPECT_TRUE(ok({{"fixed_above_percent", 80}}));
    EXPECT_FALSE(ok({{"fixed_above_percent", 40}}));
    EXPECT_FALSE(ok({{"high_above_percent", 101}}));
    EXPECT_FALSE(ok({{"low_below_percent", 60}}));
    EXPECT_FALSE(ok({{"low_below_percent", "x"}}));
}
