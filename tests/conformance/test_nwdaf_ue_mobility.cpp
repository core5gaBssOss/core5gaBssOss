// ADR-0652: the NWDAF's UE_MOBILITY statistics (nfs/nwdaf/src/analytics.cpp nwdaf::ue_mobility),
// TS 23.288 V19.7.0 6.7.2. The input is TS 29.518 AmfEventNotification bodies, as the AMF sends
// them (ADR-0651) and the DCCF/MFAF deliver them. The output is TS 29.520 UeMobility, checked
// against the YAML's required members (duration, locInfos, and ts or recurringTime).

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <chrono>

#include "analytics.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using std::chrono::seconds;

constexpr const char* kSupi = "imsi-999700000000001";
const auto kT0 = std::chrono::system_clock::time_point{} + std::chrono::hours(24 * 20000);

json nr_location(const char* tac, const char* cell) {
    const json plmn = {{"mcc", "999"}, {"mnc", "70"}};
    return {{"tai", {{"plmnId", plmn}, {"tac", tac}}},
            {"ncgi", {{"plmnId", plmn}, {"nrCellId", cell}}}};
}

json location_report(const char* supi, std::chrono::system_clock::time_point at, json nr) {
    return {{"type", "LOCATION_REPORT"},
            {"state", {{"active", true}}},
            {"timeStamp", sbi_core::format_rfc3339(at)},
            {"supi", supi},
            {"location", {{"nrLocation", std::move(nr)}}}};
}

json notification(json report) {
    return {{"notifyCorrelationId", "amf"}, {"reportList", json::array({std::move(report)})}};
}

TEST(NwdafUeMobility, OneSlotPerStayInTimeOrderWithTheYamlRequiredMembers) {
    const std::vector<json> in = {
        notification(
            location_report(kSupi, kT0 + seconds(100), nr_location("000002", "000000020"))),
        notification(location_report(kSupi, kT0, nr_location("000001", "000000010"))),
    };
    const auto slots = nwdaf::ue_mobility(in, kSupi, kT0, kT0 + seconds(400), std::nullopt);
    ASSERT_EQ(slots.size(), 2U);
    const json first = slots[0];
    EXPECT_EQ(first.at("ts"), sbi_core::format_rfc3339(kT0));
    EXPECT_EQ(first.at("duration"), 100);
    ASSERT_EQ(first.at("locInfos").size(), 1U);
    EXPECT_EQ(first.at("locInfos").at(0).at("loc").at("nrLocation").at("ncgi").at("nrCellId"),
              "000000010");
    EXPECT_FALSE(first.at("locInfos").at(0).contains("ratio"))
        << "ratio is the percentage of UEs in a group; one UE has none";
    const json second = slots[1];
    EXPECT_EQ(second.at("ts"), sbi_core::format_rfc3339(kT0 + seconds(100)));
    EXPECT_EQ(second.at("duration"), 300) << "the last known location lasts until the period end";
    EXPECT_EQ(second.at("locInfos").at(0).at("loc").at("nrLocation").at("tai").at("tac"), "000002");
}

TEST(NwdafUeMobility, RepeatedReportsOfTheSameCellAreOneStay) {
    const auto cell = nr_location("000001", "000000010");
    const std::vector<json> in = {
        notification(location_report(kSupi, kT0, cell)),
        notification(location_report(kSupi, kT0 + seconds(50), cell)),
    };
    const auto slots = nwdaf::ue_mobility(in, kSupi, kT0, kT0 + seconds(200), std::nullopt);
    ASSERT_EQ(slots.size(), 1U);
    EXPECT_EQ(json(slots[0]).at("duration"), 200);
}

TEST(NwdafUeMobility, AStayThatBeganBeforeThePeriodIsClippedToItsStart) {
    const std::vector<json> in = {
        notification(location_report(kSupi, kT0, nr_location("000001", "000000010"))),
        notification(location_report(kSupi, kT0 + seconds(30), nr_location("000002", "000000020"))),
        notification(location_report(kSupi, kT0 + seconds(90), nr_location("000003", "000000030"))),
    };
    // From t0+60: the first stay ended before it, the second is clipped to start at t0+60, and the
    // third entered at the period end, so it has no time in the period.
    const auto slots =
        nwdaf::ue_mobility(in, kSupi, kT0 + seconds(60), kT0 + seconds(90), std::nullopt);
    ASSERT_EQ(slots.size(), 1U);
    const json j = slots[0];
    EXPECT_EQ(j.at("ts"), sbi_core::format_rfc3339(kT0 + seconds(60)));
    EXPECT_EQ(j.at("duration"), 30);
    EXPECT_EQ(j.at("locInfos").at(0).at("loc").at("nrLocation").at("tai").at("tac"), "000002");
}

TEST(NwdafUeMobility, OtherUesOtherReportTypesAndUnusableReportsAreIgnored) {
    json rm = location_report(kSupi, kT0, nr_location("000001", "000000010"));
    rm["type"] = "REGISTRATION_STATE_REPORT";
    json no_time = location_report(kSupi, kT0, nr_location("000001", "000000010"));
    no_time.erase("timeStamp");
    json eutra = location_report(kSupi, kT0, nr_location("000001", "000000010"));
    eutra["location"] = {{"eutraLocation", json::object()}};
    const std::vector<json> in = {
        notification(
            location_report("imsi-999700000000099", kT0, nr_location("000001", "000000010"))),
        notification(rm),
        notification(no_time),
        notification(eutra),
        json{{"reportList", "not an array"}},
    };
    EXPECT_TRUE(nwdaf::ue_mobility(in, kSupi, kT0, kT0 + seconds(60), std::nullopt).empty());
}

TEST(NwdafUeMobility, MaxObjectNbrKeepsTheLatestSlots) {
    std::vector<json> in;
    const char* cells[] = {"000000010", "000000020", "000000030"};
    for (int i = 0; i < 3; ++i) {
        in.push_back(notification(
            location_report(kSupi, kT0 + seconds(10 * i), nr_location("000001", cells[i]))));
    }
    const auto slots = nwdaf::ue_mobility(in, kSupi, kT0, kT0 + seconds(100), 2);
    ASSERT_EQ(slots.size(), 2U);
    EXPECT_EQ(
        json(slots[0]).at("locInfos").at(0).at("loc").at("nrLocation").at("ncgi").at("nrCellId"),
        "000000020");
    EXPECT_EQ(
        json(slots[1]).at("locInfos").at(0).at("loc").at("nrLocation").at("ncgi").at("nrCellId"),
        "000000030");
}

TEST(NwdafUeMobility, NoReportMeansNoSlots) {
    EXPECT_TRUE(nwdaf::ue_mobility({}, kSupi, kT0, kT0 + seconds(60), std::nullopt).empty());
}

} // namespace
