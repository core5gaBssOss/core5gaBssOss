// ADR-0901: a Nudm_EE subscription to the PDU session status, as the UDM forwards it to an SMF.

#include "../../nfs/udm/src/session_events.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

TEST(UdmSessionEvents, TheSmfGetsTheAddressOfTheConsumer) {
    const json subscription{
        {"callbackReference", "https://nef/notify"},
        {"monitoringConfigurations",
         {{"0",
           {{"eventType", "PDN_CONNECTIVITY_STATUS"},
            {"pduSessionStatusCfg", {{"dnn", "internet"}}}}}}},
        {"reportingOptions", {{"maxNumOfReports", 2}, {"expiry", "2027-01-01T00:00:00Z"}}}};
    const auto out = udm::smf_subscription(subscription, "imsi-999700000000001", "udm-1");
    ASSERT_TRUE(out.has_value());
    EXPECT_EQ(
        *out,
        (json{{"supi", "imsi-999700000000001"},
              {"nfId", "udm-1"},
              {"notifId", "0"},
              {"notifUri", "https://nef/notify"},
              {"eventSubs", json::array({{{"event", "PDU_SES_EST"}}, {{"event", "PDU_SES_REL"}}})},
              {"dnn", "internet"},
              {"maxReportNbr", 2},
              {"expiry", "2027-01-01T00:00:00Z"}}));
}

TEST(UdmSessionEvents, OtherEventsStayAtTheUdm) {
    EXPECT_FALSE(udm::smf_subscription(
                     {{"callbackReference", "https://nef/notify"},
                      {"monitoringConfigurations", {{"0", {{"eventType", "ROAMING_STATUS"}}}}}},
                     "imsi-999700000000001",
                     "udm-1")
                     .has_value());
}

} // namespace
