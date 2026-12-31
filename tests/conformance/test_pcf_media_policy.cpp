// ADR-0745 phase 2: the PCC rules the PCF derives from an N5 AF session's media components
// (TS29514_Npcf_PolicyAuthorization.yaml MediaComponent / MediaSubComponent) through the
// operator's media_component_policies templates (TS 29.513's mapping is not in the repository).

#include <fstream>

#include "TS26510_CommonData_grp.hpp"
#include "media_policy.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json config() {
    return json::parse(R"({"media_component_policies": [{
        "medType": "AUDIO", "precedence": 20, "flowDirection": "BIDIRECTIONAL",
        "qosData": {"5qi": 1, "gbrUl": "128 Kbps", "gbrDl": "128 Kbps", "maxbrUl": "128 Kbps",
                    "maxbrDl": "128 Kbps",
                    "arp": {"priorityLevel": 2, "preemptCap": "MAY_PREEMPT",
                            "preemptVuln": "NOT_PREEMPTABLE"}},
        "chargingData": {"ratingGroup": 3, "online": true, "meteringMethod": "VOLUME"}}]})");
}

json call(const std::string& med_type) {
    return json::parse(R"({"ueIpv4": "10.45.0.7", "dnn": "ims", "medComponents": {"1": {
        "medCompN": 1, "medType": ")" +
                       med_type + R"(", "medSubComps": {"1": {"fNum": 1, "fDescs": [
            "permit out 17 from 192.0.2.10 49000 to 10.45.0.7 50000",
            "permit in 17 from 10.45.0.7 50000 to 192.0.2.10 49000"]}}}}})");
}

} // namespace

TEST(PcfMediaPolicy, AnAudioComponentBecomesOnePccRuleWithItsOwnQosAndChargingData) {
    const auto templates = pcf::media_policy::parse(config());
    ASSERT_TRUE(templates.has_value()) << templates.error();
    const auto decision = pcf::media_policy::decision_for(*templates, "7", call("AUDIO"));
    ASSERT_TRUE(decision.has_value()) << decision.error();
    const auto& rule = decision->at("pccRules").at("af-7-1");
    EXPECT_EQ(rule.at("precedence"), 20);
    EXPECT_EQ(rule.at("refQosData"), json::array({"af-7-1-qos"}));
    EXPECT_EQ(rule.at("refChgData"), json::array({"af-7-1-chg"}));
    // The AF's downlink and uplink descriptions of the one RTP flow become one bidirectional
    // filter written as for downlink.
    ASSERT_EQ(rule.at("flowInfos").size(), 1U);
    EXPECT_EQ(rule.at("flowInfos")[0].at("flowDescription"),
              "permit out 17 from 192.0.2.10 49000 to assigned 50000");
    EXPECT_EQ(rule.at("flowInfos")[0].at("flowDirection"), "BIDIRECTIONAL");
    EXPECT_EQ(decision->at("qosDecs").at("af-7-1-qos").at("qosId"), "af-7-1-qos");
    EXPECT_EQ(decision->at("qosDecs").at("af-7-1-qos").at("5qi"), 1);
    EXPECT_EQ(decision->at("chgDecs").at("af-7-1-chg").at("ratingGroup"), 3);
    // The fragment is a valid TS 29.512 SmPolicyDecision.
    EXPECT_NO_THROW((void)decision->get<sbi_gen::SmPolicyDecision>());
}

// ADR-0997: what an AF asks for by name (TS 29.514 qosReference), with the shipped policies.
TEST(PcfMediaPolicy, AQosReferenceGivesTheQosThatTheOperatorHasForIt) {
    std::ifstream in(PCF_CONFIG_FIXTURE_PATH);
    const auto templates = pcf::media_policy::parse(json::parse(in));
    ASSERT_TRUE(templates.has_value()) << templates.error();
    auto wanted = call("OTHER");
    EXPECT_TRUE(pcf::media_policy::decision_for(*templates, "7", wanted)->empty());
    wanted["medComponents"]["1"]["qosReference"] = "v2x-high";
    auto decision = pcf::media_policy::decision_for(*templates, "7", wanted);
    ASSERT_TRUE(decision.has_value()) << decision.error();
    EXPECT_EQ(decision->at("qosDecs").at("af-7-1-qos").at("5qi"), 3);
    EXPECT_EQ(decision->at("chgDecs").at("af-7-1-chg").at("online"), true);
    EXPECT_NO_THROW((void)decision->get<sbi_gen::SmPolicyDecision>());
    wanted["medComponents"]["1"]["qosReference"] = "unheard-of";
    EXPECT_TRUE(pcf::media_policy::decision_for(*templates, "7", wanted)->empty());

    auto twice = json::parse(R"({"qos_reference_policies": [
        {"qosReference": "a", "qosData": {}}, {"qosReference": "a", "qosData": {}}]})");
    EXPECT_FALSE(pcf::media_policy::parse(twice).has_value());
}

// ADR-0837, TS 29.512 4.2.6.1: an update names what is new or changed, and null for what goes.
TEST(PcfMediaPolicy, AChangedCallSendsItsRuleAgainAndAnEndedOneSendsNulls) {
    const auto templates = pcf::media_policy::parse(config());
    ASSERT_TRUE(templates.has_value());
    const auto wanted = pcf::media_policy::decision_for(*templates, "7", call("AUDIO"));
    ASSERT_TRUE(wanted.has_value());
    // The PDU session has rules with 20 and 22 already.
    const auto start = pcf::media_policy::change_rules(json::object(), *wanted, {20, 22});
    EXPECT_EQ(start.update.at("pccRules").at("af-7-1").at("precedence"), 21);
    EXPECT_EQ(start.update, start.installed);

    const auto same = pcf::media_policy::change_rules(start.installed, *wanted, {20, 22});
    EXPECT_TRUE(same.update.empty()) << same.update;

    auto moved = call("AUDIO");
    moved["medComponents"]["1"]["medSubComps"]["1"]["fDescs"] = {
        "permit out 17 from 192.0.2.10 49002 to 10.45.0.7 50000"};
    const auto hold = pcf::media_policy::change_rules(
        start.installed, *pcf::media_policy::decision_for(*templates, "7", moved), {20, 22});
    EXPECT_EQ(hold.update.at("pccRules").at("af-7-1").at("precedence"), 21);
    EXPECT_EQ(hold.update.at("qosDecs").at("af-7-1-qos").at("5qi"), 1)
        << "the rule comes with the data it refers to";
    EXPECT_NO_THROW((void)hold.update.get<sbi_gen::SmPolicyDecision>());

    const json gone{{"pccRules", {{"af-7-1", nullptr}}},
                    {"qosDecs", {{"af-7-1-qos", nullptr}}},
                    {"chgDecs", {{"af-7-1-chg", nullptr}}}};
    const auto end = pcf::media_policy::change_rules(hold.installed, json::object(), {});
    EXPECT_EQ(end.update, gone);
    EXPECT_TRUE(end.installed.empty());
}

TEST(PcfMediaPolicy, AComponentWithStatusRemovedHasNoRule) {
    const auto templates = pcf::media_policy::parse(config());
    ASSERT_TRUE(templates.has_value());
    auto removed = call("AUDIO");
    removed["medComponents"]["1"]["fStatus"] = "REMOVED";
    const auto decision = pcf::media_policy::decision_for(*templates, "7", removed);
    ASSERT_TRUE(decision.has_value());
    EXPECT_FALSE(decision->contains("pccRules"));
}

TEST(PcfMediaPolicy, AComponentWithNoTemplateIsSkippedAndOneWithNoFlowsRefused) {
    const auto templates = pcf::media_policy::parse(config());
    ASSERT_TRUE(templates.has_value());
    const auto video = pcf::media_policy::decision_for(*templates, "7", call("VIDEO"));
    ASSERT_TRUE(video.has_value());
    EXPECT_FALSE(video->contains("pccRules"));
    auto no_flows = call("AUDIO");
    no_flows["medComponents"]["1"].erase("medSubComps");
    EXPECT_FALSE(pcf::media_policy::decision_for(*templates, "7", no_flows).has_value());
}

TEST(PcfMediaPolicy, BadTemplatesAreRefusedAndNoneMeansNoRules) {
    EXPECT_TRUE(pcf::media_policy::parse(json::object())->empty());
    EXPECT_FALSE(
        pcf::media_policy::parse(json{{"media_component_policies", json::object()}}).has_value());
    EXPECT_FALSE(pcf::media_policy::parse(
                     json::parse(R"({"media_component_policies": [{"medType": "AUDIO"}]})"))
                     .has_value());
    auto twice = config();
    twice["media_component_policies"].push_back(twice["media_component_policies"][0]);
    EXPECT_FALSE(pcf::media_policy::parse(twice).has_value());
}

TEST(PcfMediaPolicy, AnUplinkWrittenFilterIsFlippedToTheDownlinkForm) {
    EXPECT_EQ(pcf::media_policy::normalize_flow_description(
                  "permit in 17 from 10.45.0.7 50000-50001 to 192.0.2.10 49000", "10.45.0.7"),
              "permit out 17 from 192.0.2.10 49000 to assigned 50000-50001");
    EXPECT_EQ(pcf::media_policy::normalize_flow_description("permit out 17 from 10.45.0.7 to any",
                                                            "10.45.0.7"),
              "permit out 17 from any to assigned");
}

TEST(PcfMediaPolicy, TheDirectionWordDecidesWhenBothEndsHaveOneAddress) {
    EXPECT_EQ(pcf::media_policy::normalize_flow_description(
                  "permit out 17 from 127.0.0.1 to 127.0.0.1 50000", "127.0.0.1"),
              "permit out 17 from 127.0.0.1 to assigned 50000");
    EXPECT_EQ(pcf::media_policy::normalize_flow_description(
                  "permit in 17 from 127.0.0.1 to 127.0.0.1 52000", "127.0.0.1"),
              "permit out 17 from 127.0.0.1 52000 to assigned");
}

TEST(PcfMediaPolicy, OnlyTheUeEndIsRewritten) {
    EXPECT_EQ(pcf::media_policy::normalize_flow_description(
                  "permit out 17 from 192.0.2.10 to 10.45.0.70", "10.45.0.7"),
              "permit out 17 from 192.0.2.10 to 10.45.0.70");
    EXPECT_EQ(pcf::media_policy::normalize_flow_description("permit out 17 from any to assigned",
                                                            "10.45.0.7"),
              "permit out 17 from any to assigned");
}

TEST(PcfMediaPolicy, TheCheckedInConfigParses) {
    std::ifstream in(std::string(PCF_CONFIG_FIXTURE_PATH));
    ASSERT_TRUE(in.good());
    const auto templates = pcf::media_policy::parse(json::parse(in));
    ASSERT_TRUE(templates.has_value()) << templates.error();
    EXPECT_TRUE(templates->contains("AUDIO"));
}
