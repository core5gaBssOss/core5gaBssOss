// ADR-0756: UE_COMMUNICATION (TS 23.288 V19.7.0 6.7.3) statistics for one SUPI from the UPF's
// TS 29.564 USER_DATA_USAGE_MEASURES reports (ADR-0661), shaped as the UPF sends them
// (nfs/upf/src/usage_exposure.cpp notification_item). No processes, no network.

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include "ue_communication.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

constexpr const char* kSupi = "imsi-999700000000001";

std::chrono::system_clock::time_point at(const std::string& t) {
    return *sbi_core::parse_rfc3339(t);
}

// One UPF NotificationItem: the session's CUMULATIVE octets at `ts`.
json item(const std::string& ts,
          std::uint64_t ul,
          std::uint64_t dl,
          const std::string& dnn = "internet",
          std::int64_t sst = 1,
          const std::string& supi = kSupi,
          const std::string& ip = "10.45.0.2") {
    return json{{"eventType", "USER_DATA_USAGE_MEASURES"},
                {"ueIpv4Addr", ip},
                {"timeStamp", ts},
                {"startTime", "2026-12-11T10:00:00Z"},
                {"supi", supi},
                {"dnn", dnn},
                {"snssai", {{"sst", sst}, {"sd", "000001"}}},
                {"userDataUsageMeasurements",
                 json::array({json{{"volumeMeasurement",
                                    {{"totalVolume", std::to_string(ul + dl) + " B"},
                                     {"ulVolume", std::to_string(ul) + " B"},
                                     {"dlVolume", std::to_string(dl) + " B"}}}}})}};
}

nwdaf::UeCommunicationQuery query() {
    nwdaf::UeCommunicationQuery q;
    q.supi = kSupi;
    q.from = at("2026-12-11T09:00:00Z");
    q.to = at("2026-12-11T12:00:00Z");
    return q;
}

TEST(NwdafUeCommunication, TrafficVolumeFollowsTheTs29571Pattern) {
    EXPECT_EQ(nwdaf::traffic_volume_octets("1500 B"), 1500u);
    EXPECT_EQ(nwdaf::traffic_volume_octets("1.5 kB"), 1500u);
    EXPECT_EQ(nwdaf::traffic_volume_octets("2 MB"), 2000000u);
    EXPECT_EQ(nwdaf::traffic_volume_octets("3 GB"), 3000000000u);
    EXPECT_FALSE(nwdaf::traffic_volume_octets("1500"));
    EXPECT_FALSE(nwdaf::traffic_volume_octets("1500 KB")); // SI prefix is lower-case k
    EXPECT_FALSE(nwdaf::traffic_volume_octets("-1 B"));
}

TEST(NwdafUeCommunication, OnlyUsageMeasuresItemsNamingASupiAreCollected) {
    json other = item("2026-12-11T10:00:10Z", 1, 1);
    other["eventType"] = "QOS_MONITORING";
    json anonymous = item("2026-12-11T10:00:10Z", 1, 1);
    anonymous.erase("supi");
    const json data{
        {"notificationItems", json::array({item("2026-12-11T10:00:10Z", 1, 1), other, anonymous})},
        {"correlationId", "c"}};
    EXPECT_EQ(nwdaf::usage_items(data).size(), 1u);
    EXPECT_TRUE(nwdaf::usage_items(json::array()).empty());
    EXPECT_TRUE(nwdaf::usage_items(json{{"notificationItems", 7}}).empty());
}

TEST(NwdafUeCommunication, TheFirstReportIsABaselineNotACommunication) {
    // The URR counts from the session's start, so what came before the first report is unknown.
    EXPECT_TRUE(nwdaf::communications({item("2026-12-11T10:00:10Z", 900, 9000)}, kSupi).empty());
}

TEST(NwdafUeCommunication, ARunOfGrowingReportsIsOneCommunication) {
    const std::vector<json> items{item("2026-12-11T10:00:00Z", 0, 0),
                                  item("2026-12-11T10:00:10Z", 100, 1000),
                                  item("2026-12-11T10:00:20Z", 300, 3000),
                                  item("2026-12-11T10:00:30Z", 300, 3000), // idle: it stops
                                  item("2026-12-11T10:00:40Z", 350, 3500)};
    // Out of order on purpose: the timeline is sorted per session.
    const std::vector<json> shuffled{items[3], items[0], items[4], items[2], items[1]};
    const auto comms = nwdaf::communications(shuffled, kSupi);
    ASSERT_EQ(comms.size(), 2u);
    EXPECT_EQ(comms[0].start, at("2026-12-11T10:00:00Z"));
    EXPECT_EQ(comms[0].stop, at("2026-12-11T10:00:20Z"));
    EXPECT_EQ(comms[0].ul_octets, 300u);
    EXPECT_EQ(comms[0].dl_octets, 3000u);
    EXPECT_EQ(comms[1].start, at("2026-12-11T10:00:30Z"));
    EXPECT_EQ(comms[1].stop, at("2026-12-11T10:00:40Z"));
    EXPECT_EQ(comms[1].ul_octets, 50u);
    EXPECT_EQ(comms[0].dnn, "internet");
}

TEST(NwdafUeCommunication, ACounterThatGoesDownCountsFromZero) {
    const auto comms = nwdaf::communications(
        {item("2026-12-11T10:00:00Z", 500, 500), item("2026-12-11T10:00:10Z", 20, 30)}, kSupi);
    ASSERT_EQ(comms.size(), 1u);
    EXPECT_EQ(comms[0].ul_octets, 20u);
    EXPECT_EQ(comms[0].dl_octets, 30u);
}

TEST(NwdafUeCommunication, AnotherUesAndAnotherSessionsReportsAreKeptApart) {
    const std::vector<json> items{
        item("2026-12-11T10:00:00Z", 0, 0),
        item("2026-12-11T10:00:10Z", 0, 0, "internet", 1, "imsi-999700000000002"),
        item("2026-12-11T10:00:20Z", 900, 900, "internet", 1, "imsi-999700000000002"),
        // A second session of the same UE (another address): its own baseline.
        item("2026-12-11T10:00:10Z", 5000, 5000, "ims", 1, kSupi, "10.46.0.2"),
        item("2026-12-11T10:00:20Z", 10, 10)};
    const auto comms = nwdaf::communications(items, kSupi);
    ASSERT_EQ(comms.size(), 1u);
    EXPECT_EQ(comms[0].ul_octets, 10u);
}

TEST(NwdafUeCommunication, StatisticsArePerTrafficCharacterization) {
    // internet: two communications, 10 s / 100+300 octets UL, and 30 s / 300 octets UL.
    std::vector<json> items{item("2026-12-11T10:00:00Z", 0, 0),
                            item("2026-12-11T10:00:10Z", 100, 1000),
                            item("2026-12-11T10:00:20Z", 100, 1000),
                            item("2026-12-11T10:00:30Z", 200, 2000),
                            item("2026-12-11T10:00:40Z", 300, 3000),
                            item("2026-12-11T10:00:50Z", 400, 4000)};
    // ims on its own session: one communication.
    items.push_back(item("2026-12-11T10:00:00Z", 0, 0, "ims", 1, kSupi, "10.46.0.2"));
    items.push_back(item("2026-12-11T10:00:05Z", 64, 64, "ims", 1, kSupi, "10.46.0.2"));
    const auto out = nwdaf::ue_communication(items, query());
    ASSERT_EQ(out.size(), 2u);
    // By start time: internet's average start (10:00:00 and 10:00:20) is 10:00:10.
    const auto& ims = out[0];
    const auto& internet = out[1];
    EXPECT_EQ(ims.trafChar->dnn, "ims");
    EXPECT_EQ(*ims.ts, "2026-12-11T10:00:00.000Z");
    EXPECT_EQ(*ims.commDur, 5);
    EXPECT_EQ(internet.trafChar->dnn, "internet");
    EXPECT_EQ(*internet.ts, "2026-12-11T10:00:10.000Z");
    EXPECT_DOUBLE_EQ(*internet.tsVariance, 100.0); // starts 10 s either side of the mean
    EXPECT_EQ(*internet.commDur, 20);              // 10 s and 30 s
    EXPECT_DOUBLE_EQ(*internet.commDurVariance, 100.0);
    EXPECT_EQ(*internet.trafChar->ulVol, 200); // 100 and 300 octets
    EXPECT_DOUBLE_EQ(*internet.trafChar->ulVolVariance, 10000.0);
    EXPECT_EQ(*internet.trafChar->dlVol, 2000);
    EXPECT_EQ(internet.trafChar->snssai->sst, 1);
    EXPECT_EQ(*internet.trafChar->snssai->sd, "000001");
    EXPECT_FALSE(*internet.perioCommInd); // fewer than 3 communications
    EXPECT_FALSE(internet.perioTime);
    EXPECT_FALSE(internet.ratio);      // one UE: no group ratio
    EXPECT_FALSE(internet.confidence); // statistics, not predictions
    // The YAML's required members: commDur, trafChar, and ts (not recurringTime).
    const json j = internet;
    EXPECT_TRUE(j.contains("commDur") && j.contains("trafChar") && j.contains("ts"));
}

TEST(NwdafUeCommunication, RegularStartsAreAPeriodicCommunication) {
    // A 10 s burst every 60 s, four times; idle reports at :00 and :20 of each minute.
    std::vector<json> items;
    std::uint64_t ul = 0;
    for (int minute = 0; minute < 4; ++minute) {
        const std::string mm = "0" + std::to_string(minute);
        items.push_back(item("2026-12-11T10:" + mm + ":00Z", ul, ul));
        ul += 100;
        items.push_back(item("2026-12-11T10:" + mm + ":10Z", ul, ul));
        items.push_back(item("2026-12-11T10:" + mm + ":20Z", ul, ul));
    }
    auto out = nwdaf::ue_communication(items, query());
    ASSERT_EQ(out.size(), 1u);
    EXPECT_TRUE(*out[0].perioCommInd);
    EXPECT_EQ(*out[0].perioTime, 60);
    EXPECT_DOUBLE_EQ(*out[0].perioTimeVariance, 0.0);

    // Irregular starts (0, 60, 300 s) are not periodic.
    std::vector<json> irregular{item("2026-12-11T10:00:00Z", 0, 0),
                                item("2026-12-11T10:00:10Z", 1, 1),
                                item("2026-12-11T10:00:20Z", 1, 1),
                                item("2026-12-11T10:01:10Z", 2, 2),
                                item("2026-12-11T10:01:20Z", 2, 2),
                                item("2026-12-11T10:05:10Z", 3, 3)};
    out = nwdaf::ue_communication(irregular, query());
    ASSERT_EQ(out.size(), 1u);
    EXPECT_FALSE(*out[0].perioCommInd);
}

TEST(NwdafUeCommunication, TheTargetPeriodAndTheFiltersSelectCommunications) {
    std::vector<json> items{item("2026-12-11T10:00:00Z", 0, 0),
                            item("2026-12-11T10:00:10Z", 1, 1),
                            item("2026-12-11T10:00:20Z", 1, 1),
                            item("2026-12-11T10:59:00Z", 1, 1),
                            item("2026-12-11T11:00:00Z", 2, 2), // starts 10:59, outside
                            item("2026-12-11T10:00:00Z", 0, 0, "ims", 2, kSupi, "10.46.0.2"),
                            item("2026-12-11T10:00:10Z", 5, 5, "ims", 2, kSupi, "10.46.0.2")};
    auto q = query();
    q.to = at("2026-12-11T10:30:00Z");
    auto out = nwdaf::ue_communication(items, q);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[1].trafChar->dnn, "internet");
    EXPECT_EQ(*out[1].commDur, 10); // only the 10:00:00 communication
    EXPECT_DOUBLE_EQ(*out[1].commDurVariance, 0.0);

    q = query();
    q.dnns = std::vector<std::string>{"ims"};
    out = nwdaf::ue_communication(items, q);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].trafChar->dnn, "ims");

    q = query();
    q.snssais = std::vector<sbi_gen::Snssai>{sbi_gen::Snssai{1, std::string("000001")}};
    out = nwdaf::ue_communication(items, q);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].trafChar->dnn, "internet");

    q.snssais = std::vector<sbi_gen::Snssai>{sbi_gen::Snssai{1, std::nullopt}};
    EXPECT_TRUE(nwdaf::ue_communication(items, q).empty()); // SD must match too
}

TEST(NwdafUeCommunication, OrderingCriterionDirectionAndMaxObjects) {
    // internet: 20 s from 10:00:00; ims: 5 s from 10:00:05; video: 60 s from 10:00:10.
    const std::vector<json> items{
        item("2026-12-11T10:00:00Z", 0, 0),
        item("2026-12-11T10:00:20Z", 1, 1),
        item("2026-12-11T10:00:05Z", 0, 0, "ims", 1, kSupi, "10.46.0.2"),
        item("2026-12-11T10:00:10Z", 1, 1, "ims", 1, kSupi, "10.46.0.2"),
        item("2026-12-11T10:00:10Z", 0, 0, "video", 1, kSupi, "10.47.0.2"),
        item("2026-12-11T10:01:10Z", 1, 1, "video", 1, kSupi, "10.47.0.2")};
    auto q = query();
    auto out = nwdaf::ue_communication(items, q);
    ASSERT_EQ(out.size(), 3u);
    EXPECT_EQ(out[0].trafChar->dnn, "internet");
    EXPECT_EQ(out[1].trafChar->dnn, "ims");
    EXPECT_EQ(out[2].trafChar->dnn, "video");

    q.order_criterion = "DURATION";
    q.order_direction = "DESCENDING";
    q.max_objects = 2;
    out = nwdaf::ue_communication(items, q);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].trafChar->dnn, "video");
    EXPECT_EQ(out[1].trafChar->dnn, "internet");
}

TEST(NwdafUeCommunication, OnlyOneSupiAndNoApplicationIdsAreServed) {
    sbi_gen::TargetUeInformation one;
    one.supis = std::vector<std::string>{kSupi};
    EXPECT_FALSE(nwdaf::ue_communication_target_error(one));
    EXPECT_TRUE(nwdaf::ue_communication_target_error(std::nullopt));
    auto two = one;
    two.supis->push_back("imsi-999700000000002");
    EXPECT_TRUE(nwdaf::ue_communication_target_error(two));
    sbi_gen::TargetUeInformation any;
    any.anyUe = true;
    EXPECT_TRUE(nwdaf::ue_communication_target_error(any));
    auto group = one;
    group.intGroupIds = std::vector<std::string>{"00001-001-01"};
    EXPECT_TRUE(nwdaf::ue_communication_target_error(group));

    EXPECT_FALSE(nwdaf::ue_communication_app_error(std::nullopt));
    EXPECT_TRUE(nwdaf::ue_communication_app_error(std::vector<std::string>{"app1"}));
}

TEST(NwdafUeCommunication, TheSmfSubscriptionAsksForPeriodicPerSessionVolumes) {
    const auto body =
        nwdaf::smf_usage_subscription(kSupi, "n1", "https://nwdaf/inbound/ue-comm", 10);
    EXPECT_EQ(body.at("supi"), kSupi); // the SMF relays UPF_EVENT for one SUPI only (ADR-0662)
    EXPECT_EQ(body.at("notifId"), "n1");
    EXPECT_EQ(body.at("notifUri"), "https://nwdaf/inbound/ue-comm");
    // The UPF refuses CONTINUOUS for this event (ADR-0661): PERIODIC with a positive period.
    EXPECT_EQ(body.at("notifMethod"), "PERIODIC");
    EXPECT_EQ(body.at("repPeriod"), 10);
    const auto& es = body.at("eventSubs").at(0);
    EXPECT_EQ(es.at("event"), "UPF_EVENT");
    const auto& upf = es.at("upfEvents").at(0);
    EXPECT_EQ(upf.at("type"), "USER_DATA_USAGE_MEASURES");
    EXPECT_EQ(upf.at("measurementTypes"), json::array({"VOLUME_MEASUREMENT"}));
    EXPECT_EQ(upf.at("granularityOfMeasurement"), "PER_SESSION");
}

TEST(NwdafUeCommunication, ConfigIsValidated) {
    std::string error;
    auto cfg = nwdaf::parse_ue_communication_config(json::object(), error);
    ASSERT_TRUE(cfg);
    EXPECT_EQ(cfg->report_period_seconds, 10);
    EXPECT_DOUBLE_EQ(cfg->periodic_max_cv, 0.1);
    cfg = nwdaf::parse_ue_communication_config(
        json{{"ue_communication", {{"report_period_seconds", 30}, {"periodic_max_cv", 0.2}}}},
        error);
    ASSERT_TRUE(cfg);
    EXPECT_EQ(cfg->report_period_seconds, 30);
    EXPECT_FALSE(nwdaf::parse_ue_communication_config(
        json{{"ue_communication", {{"report_period_seconds", 0}}}}, error));
    EXPECT_FALSE(nwdaf::parse_ue_communication_config(
        json{{"ue_communication", {{"periodic_max_cv", -1}}}}, error));
    EXPECT_FALSE(nwdaf::parse_ue_communication_config(json{{"ue_communication", 5}}, error));
}

} // namespace
