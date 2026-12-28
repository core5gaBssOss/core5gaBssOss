// ADR-0745 phase 1: PCC rules per DNN from PCF configuration, added to the SmPolicyDecision of
// Npcf_SMPolicyControl_Create (TS 29.512 4.2.2) for that DNN.

#include <fstream>

#include "dnn_policy.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json voice_entry() {
    return json::parse(R"({
      "dnn": "ims",
      "smPolicyDecision": {
        "pccRules": {"ims-voice-media": {
          "pccRuleId": "ims-voice-media", "precedence": 10,
          "flowInfos": [{"flowDescription": "permit out 17 from any 5004 to assigned",
                         "flowDirection": "BIDIRECTIONAL"}],
          "refQosData": ["qos-voice"], "refChgData": ["chg-voice"]}},
        "qosDecs": {"qos-voice": {"qosId": "qos-voice", "5qi": 1,
                                  "gbrUl": "128 Kbps", "gbrDl": "128 Kbps"}},
        "chgDecs": {"chg-voice": {"chgId": "chg-voice", "ratingGroup": 2}}
      }})");
}

json config_with(const json& entry) {
    return json{{"dnn_policy_decisions", json::array({entry})}};
}

} // namespace

TEST(PcfDnnPolicy, TheVoiceRuleAndItsDecisionsReachTheImsDecisionOnly) {
    const auto d = pcf::dnn_policy::parse(config_with(voice_entry()));
    ASSERT_TRUE(d.has_value()) << d.error();
    sbi_gen::SmPolicyDecision ims{};
    pcf::dnn_policy::apply(*d, "ims", ims);
    // Round-trip through the generated types: what the SMF will parse.
    const auto wire = json(ims).get<sbi_gen::SmPolicyDecision>();
    ASSERT_TRUE(wire.pccRules.has_value());
    const auto rule = wire.pccRules->at("ims-voice-media").get<sbi_gen::PccRule>();
    ASSERT_TRUE(rule.flowInfos.has_value());
    EXPECT_EQ(rule.refChgData, std::vector<std::string>{"chg-voice"});
    const auto qos = wire.qosDecs->at("qos-voice").get<sbi_gen::QosData>();
    EXPECT_EQ(json(qos).at("5qi"), 1);
    const auto chg = wire.chgDecs->at("chg-voice").get<sbi_gen::ChargingData>();
    EXPECT_EQ(chg.ratingGroup, std::optional<sbi_gen::Uint32>(2));

    sbi_gen::SmPolicyDecision internet{};
    pcf::dnn_policy::apply(*d, "internet", internet);
    EXPECT_FALSE(internet.pccRules.has_value());
    EXPECT_FALSE(internet.chgDecs.has_value());
}

// ADR-0878: where the traffic of a rule leaves (TS 29.512 TrafficControlData, routeToLocs).
TEST(PcfDnnPolicy, ARuleCanNameWhereItsTrafficLeaves) {
    auto entry = voice_entry();
    auto& fragment = entry["smPolicyDecision"];
    fragment["pccRules"]["ims-voice-media"]["refTcData"] = {"tc-near"};
    EXPECT_FALSE(pcf::dnn_policy::parse(config_with(entry)).has_value())
        << "the rule names a decision that is not there";
    fragment["traffContDecs"]["tc-near"] = json::parse(
        R"({"tcId": "tc-near", "routeToLocs": [{"dnai": "site-1", "routeProfId": "n6"}]})");
    const auto d = pcf::dnn_policy::parse(config_with(entry));
    ASSERT_TRUE(d.has_value()) << d.error();
    sbi_gen::SmPolicyDecision ims{};
    pcf::dnn_policy::apply(*d, "ims", ims);
    const json wire = ims;
    EXPECT_EQ(wire.at("traffContDecs").at("tc-near").at("routeToLocs").at(0).at("dnai"), "site-1");
    EXPECT_EQ(wire.at("pccRules").at("ims-voice-media").at("refTcData"), json({"tc-near"}));
}

TEST(PcfDnnPolicy, AbsentConfigurationGivesNoRules) {
    const auto d = pcf::dnn_policy::parse(json::object());
    ASSERT_TRUE(d.has_value());
    EXPECT_TRUE(d->empty());
}

TEST(PcfDnnPolicy, BadConfigurationIsRefusedWithAReason) {
    auto dangling = voice_entry();
    dangling["smPolicyDecision"]["pccRules"]["ims-voice-media"]["refChgData"] = {"chg-missing"};
    auto key_mismatch = voice_entry();
    key_mismatch["smPolicyDecision"]["qosDecs"]["qos-voice"]["qosId"] = "other";
    auto unread_key = voice_entry();
    unread_key["smPolicyDecision"]["sessRules"] = json::object();
    auto no_rules = voice_entry();
    no_rules["smPolicyDecision"].erase("pccRules");
    auto not_a_rule = voice_entry();
    not_a_rule["smPolicyDecision"]["pccRules"]["ims-voice-media"]["precedence"] = "high";
    for (const auto& bad : {dangling, key_mismatch, unread_key, no_rules, not_a_rule}) {
        const auto d = pcf::dnn_policy::parse(config_with(bad));
        EXPECT_FALSE(d.has_value()) << bad.dump();
    }
    const auto twice = pcf::dnn_policy::parse(
        json{{"dnn_policy_decisions", json::array({voice_entry(), voice_entry()})}});
    EXPECT_FALSE(twice.has_value());
}

TEST(PcfDnnPolicy, TheShippedPcfConfigurationParses) {
    std::ifstream in(std::string(PCF_CONFIG_FIXTURE_PATH));
    ASSERT_TRUE(in.good());
    const auto d = pcf::dnn_policy::parse(json::parse(in));
    ASSERT_TRUE(d.has_value()) << d.error();
    ASSERT_EQ(d->count("ims"), 1u);
}

TEST(PcfDnnPolicy, TheSessionLimitWithoutASubscribedOneIsASetting) {
    const auto shipped = pcf::dnn_policy::default_session_ambr(json::object());
    ASSERT_TRUE(shipped.has_value());
    EXPECT_EQ(shipped->uplink, "1 Gbps");
    EXPECT_EQ(shipped->downlink, "1 Gbps");
    const auto set = pcf::dnn_policy::default_session_ambr(
        {{"default_session_ambr", {{"uplink", "2.5 Gbps"}, {"downlink", "100 Mbps"}}}});
    ASSERT_TRUE(set.has_value()) << set.error();
    EXPECT_EQ(set->uplink, "2.5 Gbps");
    EXPECT_EQ(set->downlink, "100 Mbps");
    for (const char* bad : {R"("1 Gbps")",
                            R"({"uplink": "1 Gbps"})",
                            R"({"uplink": "1 Gbps", "downlink": 5})",
                            R"({"uplink": "1 Gbps", "downlink": "0.0 Gbps"})",
                            R"({"uplink": "1Gbps", "downlink": "1 Gbps"})",
                            R"({"uplink": "1 Gbps", "downlink": "1 Gbps", "up": "1 Gbps"})"}) {
        EXPECT_FALSE(
            pcf::dnn_policy::default_session_ambr({{"default_session_ambr", json::parse(bad)}})
                .has_value())
            << bad;
    }
}
