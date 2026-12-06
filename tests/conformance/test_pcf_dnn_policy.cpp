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
