// ADR-0944: MOVEMENT_BEHAVIOUR (TS 23.288 V19.8.0 6.21), how many UEs were in an area and which
// share of them moved. No processes, no network.

#include "sbi_core/datetime.hpp"

#include "movement_behaviour.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;

const auto kStart = *sbi_core::parse_rfc3339("2026-12-27T10:00:00Z");
const json kPlmn{{"mcc", "999"}, {"mnc", "70"}};

json ncgi(const char* cell) {
    return {{"plmnId", kPlmn}, {"nrCellId", cell}};
}

json tai(const char* tac) {
    return {{"plmnId", kPlmn}, {"tac", tac}};
}

json entered(const char* supi, std::chrono::seconds after, const char* tac, const char* cell) {
    json report{{"type", "LOCATION_REPORT"},
                {"supi", supi},
                {"timeStamp", sbi_core::format_rfc3339(kStart + after)}};
    report["location"]["nrLocation"] = {{"tai", tai(tac)}, {"ncgi", ncgi(cell)}};
    return {{"reportList", json::array({report})}};
}

const std::vector<json> kReports{
    entered("imsi-1", -60s, "000001", "00000000a"), // stays
    entered("imsi-2", -60s, "000001", "00000000a"), // to another cell of the area
    entered("imsi-2", 60s, "000001", "00000000b"),
    entered("imsi-3", -60s, "000001", "00000000a"), // leaves before the period
    entered("imsi-3", -30s, "000002", "00000000c"),
    entered("imsi-4", 90s, "000002", "00000000c"),  // never there
    entered("imsi-5", 10s, "000001", "00000000a"),  // first seen: not a move
    entered("imsi-6", -90s, "000001", "00000000b"), // moved before the period
    entered("imsi-6", -60s, "000001", "00000000a"),
};

sbi_gen::TargetUeInformation any_ue() {
    sbi_gen::TargetUeInformation target;
    target.anyUe = true;
    return target;
}

json told(const json& asked, const sbi_gen::TargetUeInformation& target = any_ue()) {
    const auto infos = nwdaf::movement_behaviour(kReports, asked, target, kStart, kStart + 120s);
    return infos.size() == 1 ? json(infos[0]) : json();
}

const json kArea{{"networkArea", {{"tais", json::array({tai("000001")})}}}};

} // namespace

TEST(NwdafMovementBehaviour, UesOfTheAreaAndTheShareThatMoved) {
    const auto info = told(kArea);
    EXPECT_FALSE(info.contains("supis")) << "nobody asked for them by name";
    const auto& slot = info.at("movBehavs").at(0);
    EXPECT_EQ(slot.at("numOfUe"), 4) << "1, 2, 5 and 6";
    EXPECT_EQ(slot.at("ratio"), 25) << "2";
    EXPECT_EQ(slot.at("tsDuration"), 120);

    // The cell in capitals is the same cell.
    const auto cell =
        told({{"networkArea", {{"ncgis", json::array({ncgi("00000000B")})}}}}).at("movBehavs")[0];
    EXPECT_EQ(cell.at("numOfUe"), 1);
    EXPECT_EQ(cell.at("ratio"), 100);
}

TEST(NwdafMovementBehaviour, NamedUesSubsetsAndAnEmptyArea) {
    sbi_gen::TargetUeInformation two;
    two.supis = {"imsi-2", "imsi-4"};
    auto asked = kArea;
    asked["listOfAnaSubsets"] = json::array({"NUM_OF_UE"});
    const auto info = told(asked, two);
    EXPECT_EQ(info.at("supis"), json::array({"imsi-2"}));
    EXPECT_EQ(info.at("movBehavs")[0].at("numOfUe"), 1);
    EXPECT_FALSE(info.at("movBehavs")[0].contains("ratio"));

    const auto none = told({{"networkArea", {{"tais", json::array({tai("000009")})}}}});
    EXPECT_EQ(none.at("movBehavs")[0].at("numOfUe"), 0);
    EXPECT_FALSE(none.at("movBehavs")[0].contains("ratio")) << "a share of nobody";
    EXPECT_TRUE(nwdaf::movement_behaviour({}, kArea, any_ue(), kStart, kStart + 120s).empty())
        << "no location known at all";
}

TEST(NwdafMovementBehaviour, WhatIsNotMeasuredIsRefused) {
    const auto refused = [](const json& asked, const sbi_gen::TargetUeInformation& target) {
        const auto bad = nwdaf::movement_request_error(asked, target);
        return bad ? bad->first : std::string{};
    };
    EXPECT_EQ(refused(kArea, any_ue()), "");
    EXPECT_EQ(refused(kArea, {}), "tgtUe");
    auto both = any_ue();
    both.supis = {"imsi-1"};
    EXPECT_EQ(refused(kArea, both), "tgtUe");
    EXPECT_EQ(refused(json::object(), any_ue()), "networkArea");
    const auto with = [&](const char* name, const json& value) {
        auto asked = kArea;
        asked[name] = value;
        return refused(asked, any_ue());
    };
    EXPECT_EQ(with("listOfAnaSubsets", json::array({"AVR_SPEED"})), "listOfAnaSubsets");
    EXPECT_EQ(with("listOfAnaSubsets", json::array({"MOV_UE_DIRECTION"})), "listOfAnaSubsets");
    EXPECT_EQ(with("fineGranAreas", json::array()), "fineGranAreas");
    EXPECT_EQ(with("locOrientation", "HORIZONTAL"), "locOrientation");
}
