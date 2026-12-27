// N47 (ADR-0919): the rules of the visited SMF and of the home CHF, without processes.

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>

#include "charging_sessions.hpp"
#include "roaming_charging.hpp"
#include "visited_networks.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json plmn(const char* mcc, const char* mnc) {
    return {{"mcc", mcc}, {"mnc", mnc}};
}

TEST(VisitedCharging, TheSameReferenceOfTwoNetworksIsNotMixedUp) {
    const auto there = smf::roaming::ref_at("chg-7", "001-02");
    EXPECT_NE(there, "chg-7");
    EXPECT_EQ(smf::roaming::charging_ref(there).at_chf, "chg-7");
    EXPECT_EQ(smf::roaming::charging_ref(there).network, "001-02");
    EXPECT_EQ(smf::roaming::charging_ref("chg-7").at_chf, "chg-7");
    EXPECT_EQ(smf::roaming::charging_ref("chg-7").network, "");
}

TEST(VisitedCharging, TheUsageIsAddedUpByQosFlow) {
    // Two URRs of one QoS flow, a third with a time, and the one of a flow that ended.
    std::vector<smf::UsageFigure> usages{{1, 100, 1, std::nullopt, std::nullopt},
                                         {1, 50, 10, std::nullopt, std::nullopt},
                                         {1, 7, 11, std::nullopt, 30},
                                         {1, 3, 1, 2, std::nullopt}};
    const json info =
        smf::roaming::qos_flow_usage(usages, {{1, 9}, {10, 9}, {11, 1}}, "2026-12-26T12:00:00Z");
    std::map<int, json> by_qfi;
    for (const auto& flow : info.at("multipleQFIcontainer")) {
        by_qfi[flow.contains("qFIContainerInformation")
                   ? flow.at("qFIContainerInformation").at("qFI").get<int>()
                   : 0] = flow;
    }
    ASSERT_EQ(by_qfi.size(), 3U);
    EXPECT_EQ(by_qfi[9].at("totalVolume"), 150);
    EXPECT_EQ(by_qfi[1].at("totalVolume"), 7);
    EXPECT_EQ(by_qfi[1].at("time"), 30);
    EXPECT_EQ(by_qfi[0].at("totalVolume"), 3);
}

TEST(VisitedCharging, IntervalsAddUpAlsoWhenAnotherFlowTakesTheUrr) {
    smf::ChargingSessions sessions;
    sessions.created("chg-1");
    EXPECT_TRUE(sessions.accept("chg-1", 1, {1, 100, 10, std::nullopt, std::nullopt}, false));
    EXPECT_TRUE(sessions.accept("chg-1", 1, {2, 40, 10, std::nullopt, 5}, false));
    EXPECT_FALSE(sessions.accept("chg-1", 1, {2, 40, 10, std::nullopt, 5}, false)) << "a repeat";
    sessions.flow_ended("chg-1", {3, 1, 10, std::nullopt, std::nullopt});
    EXPECT_TRUE(sessions.accept("chg-1", 1, {1, 8, 10, std::nullopt, std::nullopt}, false));
    std::map<std::uint32_t, std::uint64_t> octets;
    for (const auto& sum : sessions.counted("chg-1")) {
        octets[sum.urr_id] = sum.total_volume_octets;
    }
    EXPECT_EQ(octets, (std::map<std::uint32_t, std::uint64_t>{{0, 141}, {10, 8}}));
}

TEST(ChargingSessions, TheFirstReportOfANewFlowIsNoRepeatOfTheOldOnes) {
    smf::ChargingSessions sessions;
    sessions.created("chg-1");
    EXPECT_TRUE(sessions.accept("chg-1", 1, {1, 100, 10, std::nullopt, std::nullopt}, true));
    sessions.urr_ended("chg-1", 10); // cumulative figures
    EXPECT_TRUE(sessions.accept("chg-1", 1, {1, 7, 10, std::nullopt, std::nullopt}, true));
}

TEST(VisitedCharging, AVisitorIsKnownByTheLongestNetworkCode) {
    const auto networks = smf::roaming::partner_settings(
        {{"home_plmns", {plmn("001", "01"), plmn("001", "02")}}, // the second for its prices only
         {"partner_networks",
          json::array({{{"plmn", plmn("001", "02")}, {"chf_api_root", "https://a"}},
                       {{"plmn", plmn("001", "013")}, {"chf_api_root", "https://b"}},
                       {{"plmn", plmn("001", "04")}}})}});
    const smf::roaming::HomeChfs chfs{
        .networks = networks,
        .client = sbi_core::roaming::PartnerClient(networks, {}, [](const auto&) {
            return tl::make_unexpected(std::string("not used"));
        })};
    ASSERT_NE(chfs.home_of("imsi-001020000000001"), nullptr);
    EXPECT_EQ(chfs.home_of("imsi-001020000000001")->api_root, "https://a");
    EXPECT_EQ(chfs.home_of("imsi-001013000000001")->api_root, "https://b");
    EXPECT_EQ(chfs.home_of("imsi-001010000000001"), nullptr) << "a subscriber of this network";
    EXPECT_EQ(chfs.home_of("imsi-262010000000001"), nullptr) << "no agreement";
    EXPECT_EQ(chfs.network_of("imsi-262010000000001"), nullptr);
    EXPECT_EQ(chfs.home_of("imsi-001040000000001"), nullptr) << "home-routed sessions only";
    EXPECT_NE(chfs.network_of("imsi-001040000000001"), nullptr);
    EXPECT_THROW(
        smf::roaming::partner_settings(
            {{"partner_networks",
              json::array({{{"plmn", plmn("001", "02")}, {"chf_api_root", "https://a"}}})}}),
        std::invalid_argument);
}

TEST(VisitedCharging, TheHomeNetworkChecksWhoServesWhom) {
    const auto networks = chf::parse_visited_networks(
        {{"home_plmns", {plmn("001", "02")}}, {"visited_networks", {plmn("001", "01")}}});
    const auto request = [](const json& supi, const json& served_by) {
        return json{{"subscriberIdentifier", supi},
                    {"pDUSessionChargingInformation",
                     {{"pduSessionInformation", {{"servingCNPlmnId", served_by}}}}}};
    };
    const auto good = request("imsi-001020000000001", plmn("001", "01"));
    EXPECT_TRUE(networks.may_charge("001-01", good));
    EXPECT_FALSE(networks.may_charge("001-03", good)) << "it speaks for another network";
    EXPECT_FALSE(networks.may_charge("001-03", request("imsi-001020000000001", plmn("001", "03"))))
        << "no agreement";
    EXPECT_FALSE(networks.may_charge("001-01", request("imsi-001010000000001", plmn("001", "01"))));
    EXPECT_FALSE(networks.may_charge("001-01", request(nullptr, plmn("001", "01"))));
    EXPECT_FALSE(networks.may_charge("001-01", json::object()));
    EXPECT_THROW(chf::parse_visited_networks({{"home_plmns", {plmn("001", "02")}},
                                              {"visited_networks", {plmn("001", "02")}}}),
                 std::invalid_argument);
}

} // namespace
