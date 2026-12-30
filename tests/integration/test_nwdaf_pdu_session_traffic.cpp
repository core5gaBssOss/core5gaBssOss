// ADR-0942: PDU_SESSION_TRAFFIC (TS 23.288 V19.8.0 6.20), whether phones send what is expected in a
// session. No processes, no network.

#include "sbi_core/datetime.hpp"

#include "pdu_session_traffic.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

const char* const kCall = "permit out 17 from any 5004 to assigned";
const char* const kGame = "permit out 17 from any 7000 to assigned";

json measured(int ul, int dl, const char* flow = nullptr) {
    json one{{"volumeMeasurement",
              {{"ulVolume", std::to_string(ul) + " B"}, {"dlVolume", std::to_string(dl) + " B"}}}};
    if (flow != nullptr) {
        one["flowInfo"] = {{"flowDescription", flow}};
    }
    return one;
}

json report(const std::string& second, const json& measures) {
    return {{"eventType", "USER_DATA_USAGE_MEASURES"},
            {"ueIpv4Addr", "10.45.0.2"},
            {"timeStamp", "2026-12-27T10:00:" + second + "Z"},
            {"startTime", "2026-12-27T09:00:00Z"},
            {"supi", "a"},
            {"dnn", "ims"},
            {"snssai", {{"sst", 1}}},
            {"userDataUsageMeasurements", measures}};
}

// From 10:00:10 to 10:00:30: 1100 octets in all, 300 of the call, 600 of the game.
const std::vector<json> kReports{
    report("10", json::array({measured(100, 100), measured(50, 50, kCall)})),
    report("20", json::array({measured(400, 200), measured(150, 150, kCall)})),
    report("30",
           json::array({measured(500, 800), measured(200, 200, kCall), measured(100, 500, kGame)})),
};

json expect(const char* flow) {
    return {{"dnns", json::array({"ims"})},
            {"pduSesTrafReqs", json::array({{{"flowDescs", json::array({flow})}}})}};
}

json told(const json& asked) {
    return json(nwdaf::pdu_session_traffic(kReports,
                                           asked,
                                           {"a", "z"},
                                           {*sbi_core::parse_rfc3339("2026-12-27T10:00:00Z"),
                                            *sbi_core::parse_rfc3339("2026-12-27T10:00:59Z"),
                                            {}}));
}

json refused(const json& asked, const json& target = {{"supis", json::array({"a"})}}) {
    const auto bad =
        nwdaf::pdu_session_traffic_request_error(asked, target.get<sbi_gen::TargetUeInformation>());
    return bad ? json(bad->first) : json();
}

} // namespace

TEST(NwdafPduSessionTraffic, ExpectedAndOtherTrafficAreTold) {
    const auto infos = told(expect("permit out  17 from any 5004 to assigned"));
    ASSERT_EQ(infos.size(), 1U) << infos;
    const auto& info = infos.at(0);
    EXPECT_EQ(info.at("supis"), json::array({"a"}));
    EXPECT_EQ(info.at("dnn"), "ims");
    EXPECT_EQ(info.at("snssai"), json({{"sst", 1}}));
    const auto& match = info.at("tdMatchTrafs");
    ASSERT_EQ(match.size(), 1U);
    EXPECT_EQ(match.at(0).at("allVol"), 300);
    EXPECT_EQ(match.at(0).at("pduSesTrafReqs").size(), 1U);
    // "ordered by descending volume"; what no rule of the UPF describes has no description.
    EXPECT_EQ(
        info.at("tdUnmatchTrafs"),
        json::array({{{"ulVol", 100},
                      {"dlVol", 500},
                      {"allVol", 600},
                      {"pduSesTrafReqs", json::array({{{"flowDescs", json::array({kGame})}}})}},
                     {{"ulVol", 150}, {"dlVol", 50}, {"allVol", 200}}}));
}

TEST(NwdafPduSessionTraffic, SubsetsAndFiltersApply) {
    auto asked = expect(kCall);
    asked["listOfAnaSubsets"] = json::array({"TRAFFIC_MATCH_TD"});
    EXPECT_FALSE(told(asked).at(0).contains("tdUnmatchTrafs"));
    EXPECT_TRUE(told(asked).at(0).contains("tdMatchTrafs"));
    asked = expect("permit out 6 from any to assigned");
    EXPECT_FALSE(told(asked).at(0).contains("tdMatchTrafs"));
    asked["dnns"] = json::array({"internet"});
    EXPECT_TRUE(told(asked).empty());
}

TEST(NwdafPduSessionTraffic, WhatIsNotKnownIsRefused) {
    EXPECT_TRUE(refused(expect(kCall)).is_null());
    EXPECT_EQ(refused(expect(kCall), {{"anyUe", true}}), "tgtUe");
    auto asked = expect(kCall);
    asked.erase("dnns");
    EXPECT_EQ(refused(asked), "dnns");
    asked = expect(kCall);
    asked["pduSesTrafReqs"] = json::array({{{"appId", "x"}}});
    EXPECT_EQ(refused(asked), "pduSesTrafReqs");
    asked.erase("pduSesTrafReqs");
    EXPECT_EQ(refused(asked), "pduSesTrafReqs");
    asked = expect(kCall);
    asked["networkArea"] = json::object();
    EXPECT_EQ(refused(asked), "networkArea");
    asked = expect(kCall);
    asked["listOfAnaSubsets"] = json::array({"RANKING"});
    EXPECT_EQ(refused(asked), "listOfAnaSubsets");
}
