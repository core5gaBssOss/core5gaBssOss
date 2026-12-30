// ADR-0946: SIGNALLING_STORM (TS 23.288 V19.8.0 6.22), an AMF that gets too many requests from UEs.
// No processes, no network.

#include "sbi_core/datetime.hpp"

#include "signalling_storm.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;

const auto kStart = *sbi_core::parse_rfc3339("2026-12-27T10:00:00Z");

// As the AMF sends it (ADR-0945).
json notification(const char* amf, std::chrono::seconds after, const json& requests_of) {
    json ues = json::array();
    for (const auto& [supi, requests] : requests_of.items()) {
        json one{{"supi", supi}};
        one["ueSignallingInfoList"] =
            json::array({json{{"ueSignallingType", "SERVICE_REQUEST"}, {"numOfReq", requests}},
                         json{{"ueSignallingType", "INITIAL_REGISTRATION"}, {"numOfReq", 1}}});
        ues.push_back(one);
    }
    json report{{"type", "SIGNALLING_MEASUREMENT_UE_RELATED_REPORT"},
                {"timeStamp", sbi_core::format_rfc3339(kStart + after)},
                {"signallingMeasurementUeRelatedInfo", {{"ueRelatedInfoList", ues}}}};
    return {{"amfId", amf}, {"reportList", json::array({report})}};
}

std::vector<json> counts() {
    std::vector<json> out;
    for (const auto& one : {
             notification("amf-1", 60s, {{"imsi-1", 1}, {"imsi-2", 2}}), // 5 requests
             notification("amf-1", 120s, {{"imsi-1", 20}}),              // in two parts, 32
             notification("amf-1", 120s, {{"imsi-2", 10}}),
             notification("amf-1", 180s, {{"imsi-1", 14}}),            // 15
             notification("amf-2", 120s, {{"imsi-3", 3}}),             // 4
             notification("amf-2", 180s, {{"imsi-3", 3}, {"i-4", 0}}), // 5
         }) {
        for (auto& kept : nwdaf::signalling_counts(one)) {
            out.push_back(std::move(kept));
        }
    }
    return out;
}

const nwdaf::SignallingStormConfig kConfig;

std::vector<sbi_gen::SignalStormInfo> told(const json& requirement) {
    return nwdaf::signalling_storm(
        counts(), {{"sigStormReqs", json::array({requirement})}}, kStart, kStart + 200s, kConfig);
}

} // namespace

TEST(NwdafSignallingStorm, TooManyRequestsAtAnAmf) {
    const auto infos = told({{"thrPeriod", 60}, {"sigFreqThr", 14}});
    ASSERT_EQ(infos.size(), 1U) << "amf-2 is quiet";
    EXPECT_EQ(json(infos[0]), json::parse(R"({"tgtNfInstanceIds":["amf-1"],
                  "sigStormCauses":["SIGNALLING_STORM_CAUSED_BY_UE"],
                  "sigInfo":[{"impactRefPoints":["N1"],"sigAnalytics":[
                      {"recvSigNum":32,"recvSigNumFromUe":32,"sigGrowthRate":27}]}]})"));
    EXPECT_TRUE(told({{"thrPeriod", 60}, {"sigFreqThr", 32}}).empty()) << "higher, not equal";

    const auto two_minutes = told({{"thrPeriod", 120}, {"sigFreqThr", 40}});
    ASSERT_EQ(two_minutes.size(), 1U);
    const auto& analytics = two_minutes[0].sigInfo->at(0).sigAnalytics->at(0);
    EXPECT_EQ(analytics.recvSigNum, 47);
    EXPECT_EQ(analytics.sigGrowthRate, 42) << "5 in the two minutes before";
}

TEST(NwdafSignallingStorm, TheUesThatCauseItAreNamed) {
    const auto infos = told({{"thrPeriod", 60}, {"ueReqThr", 10}});
    ASSERT_EQ(infos.size(), 1U);
    EXPECT_EQ(json(*infos[0].srcSupis), json::array({"imsi-1", "imsi-2"}));
    EXPECT_EQ(told({{"thrPeriod", 60}, {"ueReqThr", 10}, {"ueNumThr", 1}}).size(), 1U);
    EXPECT_TRUE(told({{"thrPeriod", 60}, {"ueReqThr", 10}, {"ueNumThr", 2}}).empty());
    const auto of_one =
        told({{"thrPeriod", 60}, {"ueReqThr", 10}, {"supis", json::array({"imsi-2"})}});
    ASSERT_EQ(of_one.size(), 1U);
    EXPECT_EQ(of_one[0].sigInfo->at(0).sigAnalytics->at(0).recvSigNum, 11);
    EXPECT_TRUE(
        told({{"thrPeriod", 60}, {"ueReqThr", 10}, {"tgtNfInstanceIds", json::array({"amf-2"})}})
            .empty());
}

TEST(NwdafSignallingStorm, WithoutAThresholdTheOperatorsApply) {
    EXPECT_TRUE(told(json::object()).empty());
    auto config = kConfig;
    config.ues = 1;
    EXPECT_EQ(
        nwdaf::signalling_storm(counts(), json::object(), kStart, kStart + 200s, config).size(),
        1U);
}

TEST(NwdafSignallingStorm, WhatIsNotCountedIsRefused) {
    const auto refused = [](const json& asked) {
        const auto bad = nwdaf::signalling_storm_request_error(asked, std::nullopt, kConfig);
        return bad ? bad->first : std::string{};
    };
    const auto with = [&](const json& requirement) {
        return refused({{"sigStormReqs", json::array({requirement})}});
    };
    EXPECT_EQ(refused(json::object()), "");
    EXPECT_EQ(refused({{"dnns", json::array({"ims"})}}), "dnns");
    EXPECT_EQ(refused({{"nfInstanceIds", json::array({"smf"})}}), "nfInstanceIds");
    EXPECT_EQ(with({{"thrPeriod", 60}, {"sigFreqThr", 1}}), "");
    EXPECT_EQ(with({{"sigFreqThr", 1}}), "sigStormReqs") << "per second, by default";
    EXPECT_EQ(with({{"thrPeriod", 90}, {"sigFreqThr", 1}}), "sigStormReqs");
    EXPECT_EQ(with({{"ueNumThr", 1}}), "sigStormReqs");
    EXPECT_EQ(with({{"intGroupIds", json::array({"g"})}}), "sigStormReqs");
    EXPECT_EQ(with({{"tgtCauseIds", json::array({"SIGNALLING_STORM_CAUSED_BY_NF"})}}),
              "sigStormReqs");
    auto off = kConfig;
    off.report_period_seconds = 0;
    EXPECT_TRUE(
        nwdaf::signalling_storm_request_error(json::object(), std::nullopt, off).has_value());
}

TEST(NwdafSignallingStorm, TheSettingsAreChecked) {
    std::string error;
    const auto parsed = [&](const json& values) {
        return nwdaf::parse_signalling_storm_config({{"signalling_storm", values}}, error);
    };
    EXPECT_TRUE(parsed(json::object()).has_value());
    EXPECT_FALSE(parsed({{"threshold_period_seconds", 90}}).has_value());
    EXPECT_FALSE(parsed({{"requests", 0}}).has_value());
    EXPECT_TRUE(parsed({{"report_period_seconds", 0}}).has_value());
}
