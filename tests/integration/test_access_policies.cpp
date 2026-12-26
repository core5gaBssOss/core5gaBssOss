// ADR-0917, N43: which RFSP index follows from a UE's sessions (PCF) and which sessions the PCF of
// the UE hears of (AMF). TS 23.502 4.16.14.2, TS 29.507, TS 29.514 4.2.5.22.
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <thread>

#include "../../nfs/amf/src/am_policy.hpp"
#include "../../nfs/pcf/src/access_policies.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {

const json kSlice{{"sst", 1}, {"sd", "00000A"}};
const json kConfig{{"access_policies",
                    {{"default_rfsp", 1},
                     {"sessions",
                      json::array({{{"dnn", "games"}, {"snssai", kSlice}, {"rfsp", 9}},
                                   {{"dnn", "internet"}, {"snssai", kSlice}, {"rfsp", 4}}})}}}};
const std::string kRoot = "https://pcf/npcf-callback/am-policies";

json event(const std::string& status, const std::string& address, const std::string& dnn = {}) {
    json out{{"evNotif", {{"event", "PDU_SESSION_STATUS"}}},
             {"supi", "imsi-999700000000001"},
             {"ueIpv4", address},
             {"status", status}};
    if (!dnn.empty()) {
        out["dnn"] = dnn;
        out["snssai"] = {{"sst", 1}, {"sd", "00000a"}};
    }
    return out;
}

class PcfAccessPolicies : public ::testing::Test {
protected:
    std::optional<int> after(const json& notification) {
        std::optional<pcf::AccessPolicies::Change> change;
        EXPECT_TRUE(policies.session_event("1", notification, change));
        if (!change.has_value()) {
            return std::nullopt;
        }
        EXPECT_EQ(change->notification_uri, "https://amf/notify");
        return change->rfsp;
    }
    pcf::AccessPolicies policies{pcf::parse_access_policies(kConfig), kRoot};
};

} // namespace

TEST_F(PcfAccessPolicies, TheFirstRuleWithASessionCounts) {
    policies.add("1", "https://amf/notify");
    EXPECT_EQ(after(event("ESTABLISHED", "10.0.0.1", "internet")), 4);
    EXPECT_EQ(after(event("ESTABLISHED", "10.0.0.1", "internet")), std::nullopt) << "said twice";
    EXPECT_EQ(after(event("ESTABLISHED", "10.0.0.2", "ims")), std::nullopt);
    EXPECT_EQ(after(event("ESTABLISHED", "10.0.0.3", "games")), 9);
    EXPECT_EQ(after(event("TERMINATED", "10.0.0.1")), std::nullopt);
    EXPECT_EQ(after(event("TERMINATED", "10.0.0.3")), 1);
}

TEST_F(PcfAccessPolicies, TheSubscribedIndexStandsForTheDefault) {
    policies.add("1", "https://amf/notify", 200);
    EXPECT_EQ(after(event("ESTABLISHED", "10.0.0.1", "internet")), 4);
    EXPECT_EQ(after(event("TERMINATED", "10.0.0.1")), 200);
}

TEST_F(PcfAccessPolicies, ANewAmfGetsTheChange) {
    policies.add("1", "https://old-amf/notify");
    policies.set_notification_uri("1", "https://amf/notify");
    EXPECT_EQ(after(event("ESTABLISHED", "10.0.0.1", "internet")), 4);
}

TEST_F(PcfAccessPolicies, AnEndedAssociationIsUnknown) {
    policies.add("1", "https://amf/notify");
    policies.remove("1");
    std::optional<pcf::AccessPolicies::Change> change;
    EXPECT_FALSE(policies.session_event("1", event("ESTABLISHED", "10.0.0.1", "internet"), change));
    EXPECT_FALSE(change.has_value());
}

TEST_F(PcfAccessPolicies, TheAmfIsAskedForTheSessionsOfTheRules) {
    json association = json::object();
    policies.ask_for_sessions("1", association);
    EXPECT_EQ(association.at("pcfUeInfo"), (json{{"callbackUri", kRoot + "/1"}}));
    ASSERT_EQ(association.at("matchPdus").size(), 2U);
    EXPECT_EQ(association.at("matchPdus")[0].at("dnn"), "games");

    association = json::object();
    pcf::AccessPolicies(pcf::parse_access_policies(json::object()), kRoot)
        .ask_for_sessions("1", association);
    EXPECT_TRUE(association.empty()) << "nothing depends on sessions";
}

TEST(PcfAccessPolicySettings, WhatCannotBeUsedIsRefused) {
    auto config = kConfig;
    config["access_policies"].erase("default_rfsp");
    EXPECT_ANY_THROW(pcf::parse_access_policies(config));
    config = kConfig;
    config["access_policies"]["sessions"][0]["rfsp"] = 257;
    EXPECT_ANY_THROW(pcf::parse_access_policies(config));
}

TEST(PcfAccessPolicySettings, FeaturesAreBitsFromTheRight) {
    EXPECT_TRUE(pcf::has_feature("200", 10));
    EXPECT_TRUE(pcf::has_feature("F00", 10));
    EXPECT_FALSE(pcf::has_feature("100", 10));
    EXPECT_FALSE(pcf::has_feature("", 10));
    EXPECT_FALSE(pcf::has_feature("zz2", 2 + 8));
}

TEST(PcfOfTheSession, SaysWhatThePcfOfTheUeAskedFor) {
    json context{{"supi", "imsi-1"},
                 {"dnn", "internet"},
                 {"sliceInfo", kSlice},
                 {"ipv4Address", "10.0.0.1"}};
    const json own{{"pcfFqdn", "pcf.example"}};
    EXPECT_FALSE(pcf::session_notification(context, true, own).has_value()) << "nobody asked";
    context["pcfUeInfo"] = {{"callbackUri", "https://pcf-ue/x"}, {"bindingInfo", "bl=nf-set"}};
    const auto start = pcf::session_notification(context, true, own);
    ASSERT_TRUE(start.has_value());
    EXPECT_EQ(start->url, "https://pcf-ue/x/pdu-session");
    EXPECT_EQ(start->headers.find("3gpp-Sbi-Routing-Binding")->second, "bl=nf-set");
    EXPECT_EQ(json::parse(start->body),
              (json{{"evNotif", {{"event", "PDU_SESSION_STATUS"}}},
                    {"supi", "imsi-1"},
                    {"status", "ESTABLISHED"},
                    {"ueIpv4", "10.0.0.1"},
                    {"pcfInfo", own},
                    {"dnn", "internet"},
                    {"snssai", kSlice}}));
    const auto end = json::parse(pcf::session_notification(context, false, own)->body);
    EXPECT_EQ(end.at("status"), "TERMINATED");
    EXPECT_FALSE(end.contains("pcfInfo"));
}

TEST(PcfNotifier, AsksAgainWithoutAnAnswerAndThenGoesOn) {
    std::atomic<int> first{0};
    std::atomic<int> second{0};
    pcf::Notifier notifier([&](const sbi_core::http2::ClientRequest& request) {
        ++(request.url == "first" ? first : second);
        return request.url != "first";
    });
    sbi_core::http2::ClientRequest request;
    request.url = "first";
    notifier.post(request);
    request.url = "second";
    notifier.post(request);
    for (int i = 0; i < 100 && second == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_EQ(first, 3);
    EXPECT_EQ(second, 1);
}

TEST(AmfAmPolicy, OnlySessionsThePcfAskedForCarryItsAddress) {
    const json info{{"callbackUri", "https://pcf-ue/x"}};
    json context{{"pcfUeInfo", info},
                 {"matchPdus", json::array({{{"dnn", "internet"}, {"snssai", kSlice}}})}};
    const json same{{"sst", 1}, {"sd", "00000a"}};
    EXPECT_EQ(amf::pcf_to_tell_of(context, "Internet", same), info);
    EXPECT_EQ(amf::pcf_to_tell_of(context, "internet.mnc070.mcc999.gprs", same), info);
    EXPECT_TRUE(amf::pcf_to_tell_of(context, "internet2", same).is_null());
    EXPECT_TRUE(amf::pcf_to_tell_of(context, "internet", json{{"sst", 1}}).is_null());
    context.erase("pcfUeInfo");
    EXPECT_TRUE(amf::pcf_to_tell_of(context, "internet", same).is_null());
}

TEST(AmfAmPolicy, AnUpdateChangesWhatItNamesAndNullRemovesIt) {
    json context{{"rfsp", 3}, {"ueAmbr", {{"uplink", "1 Gbps"}, {"downlink", "1 Gbps"}}}};
    EXPECT_TRUE(amf::take_policy_update(context, {{"resourceUri", "x"}, {"rfsp", 7}}));
    EXPECT_EQ(amf::rfsp_of(context), 7);
    EXPECT_FALSE(amf::take_policy_update(context, {{"resourceUri", "x"}, {"rfsp", 7}}));
    EXPECT_FALSE(amf::take_policy_update(context, {{"resourceUri", "x"}, {"ueAmbr", nullptr}}));
    EXPECT_FALSE(context.contains("ueAmbr"));
    EXPECT_TRUE(amf::take_policy_update(context, {{"resourceUri", "x"}, {"rfsp", nullptr}}));
    EXPECT_EQ(amf::rfsp_of(context), std::nullopt);
}
