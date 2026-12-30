// ADR-0938: DN_PERFORMANCE (TS 23.288 V19.8.0 6.14.3), the traffic rate per DNN and S-NSSAI from
// the UPF's usage reports. No processes, no network.

#include "sbi_core/datetime.hpp"

#include "dn_performance.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json item(const std::string& supi,
          const std::string& ts,
          std::uint64_t ul,
          std::uint64_t dl,
          const std::string& dnn = "internet") {
    return json{{"eventType", "USER_DATA_USAGE_MEASURES"},
                {"ueIpv4Addr", "10.45.0.2"},
                {"timeStamp", "2026-12-27T10:00:" + ts + "Z"},
                {"startTime", "2026-12-27T09:00:00Z"},
                {"supi", supi},
                {"dnn", dnn},
                {"snssai", {{"sst", 1}, {"sd", "00000A"}}},
                {"userDataUsageMeasurements",
                 json::array({json{{"volumeMeasurement",
                                    {{"ulVolume", std::to_string(ul) + " B"},
                                     {"dlVolume", std::to_string(dl) + " B"}}}}})}};
}

nwdaf::DnPerformanceQuery query(const json& asked, std::vector<std::string> supis = {"imsi-1"}) {
    auto q = nwdaf::dn_performance_query(asked);
    q.supis = std::move(supis);
    q.from = *sbi_core::parse_rfc3339("2026-12-27T10:00:00Z");
    q.to = *sbi_core::parse_rfc3339("2026-12-27T10:00:59Z");
    return q;
}

sbi_gen::TargetUeInformation target(const json& t) {
    return t.get<sbi_gen::TargetUeInformation>();
}

// 1000 octets before the first report; 10 s at 8000 bit/s, 10 s idle, 10 s at 24000 bit/s.
std::vector<json> one_ue() {
    return {item("imsi-1", "10", 500, 500),
            item("imsi-1", "40", 11000, 30000),
            item("imsi-1", "20", 1000, 10000),
            item("imsi-1", "30", 1000, 10000)};
}

} // namespace

TEST(NwdafDnPerformance, TheRateIsThatOfTheActiveTraffic) {
    const auto infos = nwdaf::dn_performance(one_ue(), query(json::object()));
    ASSERT_EQ(infos.size(), 1U);
    const json told(infos.front());
    EXPECT_EQ(told,
              json({{"dnn", "internet"},
                    {"snssai", {{"sst", 1}, {"sd", "00000A"}}},
                    {"dnPerf",
                     json::array({{{"perfData",
                                    {{"avgTrafficRate", "16000 bps"},
                                     {"maxTrafficRate", "24000 bps"}}}}})}}))
        << told;
}

TEST(NwdafDnPerformance, OnlyTheAskedSubsetsAreTold) {
    const json asked{{"listOfAnaSubsets",
                      json::array({"AGG_TRAFFIC_RATE", "VAR_TRAFFIC_RATE", "NUMBER_OF_UE"})}};
    auto reports = one_ue();
    reports.push_back(item("imsi-2", "10", 0, 0));
    reports.push_back(item("imsi-2", "40", 0, 30000)); // 8000 bit/s
    reports.push_back(item("imsi-3", "10", 0, 0));
    reports.push_back(item("imsi-3", "40", 0, 0)); // idle
    const auto infos =
        nwdaf::dn_performance(reports, query(asked, {"imsi-1", "imsi-2", "imsi-3", "imsi-1"}));
    ASSERT_EQ(infos.size(), 1U);
    const json perf = json(infos.front()).at("dnPerf").at(0).at("perfData");
    EXPECT_EQ(perf.size(), 4U) << perf;
    EXPECT_EQ(perf.at("aggTrafficRate"), "18667 bps"); // 560000 bit in the 30 s observed
    EXPECT_EQ(perf.at("minTrafficRate"), "8000 bps");
    EXPECT_EQ(perf.at("numOfUe"), 2);
    EXPECT_NEAR(perf.at("varTrafficRate").get<double>(), 56888888.9, 1.0); // 8000, 24000, 8000
}

TEST(NwdafDnPerformance, FiltersOrderAndLimitTheList) {
    auto reports = one_ue();
    reports.push_back(item("imsi-1", "10", 0, 0, "ims"));
    reports.push_back(item("imsi-1", "20", 0, 2000, "ims")); // 1600 bit/s
    const auto first = [&](const json& asked, std::optional<std::int64_t> most = {}) {
        auto q = query(asked);
        q.max_objects = most;
        const auto infos = nwdaf::dn_performance(reports, q);
        return std::pair(infos.size(), infos.empty() ? "" : infos.front().dnn.value_or(""));
    };
    const auto order = [](const char* by, const char* way) {
        return json{{"dnPerfReqs", json::array({{{"dnPerfOrderCriter", by}, {"order", way}}})}};
    };
    using Found = std::pair<std::size_t, std::string>;
    EXPECT_EQ(first(order("AVERAGE_TRAFFIC_RATE", "DESCENDING")), Found(2, "internet"));
    EXPECT_EQ(first(order("MAXIMUM_TRAFFIC_RATE", "ASCENDING")), Found(2, "ims"));
    EXPECT_EQ(first(order("AVERAGE_TRAFFIC_RATE", "DESCENDING"), 1), Found(1, "internet"));
    EXPECT_EQ(first({{"dnns", {"ims"}}}), Found(1, "ims"));
    EXPECT_EQ(first({{"snssais", json::array({{{"sst", 1}, {"sd", "00000a"}}})}}).first, 2U);
    EXPECT_EQ(first({{"snssaia", json::array({{{"sst", 2}}})}}).first, 0U);
}

TEST(NwdafDnPerformance, OutsideThePeriodAndWithoutTrafficNothingIsTold) {
    auto q = query(json::object());
    q.to = *sbi_core::parse_rfc3339("2026-12-27T10:00:15Z");
    EXPECT_TRUE(nwdaf::dn_performance(one_ue(), q).empty());
    EXPECT_TRUE(nwdaf::dn_performance(one_ue(), query(json::object(), {"imsi-9"})).empty());
    EXPECT_TRUE(nwdaf::dn_performance({item("imsi-1", "10", 5, 5)}, query(json::object())).empty());
}

TEST(NwdafDnPerformance, WhatIsNotMeasuredIsRefusedByName) {
    const auto supi = target({{"supis", {"imsi-1"}}});
    const auto refused = [&](const json& asked) {
        const auto bad = nwdaf::dn_performance_request_error(asked, supi);
        return bad ? bad->first : "";
    };
    EXPECT_EQ(refused(json::object()), "");
    EXPECT_EQ(refused({{"dnns", {"internet"}}, {"listOfAnaSubsets", {"MAX_TRAFFIC_RATE"}}}), "");
    EXPECT_EQ(refused({{"appIds", {"video"}}}), "appIds");
    EXPECT_EQ(refused({{"dnais", {"edge"}}}), "dnais");
    EXPECT_EQ(refused({{"listOfAnaSubsets", {"AVG_PACKET_DELAY"}}}), "listOfAnaSubsets");
    EXPECT_EQ(
        refused({{"dnPerfReqs", json::array({{{"dnPerfOrderCriter", "AVERAGE_PACKET_DELAY"}}})}}),
        "dnPerfReqs");
    EXPECT_EQ(refused({{"dnPerfReqs",
                        json::array({{{"reportThresholds",
                                       json::array({{{"avgTrafficRate", "1 Mbps"}}})}}})}}),
              "dnPerfReqs");
    for (const json& other :
         {json{{"anyUe", true}}, json{{"intGroupIds", {"g"}}}, json{{"gpsis", {"msisdn-1"}}}}) {
        const auto bad = nwdaf::dn_performance_request_error(json::object(), target(other));
        ASSERT_TRUE(bad.has_value()) << other;
        EXPECT_EQ(bad->first, "tgtUe");
    }
    EXPECT_TRUE(nwdaf::dn_performance_request_error(json::object(), std::nullopt).has_value());
}
