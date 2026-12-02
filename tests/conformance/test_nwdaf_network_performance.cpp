// ADR-0653: the NWDAF's NETWORK_PERFORMANCE number of UEs (nfs/nwdaf/src/analytics.cpp
// nwdaf::num_of_ue_per_ta), TS 23.288 V19.7.0 6.6, Table 6.6.3-1 "Number of UEs: Average number
// of UEs observed in the area subset". The input is TS 29.518 AmfEventNotification bodies
// (ADR-0651) and the output TS 29.520 NetworkPerfInfo, checked against the YAML's required members
// (networkArea, nwPerfType, and relativeRatio or absoluteNum).

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <chrono>

#include "analytics.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using std::chrono::seconds;

const auto kT0 = std::chrono::system_clock::time_point{} + std::chrono::hours(24 * 20000);

json tai(const char* tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}

json report(const char* supi, std::chrono::system_clock::time_point at, const char* tac) {
    return {{"notifyCorrelationId", "amf"},
            {"reportList",
             json::array({{{"type", "LOCATION_REPORT"},
                           {"state", {{"active", true}}},
                           {"timeStamp", sbi_core::format_rfc3339(at)},
                           {"supi", supi},
                           {"location",
                            {{"nrLocation",
                              {{"tai", tai(tac)},
                               {"ncgi",
                                {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                                 {"nrCellId", "000000010"}}}}}}}}})}};
}

TEST(NwdafNetworkPerformance, NumberOfUesIsTheTimeWeightedAveragePerTa) {
    // Over [t0, t0+100]: UE a in TA 1 all the time; UE b in TA 1 for 50 s, then TA 2 for 50 s.
    const std::vector<json> in = {
        report("imsi-999700000000001", kT0, "000001"),
        report("imsi-999700000000002", kT0, "000001"),
        report("imsi-999700000000002", kT0 + seconds(50), "000002"),
    };
    const auto out = nwdaf::num_of_ue_per_ta(
        in, {tai("000001"), tai("000002")}, std::nullopt, kT0, kT0 + seconds(100), std::nullopt);
    ASSERT_EQ(out.size(), 2U);
    const json first = out[0];
    EXPECT_EQ(first.at("nwPerfType"), "NUM_OF_UE");
    EXPECT_EQ(first.at("networkArea").at("tais").at(0).at("tac"), "000001");
    EXPECT_EQ(first.at("anaPeriod").at("startTime"), sbi_core::format_rfc3339(kT0));
    EXPECT_EQ(first.at("anaPeriod").at("stopTime"), sbi_core::format_rfc3339(kT0 + seconds(100)));
    EXPECT_EQ(first.at("absoluteNum"), 2) << "1.5 UEs on average, rounded to the nearest";
    EXPECT_FALSE(first.contains("relativeRatio"));
    EXPECT_EQ(json(out[1]).at("absoluteNum"), 1) << "0.5 UEs on average, rounded";
}

TEST(NwdafNetworkPerformance, TacCaseDoesNotMatterAndAnEmptyTaCountsZero) {
    const std::vector<json> in = {report("imsi-999700000000001", kT0, "00000a")};
    const auto out = nwdaf::num_of_ue_per_ta(
        in, {tai("00000A"), tai("000009")}, std::nullopt, kT0, kT0 + seconds(10), std::nullopt);
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(json(out[0]).at("absoluteNum"), 1);
    EXPECT_EQ(json(out[1]).at("absoluteNum"), 0);
}

TEST(NwdafNetworkPerformance, SupiTargetCountsOnlyThoseUes) {
    const std::vector<json> in = {
        report("imsi-999700000000001", kT0, "000001"),
        report("imsi-999700000000002", kT0, "000001"),
    };
    const auto out = nwdaf::num_of_ue_per_ta(in,
                                             {tai("000001")},
                                             std::vector<std::string>{"imsi-999700000000002"},
                                             kT0,
                                             kT0 + seconds(10),
                                             std::nullopt);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(json(out[0]).at("absoluteNum"), 1);
}

TEST(NwdafNetworkPerformance, AUeThatArrivedBeforeThePeriodCountsFromItsStart) {
    const std::vector<json> in = {report("imsi-999700000000001", kT0, "000001")};
    const auto out = nwdaf::num_of_ue_per_ta(
        in, {tai("000001")}, std::nullopt, kT0 + seconds(100), kT0 + seconds(110), std::nullopt);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(json(out[0]).at("absoluteNum"), 1);
}

TEST(NwdafNetworkPerformance, MaxObjectNbrKeepsTheFirstTas) {
    const std::vector<json> in = {report("imsi-999700000000001", kT0, "000001")};
    const auto out = nwdaf::num_of_ue_per_ta(
        in, {tai("000001"), tai("000002"), tai("000003")}, std::nullopt, kT0, kT0 + seconds(10), 2);
    EXPECT_EQ(out.size(), 2U);
}

TEST(NwdafNetworkPerformance, NoReportOrAnEmptyPeriodGivesNothing) {
    EXPECT_TRUE(nwdaf::num_of_ue_per_ta(
                    {}, {tai("000001")}, std::nullopt, kT0, kT0 + seconds(10), std::nullopt)
                    .empty());
    const std::vector<json> in = {report("imsi-999700000000001", kT0, "000001")};
    EXPECT_TRUE(
        nwdaf::num_of_ue_per_ta(in, {tai("000001")}, std::nullopt, kT0, kT0, std::nullopt).empty());
}

} // namespace
