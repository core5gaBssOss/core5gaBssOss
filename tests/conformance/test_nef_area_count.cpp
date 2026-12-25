// ADR-0899: the AF's NUMBER_OF_UES_IN_AN_AREA as a Namf_EventExposure subscription.

#include "area_count.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace ac = nef::area_count;

json tai() {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}};
}

sbi_gen::MonitoringEventSubscription af(const json& patch) {
    json out{{"notificationDestination", "https://af/notify"},
             {"monitoringType", "NUMBER_OF_UES_IN_AN_AREA"},
             {"locationType", "LAST_KNOWN_LOCATION"},
             {"maximumNumberOfReports", 1},
             {"locationArea5G", {{"nwAreaInfo", {{"tais", json::array({tai()})}}}}}};
    out.merge_patch(patch);
    return out.get<sbi_gen::MonitoringEventSubscription>();
}

TEST(NefAreaCount, TheAmfIsAskedForOneImmediateReportOfTheArea) {
    const auto request = ac::at_amf(af(json::object()), "nef-1", "https://nef/callback");
    ASSERT_TRUE(request.has_value()) << request.error().reason;
    const json sub = json(*request).at("subscription");
    EXPECT_EQ(sub.at("anyUE"), true);
    EXPECT_EQ(sub.at("nfId"), "nef-1");
    EXPECT_EQ(sub.at("options").at("trigger"), "ONE_TIME");
    const auto& event = sub.at("eventList").at(0);
    EXPECT_EQ(event.at("type"), "UES_IN_AREA_REPORT");
    EXPECT_EQ(event.at("immediateFlag"), true);
    EXPECT_EQ(event.at("areaList").at(0).at("presenceInfo").at("trackingAreaList").at(0), tai());
}

TEST(NefAreaCount, WhatWouldGiveAWrongNumberIsRefused) {
    const auto refused = [](const json& patch) {
        const auto request = ac::at_amf(af(patch), "nef-1", "https://nef/callback");
        return request.has_value() ? std::string() : request.error().attribute;
    };
    EXPECT_EQ(refused({{"locationType", nullptr}}), "/locationType");
    EXPECT_EQ(refused({{"locationType", "CURRENT_LOCATION"}}), "/locationType");
    EXPECT_EQ(refused({{"externalGroupId", "group@example.com"}}), "/externalGroupId");
    EXPECT_EQ(refused({{"subType", "AERIAL_UE"}}), "/subType");
    EXPECT_EQ(refused({{"sesEstInd", true}}), "/sesEstInd");
    EXPECT_EQ(refused({{"locationArea5G", nullptr}}), "/locationArea5G");
    EXPECT_EQ(refused({{"locationArea5G", {{"nwAreaInfo", {{"tais", nullptr}}}}}}),
              "/locationArea5G");
    EXPECT_EQ(refused({{"maximumNumberOfReports", nullptr}}), "/repPeriod");
    EXPECT_EQ(refused({{"maximumNumberOfReports", nullptr}, {"repPeriod", 60}}), "");
}

TEST(NefAreaCount, AnAnswerWithoutANumberIsNotZero) {
    sbi_gen::AmfCreatedEventSubscription answer;
    EXPECT_FALSE(ac::count_of(answer).has_value());
    sbi_gen::AmfEventReport report;
    report.type.value = sbi_gen::AmfEventType::UES_IN_AREA_REPORT;
    answer.reportList = std::vector{report};
    EXPECT_FALSE(ac::count_of(answer).has_value());
    answer.reportList->front().numberOfUes = 0;
    EXPECT_EQ(ac::count_of(answer), 0);
    EXPECT_EQ(json(ac::af_report(3, af(json::object()))).at("uePerLocationReport").at("ueCount"),
              3);
}

} // namespace
