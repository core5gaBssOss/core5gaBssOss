// nfs/smsf SMS subscription and access-type decisions (ADR-0845): TS 23.502 4.13.3.1 step 7a,
// 4.13.3.3 steps 3-5, TS 29.540 5.2.2.2.2 / 5.2.2.3.3, SmsManagementSubscriptionData.

#include <chrono>

#include "../../nfs/smsf/src/sms_procedures.hpp"
#include "../../nfs/smsf/src/sms_subscription.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
using V = std::vector<std::string>;

TEST(SmsfSubscription, AccessPlan) {
    const json one{{"accessType", "3GPP_ACCESS"}};
    const json both{{"accessType", "3GPP_ACCESS"}, {"additionalAccessType", "NON_3GPP_ACCESS"}};
    const json swapped{{"accessType", "NON_3GPP_ACCESS"}, {"additionalAccessType", "3GPP_ACCESS"}};
    const json same{{"accessType", "3GPP_ACCESS"}, {"additionalAccessType", "3GPP_ACCESS"}};

    auto p = smsf::plan_access(std::nullopt, both);
    EXPECT_EQ(p.to_register, (V{"3GPP_ACCESS", "NON_3GPP_ACCESS"}));
    EXPECT_EQ(p.to_deregister, V{});
    p = smsf::plan_access(std::make_optional(one), both);
    EXPECT_EQ(p.to_register, V{"NON_3GPP_ACCESS"});
    EXPECT_EQ(p.to_deregister, V{});
    p = smsf::plan_access(std::make_optional(both), one);
    EXPECT_EQ(p.to_register, V{});
    EXPECT_EQ(p.to_deregister, V{"NON_3GPP_ACCESS"});
    p = smsf::plan_access(std::make_optional(both), swapped);
    EXPECT_EQ(p.to_register, V{});
    EXPECT_EQ(p.to_deregister, V{});
    EXPECT_EQ(smsf::plan_access(std::nullopt, same).to_register, V{"3GPP_ACCESS"});
}

TEST(SmsfSubscription, Authorization) {
    // An absent attribute restricts nothing (sms_subscription.hpp says where that is lenient).
    auto a = smsf::authorize_sms(json::object());
    EXPECT_TRUE(a.mt_allowed);
    EXPECT_FALSE(a.mo_refusal_rp_cause.has_value());
    a = smsf::authorize_sms({{"mtSmsSubscribed", false}});
    EXPECT_FALSE(a.mt_allowed);
    EXPECT_TRUE(a.service_allowed()) << "MO is still allowed";
    a = smsf::authorize_sms({{"mtSmsSubscribed", true}, {"mtSmsBarringAll", true}});
    EXPECT_FALSE(a.mt_allowed);
    EXPECT_EQ(smsf::authorize_sms({{"moSmsSubscribed", false}}).mo_refusal_rp_cause, 50);
    EXPECT_EQ(smsf::authorize_sms({{"moSmsBarringAll", true}}).mo_refusal_rp_cause, 8);
    EXPECT_FALSE(smsf::authorize_sms({{"moSmsSubscribed", false}, {"mtSmsBarringAll", true}})
                     .service_allowed());
}

TEST(SmsfSubscription, RefusedMoSmsGoesNowhere) {
    sms_core::RpMessage rp;
    rp.mti = sms_core::RpMti::DataMsToNetwork;
    rp.message_reference = 0x2A;
    rp.destination_address = {0x91, 0x44, 0x77, 0x58, 0x10, 0x06, 0x50};
    rp.user_data =
        sms_core::Bytes{0x11, 0x00, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00, 0x00,
                        0xAA, 0x0A, 0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};
    sms_core::CpMessage cp;
    cp.rpdu = sms_core::encode_rp(rp);
    smsf::MoSmsPolicy policy;
    policy.forward_to_iwmsc = true;
    policy.refuse_mo_rp_cause = 50;
    const auto out =
        smsf::process_uplink_sms(sms_core::encode_cp(cp), policy, std::chrono::system_clock::now());
    ASSERT_TRUE(out.has_value()) << out.error();
    EXPECT_FALSE(out->forward);
    ASSERT_EQ(out->downlink.size(), 2u); // CP-ACK, RP-ERROR
    ASSERT_TRUE(out->rp_reply.has_value());
    EXPECT_EQ(out->rp_reply->mti, sms_core::RpMti::ErrorNetworkToMs);
    EXPECT_EQ(out->rp_reply->cause, 50);
    EXPECT_EQ(out->rp_reply->message_reference, 0x2A);
}
