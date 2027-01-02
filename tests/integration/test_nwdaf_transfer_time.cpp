// ADR-1086: E2E_DATA_VOL_TRANS_TIME (TS 23.288 V19.8.0 6.18), how long a given volume takes to or
// from a phone. No processes, no network.

#include "sbi_core/datetime.hpp"

#include "transfer_time.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;

const auto kStart = *sbi_core::parse_rfc3339("2027-01-02T10:00:00Z");
const json kPlmn{{"mcc", "999"}, {"mnc", "70"}};

json ncgi(const char* cell) {
    return {{"plmnId", kPlmn}, {"nrCellId", cell}};
}
json tai() {
    return {{"plmnId", kPlmn}, {"tac", "000001"}};
}
json entered(const char* supi, std::chrono::seconds after, const char* cell) {
    json report{{"type", "LOCATION_REPORT"},
                {"supi", supi},
                {"timeStamp", sbi_core::format_rfc3339(kStart + after)}};
    report["location"]["nrLocation"] = {{"tai", tai()}, {"ncgi", ncgi(cell)}};
    return {{"reportList", json::array({report})}};
}
json measured(const char* dn, const char* name, int period, double kbps) {
    return {{"measObjDn", dn},
            {"name", name},
            {"beginTime", sbi_core::format_rfc3339(kStart + period * 900s)},
            {"endTime", sbi_core::format_rfc3339(kStart + (period + 1) * 900s)},
            {"value", kbps},
            {"perFiveQi", json::array({{{"fiveQi", 9}, {"value", kbps / 2}}})}};
}

const std::vector<nwdaf::OamCell> kCells = nwdaf::parse_oam_cells(
    {{"oam_cells",
      json::array({{{"dn", "a"}, {"ncgi", ncgi("00000000a")}, {"tai", tai()}},
                   {{"dn", "b"}, {"ncgi", ncgi("00000000b")}, {"tai", tai()}}})}});
const std::vector<json> kRecords{
    measured("a", "DRB.UEThpDl", 0, 80'000), // 80 Mbit/s
    measured("a", "DRB.UEThpUl", 0, 8'000),
    measured("a", "DRB.UEThpDl", 1, 40'000),
    measured("a", "DRB.UEThpUl", 1, 8'000),
    measured("b", "DRB.UEThpDl", 0, 10'000),
    measured("b", "DRB.UEThpDl", 1, 10'000),
    measured("b", "DRB.UEThpUl", 1, 0), // nothing measured
    {{"name", "DRB.UEThpDl"}, {"measObjDn", "b"}},
};
const std::vector<json> kPlaces{
    entered("imsi-1", -60s, "00000000a"),
    entered("imsi-2", -60s, "00000000a"), // goes to b: in the first period longer in a
    entered("imsi-2", 800s, "00000000b"),
    entered("imsi-3", -60s, "00000000c"), // a cell without measurements
};

json request(json wish = json::object(), json more = json::object()) {
    wish["dataVolume"]["downlinkVolume"] = 10'000'000; // 80 Mbit
    json out{{"networkArea", {{"tais", json::array({tai()})}}},
             {"qosRequ", json::object()},
             {"dataVlTrnsTmRqs", json::array({wish})}};
    out.update(more);
    return out;
}
sbi_gen::TargetUeInformation any_ue() {
    sbi_gen::TargetUeInformation target;
    target.anyUe = true;
    return target;
}
json told(const json& asked, const sbi_gen::TargetUeInformation& target = any_ue()) {
    EXPECT_FALSE(nwdaf::transfer_time_request_error(asked, target).has_value());
    const auto infos =
        nwdaf::transfer_time(kPlaces, kRecords, kCells, asked, target, kStart, kStart + 1800s);
    return infos.size() == 1 ? json(infos[0]) : json();
}
std::string refused(const json& asked) {
    const auto why = nwdaf::transfer_time_request_error(asked, any_ue());
    return why ? why->first : "";
}

TEST(NwdafTransferTime, TheVolumeThroughTheCellOfThePhoneInEachPeriod) {
    const auto info = told(request());
    const auto& slots = info.at("e2eDataVolTransTimes");
    ASSERT_EQ(slots.size(), 2U);
    EXPECT_EQ(slots[0].at("tsStart"), sbi_core::format_rfc3339(kStart));
    EXPECT_EQ(slots[0].at("tsDuration"), 900);
    const auto time = [&](int slot, int phone) {
        return slots[slot].at("e2eDataVolTransTimePerUe").at(phone).at("dataVolTransTime");
    };
    EXPECT_EQ(time(0, 0).at("avgTransTimeDl"), 1000); // 80 Mbit at 80 Mbit/s
    EXPECT_EQ(time(0, 0).at("downlinkVolume"), 10'000'000);
    EXPECT_FALSE(time(0, 0).contains("avgTransTimeUl")) << "not asked for";
    EXPECT_EQ(time(0, 1).at("avgTransTimeDl"), 1000) << "longer in a than in b";
    EXPECT_EQ(time(1, 0).at("avgTransTimeDl"), 2000);
    EXPECT_EQ(time(1, 1).at("avgTransTimeDl"), 8000);
    const auto& phone = slots[1].at("e2eDataVolTransTimePerUe").at(1);
    EXPECT_EQ(phone.at("supi"), "imsi-2");
    EXPECT_EQ(phone.at("ueLoc").at("nrLocation").at("ncgi"), ncgi("00000000b"));
    EXPECT_EQ(slots[0].at("e2eDataVolTransTimePerUe").size(), 2U) << "imsi-3 is not known";
}

TEST(NwdafTransferTime, BothDirectionsAndTheClassOfService) {
    const auto info =
        told(request({{"dataVolume", {{"uplinkVolume", 1'000'000}}}}, {{"qosRequ", {{"5qi", 9}}}}));
    const auto time =
        info.at("e2eDataVolTransTimes")[0].at("e2eDataVolTransTimePerUe")[0].at("dataVolTransTime");
    EXPECT_EQ(time.at("avgTransTimeUl"), 2000); // 8 Mbit at 4 Mbit/s
    EXPECT_EQ(time.at("avgTransTimeDl"), 2000);
}

TEST(NwdafTransferTime, RepeatedTransmissionsHaveOneMeanAndItsVariance) {
    sbi_gen::TargetUeInformation target;
    target.supis = std::vector<sbi_gen::Supi>{"imsi-1"};
    for (const json& wish : {json{{"repeatDataTrans", 4}}, json{{"tsIntervalDataTrans", 450}}}) {
        const auto info = told(request(wish), target);
        const auto& slots = info.at("e2eDataVolTransTimes");
        ASSERT_EQ(slots.size(), 1U);
        EXPECT_EQ(slots[0].at("tsDuration"), 1800);
        const auto time = slots[0].at("e2eDataVolTransTimePerUe")[0].at("dataVolTransTime");
        EXPECT_EQ(time.at("avgTransTimeDl"), 1500);
        EXPECT_DOUBLE_EQ(time.at("varTransTimeDl").get<double>(), 250'000);
    }
}

TEST(NwdafTransferTime, ClassesPlacesOrderAndNumber) {
    const auto info = told(
        request({{"highTransTmThr", 5000}, {"lowTransTmThr", 2000}, {"order", "DESCENDING"}},
                {{"listOfAnaSubsets", {"E2E_DATA_VOL_TRANS_TIME_FOR_UE_LIST", "UE_GEOG_DIST"}}}));
    const auto& classes = info.at("e2eDataVolTransTimeUeLists").at(0);
    EXPECT_EQ(classes.at("highLevel"), json::array({"imsi-2"}));
    EXPECT_EQ(classes.at("lowLevel"), json::array({"imsi-1"}));
    EXPECT_EQ(classes.at("highRatio"), 50);
    EXPECT_FALSE(classes.contains("mediumLevel"));
    ASSERT_EQ(info.at("geoDistrInfos").size(), 2U);
    EXPECT_EQ(info.at("geoDistrInfos")[1].at("supis"), json::array({"imsi-2"}));
    const auto& second = info.at("e2eDataVolTransTimes")[1].at("e2eDataVolTransTimePerUe");
    EXPECT_EQ(second[0].at("supi"), "imsi-2") << "the longest first";
    const auto one = told(request({{"order", "DESCENDING"}, {"maxNumberUes", 1}}));
    EXPECT_EQ(one.at("e2eDataVolTransTimes")[1].at("e2eDataVolTransTimePerUe").size(), 1U);
}

TEST(NwdafTransferTime, WhatCannotBeServedIsSaid) {
    EXPECT_EQ(refused(request()), "");
    auto without = request();
    without.erase("networkArea");
    EXPECT_EQ(refused(without), "networkArea");
    without = request();
    without.erase("qosRequ");
    EXPECT_EQ(refused(without), "qosRequ");
    without = request();
    without["dataVlTrnsTmRqs"][0].erase("dataVolume");
    EXPECT_EQ(refused(without), "dataVlTrnsTmRqs");
    EXPECT_EQ(refused(request({{"repeatDataTrans", 1}, {"tsIntervalDataTrans", 1}})),
              "dataVlTrnsTmRqs");
    EXPECT_EQ(refused(request({{"highTransTmThr", 1}, {"lowTransTmThr", 2}})), "dataVlTrnsTmRqs");
    EXPECT_EQ(refused(request({}, {{"listOfAnaSubsets", {"E2E_DATA_VOL_TRANS_TIME_FOR_UE_LIST"}}})),
              "dataVlTrnsTmRqs");
    EXPECT_EQ(refused(request({}, {{"appIds", {"video"}}})), "appIds");
    EXPECT_EQ(refused(request({}, {{"listOfAnaSubsets", {"NUM_OF_UE"}}})), "listOfAnaSubsets");
    EXPECT_TRUE(
        nwdaf::transfer_time({}, kRecords, kCells, request(), any_ue(), kStart, kStart + 1800s)
            .empty());
}

} // namespace
