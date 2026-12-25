// ADR-0896, N8: what the AMF tells the UDM (TS 29.503 6.2.6.2.2, 6.2.6.2.3), what a refusal means
// for the UE (TS 29.524 table 4.4.2.1-1), what a notice of the UDM asks for (TS 23.502 4.2.2.2.2
// step 14d, 4.2.2.3.3), and the operator's settings on both sides.

#include "../../nfs/udm/src/deregistration_notice.hpp"
#include "nas_codec.hpp"
#include "udm_registration.hpp"

#include <gtest/gtest.h>

namespace {

using amf::Access;
using nlohmann::json;

amf::UdmRegistrationRequest request(Access access) {
    return {.supi = "imsi-999700000000001",
            .access = access,
            .rat_type = access == Access::NonThreeGpp ? "TRUSTED_WLAN" : "",
            .pei = "imeisv-4370816125816151",
            .dereg_callback_uri = "https://amf/namf-callback/v1/deregistration/imsi-1/id",
            .amf_instance_id = "00000000-0000-4000-8000-000000000896",
            .guami = amf::guami_json("999", "70", 0xCA, 0x3F8, 0x01),
            .ims_voice_over_ps = true};
}

} // namespace

TEST(UdmRegistration, TheAmfIdHasRegionSetAndPointer) {
    // TS 23.003 2.10.1: 8, 10 and 6 bits.
    EXPECT_EQ(amf::guami_json("999", "70", 0xCA, 0x3F8, 0x01),
              (json{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"amfId", "cafe01"}}));
    EXPECT_EQ(amf::guami_json("001", "001", 0, 0, 0x3F).at("amfId"), "00003f");
}

TEST(UdmRegistration, TheBodyOfEachAccess) {
    EXPECT_EQ(amf::udm_registration_body(request(Access::ThreeGpp)),
              json::parse(R"({"amfInstanceId":"00000000-0000-4000-8000-000000000896",
        "deregCallbackUri":"https://amf/namf-callback/v1/deregistration/imsi-1/id",
        "guami":{"plmnId":{"mcc":"999","mnc":"70"},"amfId":"cafe01"},"ratType":"NR",
        "pei":"imeisv-4370816125816151","initialRegistrationInd":true,
        "imsVoPs":"HOMOGENEOUS_SUPPORT"})"));
    EXPECT_EQ(amf::udm_registration_body(request(Access::NonThreeGpp)),
              json::parse(R"({"amfInstanceId":"00000000-0000-4000-8000-000000000896",
        "deregCallbackUri":"https://amf/namf-callback/v1/deregistration/imsi-1/id",
        "guami":{"plmnId":{"mcc":"999","mnc":"70"},"amfId":"cafe01"},"ratType":"TRUSTED_WLAN",
        "pei":"imeisv-4370816125816151","imsVoPs":"HOMOGENEOUS_NON_SUPPORT"})"));
}

TEST(UdmRegistration, ARefusalIsToldToTheUeWithTheCauseOfTheTable) {
    const auto cause = [](int status, const char* problem, Access access = Access::ThreeGpp) {
        return amf::udm_refusal_cause(status, problem, access).value_or(0);
    };
    EXPECT_EQ(cause(403, "UNKNOWN_5GS_SUBSCRIPTION"), 27);
    EXPECT_EQ(cause(403, "ACCESS_NOT_ALLOWED"), 15);
    EXPECT_EQ(cause(403, "ACCESS_NOT_ALLOWED", Access::NonThreeGpp), 72);
    EXPECT_EQ(cause(403, "RAT_NOT_ALLOWED"), 15);
    EXPECT_EQ(cause(403, "NO_PS_SUBSCRIPTION"), 7);
    EXPECT_EQ(cause(403, "ROAMING_NOT_ALLOWED"), 13);
    EXPECT_EQ(cause(404, "CONTEXT_NOT_FOUND"), 9);
    EXPECT_EQ(cause(404, "USER_NOT_FOUND"), 3);
    EXPECT_EQ(cause(422, "UNPROCESSABLE_REQUEST"), 111);
    // The UDM is in trouble, the subscriber is not.
    EXPECT_EQ(cause(500, "SYSTEM_FAILURE"), 0);
    EXPECT_EQ(cause(503, ""), 0);
    EXPECT_EQ(cause(401, ""), 0);
}

TEST(UdmRegistration, WhatANoticeAsksFor) {
    const auto anew = amf::network_deregistration_action("UE_INITIAL_REGISTRATION");
    EXPECT_FALSE(anew.tell_ue);
    EXPECT_TRUE(anew.release_sessions);
    const auto moved = amf::network_deregistration_action("UE_REGISTRATION_AREA_CHANGE");
    EXPECT_FALSE(moved.tell_ue);
    EXPECT_FALSE(moved.release_sessions) << "the new AMF goes on with them";
    const auto withdrawn = amf::network_deregistration_action("SUBSCRIPTION_WITHDRAWN");
    EXPECT_TRUE(withdrawn.tell_ue);
    EXPECT_FALSE(withdrawn.re_register);
    EXPECT_TRUE(withdrawn.release_sessions);
    EXPECT_TRUE(amf::network_deregistration_action("REREGISTRATION_REQUIRED").re_register);
}

TEST(UdmRegistration, OnlyAnotherAmfReplacesARegistration) {
    const std::optional<json> before(std::in_place, json{{"amfInstanceId", "a"}});
    const std::optional<json> purged(std::in_place,
                                     json{{"amfInstanceId", "a"}, {"purgeFlag", true}});
    const json other{{"amfInstanceId", "b"}};
    EXPECT_EQ(udm::replaced_reason(std::nullopt, other), std::nullopt);
    EXPECT_EQ(udm::replaced_reason(before, *before), std::nullopt);
    EXPECT_EQ(udm::replaced_reason(purged, other), std::nullopt);
    EXPECT_EQ(udm::replaced_reason(before, other), "UE_REGISTRATION_AREA_CHANGE");
    EXPECT_EQ(udm::replaced_reason(before,
                                   json{{"amfInstanceId", "b"}, {"initialRegistrationInd", true}}),
              "UE_INITIAL_REGISTRATION");
}

TEST(UdmRegistration, WrongSettingsAreRefused) {
    EXPECT_FALSE(amf::parse_udm_registration(json::object())->enabled);
    const auto good = amf::parse_udm_registration(
        {{"enabled", true}, {"no_answer", "reject"}, {"timeout_ms", 50}, {"t3522_ms", 60}});
    ASSERT_TRUE(good.has_value());
    EXPECT_TRUE(good->enabled && good->reject_unanswered);
    EXPECT_EQ(good->t3522.count(), 60);
    for (const auto& wrong : {json{{"no_answer", "maybe"}},
                              json{{"t3522_ms", 0}},
                              json{{"timeout_ms", "3"}},
                              json{{"timout_ms", 3}},
                              json::array()}) {
        EXPECT_FALSE(amf::parse_udm_registration(wrong).has_value()) << wrong;
    }
    EXPECT_TRUE(udm::parse_deregistration_notice(json::object()).has_value());
    for (const auto& wrong : {json{{"attempts", 0}}, json{{"workers", 0}}, json{{"other", 1}}}) {
        EXPECT_FALSE(udm::parse_deregistration_notice(wrong).has_value()) << wrong;
    }
}

TEST(UdmRegistration, TheDeregistrationRequestOfTheNetwork) {
    // TS 24.501 8.2.14 and 9.11.3.20: access in bits 1 and 2, "re-registration required" is bit 3.
    const aka_crypto::NasIntKey knas_int{};
    const aka_crypto::NasEncKey knas_enc{};
    const auto type = [&](Access access, bool again) {
        const auto pdu =
            amf::nas::encode_deregistration_request(knas_int, knas_enc, 7, access, again);
        EXPECT_EQ(pdu.size(), 11U);
        EXPECT_EQ(pdu.at(6), 7) << "sequence number";
        // The keystream is the same each time, so the difference is that of the plain octets.
        return pdu.back();
    };
    const auto base = type(Access::ThreeGpp, false);
    EXPECT_EQ(base ^ type(Access::NonThreeGpp, false), 0b011);
    EXPECT_EQ(base ^ type(Access::ThreeGpp, true), 0b100);
}
