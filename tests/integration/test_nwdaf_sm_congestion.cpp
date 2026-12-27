// ADR-0940: SM_CONGESTION (TS 23.288 V19.8.0 6.12), who had to wait for sessions, and how long.
// No processes, no network.

#include "sbi_core/datetime.hpp"

#include "sm_congestion.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

const json kSlice{{"sst", 1}, {"sd", "000001"}};

json event(const std::string& supi, const std::string& second, int wait, const char* dnn = "ims") {
    json one{{"event", "SMCC_EXP"},
             {"timeStamp", "2026-12-27T10:00:" + second + "Z"},
             {"supi", supi},
             {"dnn", dnn},
             {"snssai", kSlice}};
    if (wait > 0) {
        one["smNasFromSmf"] = {{"backoffTimer", wait}};
    }
    return one;
}

json told(const json& asked, const std::vector<std::string>& supis = {"a", "b", "c", "d"}) {
    const std::vector<json> events{event("a", "01", 400),
                                   event("a", "30", 200),
                                   event("b", "02", 60),
                                   event("c", "03", 0),
                                   event("d", "04", 900, "internet"),
                                   event("e", "05", 900),
                                   json{{"event", "SMCC_EXP"}, {"supi", "a"}}};
    return json(nwdaf::sm_congestion(events,
                                     asked,
                                     supis,
                                     *sbi_core::parse_rfc3339("2026-12-27T10:00:00Z"),
                                     *sbi_core::parse_rfc3339("2026-12-27T10:00:59Z"),
                                     {}));
}

} // namespace

TEST(NwdafSmCongestion, UesAreListedByHowLongTheyHadToWait) {
    EXPECT_EQ(told({{"dnns", json::array({"ims"})}}),
              json::array({{{"dnn", "ims"},
                            {"snssai", kSlice},
                            {"smcceUeList",
                             {{"highLevel", json::array({"a"})},
                              {"mediumLevel", json::array({"b"})},
                              {"lowLevel", json::array({"c"})}}}}}));
}

TEST(NwdafSmCongestion, TheFiltersAndSubsetsApply) {
    EXPECT_EQ(told({{"snssaia", json::array({kSlice})}}).size(), 2U) << "ims and internet";
    EXPECT_TRUE(told({{"snssais", json::array({{{"sst", 2}}})}}).empty());
    const auto high = told({{"dnns", json::array({"ims"})},
                            {"listOfAnaSubsets", json::array({"LIST_OF_HIGH_EXP_UE"})}});
    ASSERT_EQ(high.size(), 1U);
    EXPECT_EQ(high.at(0).at("smcceUeList"), json({{"highLevel", json::array({"a"})}}));
    EXPECT_TRUE(told({{"dnns", json::array({"ims"})}}, {"z"}).empty());
}

TEST(NwdafSmCongestion, WhatTheSpecificationNeedsIsAskedFor) {
    const auto supis = json{{"supis", json::array({"a"})}}.get<sbi_gen::TargetUeInformation>();
    const json dnn{{"dnns", json::array({"ims"})}};
    EXPECT_FALSE(nwdaf::sm_congestion_request_error(dnn, supis));
    EXPECT_EQ(nwdaf::sm_congestion_request_error(json::object(), supis)->first, "dnns");
    EXPECT_EQ(nwdaf::sm_congestion_request_error(dnn, std::nullopt)->first, "tgtUe");
    const auto any = json{{"anyUe", true}}.get<sbi_gen::TargetUeInformation>();
    EXPECT_EQ(nwdaf::sm_congestion_request_error(dnn, any)->first, "tgtUe");
    auto other = dnn;
    other["listOfAnaSubsets"] = json::array({"RANKING"});
    EXPECT_EQ(nwdaf::sm_congestion_request_error(other, supis)->first, "listOfAnaSubsets");
}

TEST(NwdafSmCongestion, AnEndInTheFutureIsAPrediction) {
    const auto now = *sbi_core::parse_rfc3339("2026-12-27T10:00:00Z");
    const auto until = [](const char* end) {
        return std::optional(json{{"endTs", end}}.get<sbi_gen::EventReportingRequirement>());
    };
    EXPECT_TRUE(nwdaf::wants_prediction(until("2026-12-27T11:00:00Z"), now));
    EXPECT_FALSE(nwdaf::wants_prediction(until("2026-12-27T10:00:00Z"), now));
    EXPECT_FALSE(nwdaf::wants_prediction(std::nullopt, now));
}

TEST(NwdafSmCongestion, OnlyItsEventsOfKnownUesAreKept) {
    auto anonymous = event("a", "01", 1);
    anonymous.erase("supi");
    const json body{
        {"eventNotifs", json::array({event("a", "01", 1), anonymous, {{"event", "QOS_MON"}}, 7})}};
    EXPECT_EQ(nwdaf::smcc_events(body).size(), 1U);
    EXPECT_TRUE(nwdaf::smcc_events(json::array()).empty());
}

TEST(NwdafSmCongestion, TheThresholdsAreChecked) {
    std::string error;
    EXPECT_EQ(nwdaf::parse_sm_congestion_config(json::object(), error)->high_seconds, 600);
    const auto ok = [&](int medium, int high) {
        return nwdaf::parse_sm_congestion_config(
                   {{"sm_congestion",
                     {{"medium_back_off_seconds", medium}, {"high_back_off_seconds", high}}}},
                   error)
            .has_value();
    };
    EXPECT_TRUE(ok(1, 2));
    EXPECT_FALSE(ok(0, 2));
    EXPECT_FALSE(ok(5, 5));
}
