// ADR-0661: the UPF's USER_DATA_USAGE_MEASURES event (TS29564_Nupf_EventExposure.yaml), the UPF
// input of UE Communication analytics (TS 23.288 V19.7.0 6.7.3.4 step 2f). Pure logic: the plan a
// subscription yields, the NotificationData shape, and when reports fall due.

#include <nlohmann/json.hpp>

#include <chrono>
#include <regex>
#include <string>
#include <variant>

#include "usage_exposure.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace ue = upf::usage_exposure;
using namespace std::chrono_literals;

json subscription(json mode, json event = json{{"type", "USER_DATA_USAGE_MEASURES"}}) {
    return json{{"eventList", json::array({std::move(event)})},
                {"eventNotifyUri", "https://127.0.0.1:9999/notify"},
                {"notifyCorrelationId", "corr-1"},
                {"eventReportingMode", std::move(mode)},
                {"ueIpAddress", {{"ipv4Addr", "10.45.0.7"}}},
                {"supi", "imsi-999700000000001"},
                {"dnn", "internet"}};
}

ue::Plan plan_of(const json& sub) {
    auto r = ue::plan_for(sub);
    EXPECT_TRUE(std::holds_alternative<ue::Plan>(r));
    return std::get<ue::Plan>(r);
}

std::string pointer_of(const json& sub) {
    auto r = ue::plan_for(sub);
    EXPECT_TRUE(std::holds_alternative<ue::Rejection>(r));
    return std::holds_alternative<ue::Rejection>(r) ? std::get<ue::Rejection>(r).pointer : "";
}

} // namespace

TEST(UpfUsageExposure, PeriodicSubscriptionBecomesAPlan) {
    const auto plan =
        plan_of(subscription(json{{"trigger", "PERIODIC"}, {"repPeriod", 10}, {"maxReports", 3}},
                             json{{"type", "USER_DATA_USAGE_MEASURES"},
                                  {"immediateFlag", true},
                                  {"measurementTypes", json::array({"VOLUME_MEASUREMENT"})},
                                  {"granularityOfMeasurement", "PER_SESSION"}}));
    EXPECT_EQ(plan.trigger, ue::Trigger::kPeriodic);
    EXPECT_EQ(plan.rep_period, 10s);
    EXPECT_TRUE(plan.immediate);
    EXPECT_EQ(plan.max_reports, 3);
    EXPECT_EQ(plan.ue.ipv4, (std::array<std::uint8_t, 4>{10, 45, 0, 7}));
    EXPECT_EQ(plan.notify_uri, "https://127.0.0.1:9999/notify");
    EXPECT_EQ(plan.correlation_id, "corr-1");
    EXPECT_EQ(plan.supi, "imsi-999700000000001");
}

TEST(UpfUsageExposure, OtherEventsAreNotPlanned) {
    auto sub = subscription(json{{"trigger", "ONE_TIME"}}, json{{"type", "QOS_MONITORING"}});
    EXPECT_TRUE(std::holds_alternative<std::monostate>(ue::plan_for(sub)));
}

TEST(UpfUsageExposure, WhatThisUpfCannotMeasureIsRefusedWithItsPointer) {
    const json periodic{{"trigger", "PERIODIC"}, {"repPeriod", 5}};
    EXPECT_EQ(pointer_of(subscription(
                  periodic,
                  json{{"type", "USER_DATA_USAGE_MEASURES"},
                       {"measurementTypes", json::array({"THROUGHPUT_MEASUREMENT"})}})),
              "/subscription/eventList/0/measurementTypes");
    EXPECT_EQ(pointer_of(subscription(periodic,
                                      json{{"type", "USER_DATA_USAGE_MEASURES"},
                                           {"granularityOfMeasurement", "PER_APPLICATION"}})),
              "/subscription/eventList/0/granularityOfMeasurement");
    EXPECT_EQ(pointer_of(subscription(json{{"trigger", "CONTINUOUS"}})),
              "/subscription/eventReportingMode/trigger");
    EXPECT_EQ(pointer_of(subscription(json{{"trigger", "PERIODIC"}})),
              "/subscription/eventReportingMode/repPeriod");

    auto no_ip = subscription(periodic);
    no_ip.erase("ueIpAddress");
    EXPECT_EQ(pointer_of(no_ip), "/subscription/ueIpAddress");
    auto any_ue = subscription(periodic);
    any_ue["anyUe"] = true;
    EXPECT_EQ(pointer_of(any_ue), "/subscription/anyUe");
    auto bad_expiry = subscription(json{{"trigger", "ONE_TIME"}, {"expiry", "tomorrow"}});
    EXPECT_EQ(pointer_of(bad_expiry), "/subscription/eventReportingMode/expiry");
}

// TS29564 NotificationItem: eventType, timeStamp and one of ueIpv4Addr/ueIpv6Prefix/ueMacAddr are
// required; TS29571 TrafficVolume is '^\d+(\.\d+)? (B|kB|MB|GB|TB)$'.
TEST(UpfUsageExposure, NotificationCarriesTheSessionVolumes) {
    const auto plan = plan_of(subscription(json{{"trigger", "ONE_TIME"}}));
    const auto start = ue::Clock::from_time_t(1'800'000'000);
    const auto now = start + 30s;
    const auto data = ue::notification_data(
        plan,
        ue::notification_item(
            plan, ue::Measured{{1500, 1000, 500}, {{"f", {9, 9, 0}}}}, now, start));
    EXPECT_EQ(data.at("correlationId"), "corr-1");
    ASSERT_EQ(data.at("notificationItems").size(), 1U);
    const auto& item = data["notificationItems"][0];
    EXPECT_EQ(item.at("eventType"), "USER_DATA_USAGE_MEASURES");
    EXPECT_EQ(item.at("ueIpv4Addr"), "10.45.0.7");
    EXPECT_EQ(item.at("supi"), "imsi-999700000000001");
    EXPECT_EQ(item.at("dnn"), "internet");
    EXPECT_EQ(item.at("startTime"), "2027-01-15T08:00:00Z");
    EXPECT_EQ(item.at("timeStamp"), "2027-01-15T08:00:30Z");
    const auto& vm = item.at("userDataUsageMeasurements").at(0).at("volumeMeasurement");
    EXPECT_EQ(vm.at("totalVolume"), "1500 B");
    EXPECT_EQ(vm.at("ulVolume"), "1000 B");
    EXPECT_EQ(vm.at("dlVolume"), "500 B");
    const std::regex traffic_volume(R"(^\d+(\.\d+)? (B|kB|MB|GB|TB)$)");
    for (const auto* k : {"totalVolume", "ulVolume", "dlVolume"}) {
        EXPECT_TRUE(std::regex_match(vm.at(k).get<std::string>(), traffic_volume)) << k;
    }
    EXPECT_EQ(item.at("userDataUsageMeasurements").size(), 1U) << "PER_SESSION";
}

// ADR-0942: TS29564 UserDataUsageMeasurements, "either for the PDU session, or the app-id, or the
// data flow".
TEST(UpfUsageExposure, PerFlowTellsTheSessionAndEachFlowWithTraffic) {
    const auto plan = plan_of(subscription(
        json{{"trigger", "ONE_TIME"}},
        json{{"type", "USER_DATA_USAGE_MEASURES"}, {"granularityOfMeasurement", "PER_FLOW"}}));
    const auto now = ue::Clock::from_time_t(1'800'000'000);
    const auto item = ue::notification_item(
        plan, ue::Measured{{30, 10, 20}, {{"flow a", {7, 3, 4}}, {"idle", {}}}}, now, now);
    const auto& told = item.at("userDataUsageMeasurements");
    ASSERT_EQ(told.size(), 2U) << told;
    EXPECT_FALSE(told[0].contains("flowInfo"));
    EXPECT_EQ(told[0]["volumeMeasurement"]["totalVolume"], "30 B");
    EXPECT_EQ(told[1]["flowInfo"], json({{"flowDescription", "flow a"}}));
    EXPECT_EQ(told[1]["volumeMeasurement"]["dlVolume"], "4 B");
}

TEST(UpfUsageExposure, DateTimeRoundTripsInUtc) {
    const auto t = ue::parse_date_time("2027-01-15T08:00:30Z");
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(ue::date_time(*t), "2027-01-15T08:00:30Z");
    EXPECT_EQ(ue::parse_date_time("2027-01-15T08:00:30.250+00:00"), t);
    EXPECT_FALSE(ue::parse_date_time("2027-01-15T08:00:30+02:00").has_value());
}

TEST(UpfUsageExposure, PeriodicReportsFallDueEachPeriodUntilMaxReports) {
    ue::Reporter r;
    const auto t0 = ue::Clock::from_time_t(1'800'000'000);
    r.add(
        "1",
        plan_of(subscription(json{{"trigger", "PERIODIC"}, {"repPeriod", 10}, {"maxReports", 2}})),
        t0);
    EXPECT_TRUE(r.due(t0).empty()); // no immediateFlag: the first report is one period later
    EXPECT_TRUE(r.due(t0 + 9s).empty());
    auto first = r.due(t0 + 10s);
    ASSERT_EQ(first.size(), 1U);
    EXPECT_FALSE(first[0].last);
    EXPECT_TRUE(r.due(t0 + 15s).empty());
    auto second = r.due(t0 + 20s);
    ASSERT_EQ(second.size(), 1U);
    EXPECT_TRUE(second[0].last);
    EXPECT_EQ(r.size(), 0U);
}

TEST(UpfUsageExposure, OneTimeIsDueOnceAndImmediateCountsTheReportList) {
    ue::Reporter r;
    const auto t0 = ue::Clock::from_time_t(1'800'000'000);
    r.add("1", plan_of(subscription(json{{"trigger", "ONE_TIME"}})), t0);
    auto due = r.due(t0);
    ASSERT_EQ(due.size(), 1U);
    EXPECT_TRUE(due[0].last);
    EXPECT_EQ(r.size(), 0U);

    // PERIODIC with immediateFlag: the 201's reportList is the first report.
    r.add(
        "2",
        plan_of(subscription(json{{"trigger", "PERIODIC"}, {"repPeriod", 10}},
                             json{{"type", "USER_DATA_USAGE_MEASURES"}, {"immediateFlag", true}})),
        t0);
    EXPECT_TRUE(r.count_report("2", t0));
    EXPECT_TRUE(r.due(t0 + 5s).empty());
    EXPECT_EQ(r.due(t0 + 10s).size(), 1U);
}

TEST(UpfUsageExposure, ExpiredSubscriptionsEndWithoutAReport) {
    ue::Reporter r;
    const auto t0 = ue::Clock::from_time_t(1'800'000'000);
    auto plan = plan_of(subscription(json{{"trigger", "PERIODIC"}, {"repPeriod", 10}}));
    plan.expiry = t0 + 5s;
    r.add("1", plan, t0);
    auto due = r.due(t0 + 6s);
    ASSERT_EQ(due.size(), 1U);
    EXPECT_TRUE(due[0].expired);
    EXPECT_EQ(r.size(), 0U);
}

TEST(UpfUsageExposure, SessionByUeIpMapsAndForgets) {
    ue::SessionByUeIp m;
    m.put(std::array<std::uint8_t, 4>{10, 45, 0, 7}, 0x1234);
    EXPECT_EQ(m.get(std::array<std::uint8_t, 4>{10, 45, 0, 7}), 0x1234U);
    EXPECT_FALSE(m.get(std::array<std::uint8_t, 4>{10, 45, 0, 8}).has_value());
    const std::array<std::uint8_t, 16> prefix{0x20, 0x01, 0x0d, 0xb8, 0, 0x45, 0, 1};
    m.put({std::array<std::uint8_t, 4>{10, 45, 0, 9}, prefix}, 0x1235);
    EXPECT_EQ(m.get({std::nullopt, prefix}), 0x1235U);
    EXPECT_EQ(m.get(std::array<std::uint8_t, 4>{10, 45, 0, 9}), 0x1235U);
    m.remove_teid(0x1234);
    EXPECT_FALSE(m.get(std::array<std::uint8_t, 4>{10, 45, 0, 7}).has_value());
}

// ADR-0881: a session with IPv6, found by its prefix or by any address in it.
TEST(UpfUsageExposure, ASessionIsFoundAndReportedByItsIpv6Prefix) {
    const std::array<std::uint8_t, 16> prefix{0x20, 0x01, 0x0d, 0xb8, 0, 0x45, 0, 1};
    for (const json& address : {json{{"ipv6Prefix", "2001:db8:45:1::/64"}},
                                json{{"ipv6Addr", "2001:db8:45:1:a:b:c:d"}}}) {
        auto sub = subscription(json{{"trigger", "ONE_TIME"}});
        sub["ueIpAddress"] = address;
        const auto plan = plan_of(sub);
        ue::SessionByUeIp sessions;
        sessions.put({std::nullopt, prefix}, 0x77);
        EXPECT_EQ(sessions.get(plan.ue), 0x77U) << address;
        const auto now = ue::Clock::from_time_t(1'800'000'000);
        const auto item = ue::notification_item(plan, ue::Measured{{3, 1, 2}}, now, now);
        EXPECT_EQ(item.at("ueIpv6Prefix"), "2001:db8:45:1::/64");
        EXPECT_FALSE(item.contains("ueIpv4Addr"));
    }
}
