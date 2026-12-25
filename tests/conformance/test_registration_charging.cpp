// ADR-0895, N41 and N42: whom the AMF tells of a registration (TS 32.256 5.2.2.5.2), what it says
// (tables 6.1.1.2.1 and 6.2.1.2.1), and the operator's setting.

#include "registration_charging.hpp"

#include <gtest/gtest.h>

namespace {

using amf::Roamer;
using nlohmann::json;

const amf::AmfIdentity kAmf{.instance_id = "00000000-0000-4000-8000-000000000895",
                            .mcc = "999",
                            .mnc = "70",
                            .region_id = 0x12,
                            .set_id = 0x3FF,
                            .pointer = 0x01};

amf::RegistrationChargingSettings settings(const json& changes = json::object()) {
    json setting{{"enabled", true}, {"chf_base_url", "https://chf"}};
    setting.merge_patch(changes);
    const auto parsed = amf::parse_registration_charging(setting);
    EXPECT_TRUE(parsed.has_value()) << parsed.error();
    return parsed.value_or(amf::RegistrationChargingSettings{});
}

} // namespace

TEST(RegistrationCharging, ASubscriberOfThisNetworkIsReportedToItsChfOnly) {
    const auto partners = settings({{"home_chf_base_urls", {{"001-01", "https://partner"}}}});
    for (const char* supi : {"imsi-999700000000001", "nai-user@example.com"}) {
        const auto targets = amf::charging_targets(partners, kAmf, supi);
        ASSERT_EQ(targets.size(), 1U) << supi;
        EXPECT_EQ(targets[0].chf_base_url, "https://chf");
        EXPECT_EQ(targets[0].roamer, Roamer::No);
    }
}

TEST(RegistrationCharging, ARoamerIsReportedToTheVisitedAndTheHomeChf) {
    const auto partners = settings(
        {{"home_chf_base_urls", {{"001-01", "https://partner"}, {"001-012", "https://other"}}}});
    auto targets = amf::charging_targets(partners, kAmf, "imsi-001015000000001");
    ASSERT_EQ(targets.size(), 2U);
    EXPECT_EQ(targets[0].chf_base_url, "https://chf");
    EXPECT_EQ(targets[0].roamer, Roamer::In);
    EXPECT_EQ(targets[1].chf_base_url, "https://partner");
    EXPECT_EQ(targets[1].roamer, Roamer::Out);
    EXPECT_EQ(amf::charging_targets(partners, kAmf, "imsi-001012000000001").at(1).chf_base_url,
              "https://other");
    // Of a network without an entry only the visited one hears.
    targets = amf::charging_targets(partners, kAmf, "imsi-262010000000001");
    ASSERT_EQ(targets.size(), 1U);
    EXPECT_EQ(targets[0].roamer, Roamer::In);
}

TEST(RegistrationCharging, TheRequestCarriesWhatTheAmfKnows) {
    amf::RegistrationEvent event;
    event.message_type = "INITIAL";
    event.supi = "imsi-001015000000001";
    event.pei = "imeisv-4370816125816151";
    event.rat_type = "NR";
    event.sms_allowed = true;
    event.allowed_nssai = json::array({{{"sst", 1}, {"sd", "000001"}}});
    event.ran_node_id = amf::gnb_node_id("001", "01", {0x00, 0x00, 0xCC}, 22);
    event.amf_ue_ngap_id = 7;
    event.ran_ue_ngap_id = 9;
    const auto body = amf::charging_request(event, kAmf, Roamer::In);
    EXPECT_EQ(body.at("subscriberIdentifier"), "imsi-001015000000001");
    EXPECT_EQ(body.at("oneTimeEvent"), true);
    EXPECT_EQ(body.at("oneTimeEventType"), "PEC");
    EXPECT_EQ(body.at("aMFId"), "12ffc1"); // region 0x12, set 0x3FF, pointer 1
    EXPECT_FALSE(body.contains("multipleUnitUsage"));
    const auto& info = body.at("registrationChargingInformation");
    EXPECT_EQ(info.at("userInformation"),
              (json{{"servedPEI", "imeisv-4370816125816151"}, {"roamerInOut", "IN_BOUND"}}));
    EXPECT_EQ(info.at("ranNodeId").at("gNbId"), (json{{"bitLength", 22}, {"gNBValue", "000033"}}));
    EXPECT_EQ(info.at("smsIndication"), "SMS_SUPPORTED");
    EXPECT_EQ(info.at("amfUeNgapId"), 7);
    EXPECT_EQ(info.at("ranUeNgapId"), 9);
    EXPECT_FALSE(info.contains("userLocationinfo"));
    EXPECT_FALSE(info.contains("requestedNSSAI"));
    EXPECT_FALSE(amf::charging_request(event, kAmf, Roamer::No)
                     .at("registrationChargingInformation")
                     .at("userInformation")
                     .contains("roamerInOut"));
}

TEST(RegistrationCharging, AWrongSettingIsRefused) {
    EXPECT_FALSE(settings({{"charge", {"INITIAL"}}}).charge.contains("PERIODIC"));
    EXPECT_FALSE(amf::parse_registration_charging(json::object())->enabled);
    for (const json& wrong : {json::parse(R"({"enabled":true})"),
                              json::parse(R"({"charge":["SOMETIMES"]})"),
                              json::parse(R"({"workers":0})"),
                              json::parse(R"({"workers":"two"})"),
                              json::parse(R"({"unknown":1})"),
                              json::parse(R"({"home_chf_base_urls":{"00101":"https://x"}})"),
                              json::parse(R"({"home_chf_base_urls":{"001-01":"x"}})")}) {
        EXPECT_FALSE(amf::parse_registration_charging(wrong).has_value()) << wrong;
    }
}
