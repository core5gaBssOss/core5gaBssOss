// ADR-0649: the NWDAF slice load level analytic (TS 23.288 V19.7.0 clause 6.3) over the NSACF's
// TS 29.536 SACEventReport notifications. Pure logic, no I/O.

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "analytics.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

// One SACEventReport as the NSACF sends it (nfs/nsacf/src/main.cpp make_report_item): the slice in
// eventFilter, the reached number in sliceStautsInfo (the spec's own spelling).
json ue_report(std::int64_t sst, std::optional<std::string> sd, std::int64_t ues) {
    json filter = {{"sst", sst}};
    if (sd) {
        filter["sd"] = *sd;
    }
    return {{"report",
             {{"eventType", "NUM_OF_REGD_UES"},
              {"eventState", {{"active", true}}},
              {"timeStamp", "2026-11-30T05:00:00Z"},
              {"eventFilter", filter},
              {"sliceStautsInfo", {{"reachedNumUes", {{"numericValNumUes", ues}}}}}}}};
}

json pdu_report(std::int64_t sst, std::int64_t sessions) {
    return {{"report",
             {{"eventType", "NUM_OF_ESTD_PDU_SESSIONS"},
              {"eventState", {{"active", true}}},
              {"timeStamp", "2026-11-30T05:00:00Z"},
              {"eventFilter", {{"sst", sst}}},
              {"sliceStautsInfo", {{"reachedNumPduSess", {{"numericValNumPduSess", sessions}}}}}}}};
}

sbi_gen::Snssai snssai(std::int64_t sst, std::optional<std::string> sd = std::nullopt) {
    sbi_gen::Snssai s;
    s.sst = sst;
    s.sd = sd;
    return s;
}

} // namespace

TEST(NwdafSliceLoad, TheLoadLevelIsTheMeanPercentageOfTheQuotaOverTheReports) {
    // 10 then 30 of 100 UEs: loads 10 and 30, mean 20.
    const std::map<std::string, nwdaf::SliceQuota> quotas = {{"1", {100, 0}}};
    const auto out =
        nwdaf::slice_load_level({ue_report(1, {}, 10), ue_report(1, {}, 30)}, quotas, {});
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].loadLevelInformation, 20);
    ASSERT_EQ(out[0].snssais.size(), 1u);
    EXPECT_EQ(out[0].snssais[0].sst, 1);
    EXPECT_FALSE(out[0].snssais[0].sd.has_value());
}

TEST(NwdafSliceLoad, TheBusierOfUesAndPduSessionsSetsTheLoad) {
    // UEs 20/100 -> 20; then PDU sessions 40/50 -> max(20, 80) = 80; mean (20 + 80) / 2 = 50.
    const std::map<std::string, nwdaf::SliceQuota> quotas = {{"1", {100, 50}}};
    const auto out = nwdaf::slice_load_level({ue_report(1, {}, 20), pdu_report(1, 40)}, quotas, {});
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].loadLevelInformation, 50);
}

TEST(NwdafSliceLoad, ALoadOverTheQuotaIsCappedAtOneHundred) {
    const std::map<std::string, nwdaf::SliceQuota> quotas = {{"1", {10, 0}}};
    const auto out = nwdaf::slice_load_level({ue_report(1, {}, 25)}, quotas, {});
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].loadLevelInformation, 100);
}

TEST(NwdafSliceLoad, ASliceWithoutAQuotaOrWithoutReportsIsOmittedNotZero) {
    // Slice 2 reports but has no quota; slice 3 has a quota but no report.
    const std::map<std::string, nwdaf::SliceQuota> quotas = {{"1", {100, 0}}, {"3", {100, 0}}};
    const auto out =
        nwdaf::slice_load_level({ue_report(1, {}, 50), ue_report(2, {}, 50)}, quotas, {});
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].snssais[0].sst, 1);
}

TEST(NwdafSliceLoad, SlicesAreKeptApartBySdAndTheFilterSelectsThem) {
    // sst 1 with two SDs is two slices; the SD matches case-insensitively (TS 29.571 Snssai sd is
    // a hex string). The filter asks for one of them.
    const std::map<std::string, nwdaf::SliceQuota> quotas = {{"1-0000aa", {100, 0}},
                                                             {"1-0000bb", {100, 0}}};
    const std::vector<json> reports = {ue_report(1, "0000AA", 40), ue_report(1, "0000bb", 90)};
    const auto all = nwdaf::slice_load_level(reports, quotas, {});
    ASSERT_EQ(all.size(), 2u);
    const auto one = nwdaf::slice_load_level(
        reports, quotas, std::vector<sbi_gen::Snssai>{snssai(1, std::string("0000BB"))});
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0].loadLevelInformation, 90);
    EXPECT_EQ(one[0].snssais[0].sd, std::optional<std::string>("0000bb")); // echoed as reported
}

TEST(NwdafSliceLoad, AdditionalReportsCountAndMalformedItemsAreSkipped) {
    const std::map<std::string, nwdaf::SliceQuota> quotas = {{"1", {100, 0}}};
    json combined = ue_report(1, {}, 10);
    combined["additionReports"] = json::array({ue_report(1, {}, 30)["report"],
                                               json{{"eventFilter", "not-a-snssai"}},
                                               json{{"eventFilter", {{"sst", 1}}}}});
    const auto out =
        nwdaf::slice_load_level({combined, json("garbage"), json::object()}, quotas, {});
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].loadLevelInformation, 20); // only the two well-formed items count
}
