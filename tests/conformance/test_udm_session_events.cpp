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

// ADR-1064: where the phone is, as the UDM asks an AMF for it.
TEST(UdmSessionEvents, TheAmfGetsTheAddressOfTheConsumerForTheLocation) {
    json subscription{{"callbackReference", "https://nef/notify"},
                      {"monitoringConfigurations",
                       {{"7", {{"eventType", "LOCATION_REPORTING"}, {"immediateFlag", true}}}}},
                      {"reportingOptions", {{"maxNumOfReports", 1}}}};
    const auto once = udm::amf_subscription(subscription, "imsi-999700000000001", "udm-1");
    ASSERT_TRUE(once.has_value());
    EXPECT_EQ(*once,
              (json{{"subscription",
                     {{"eventList",
                       json::array({{{"type", "LOCATION_REPORT"}, {"immediateFlag", true}}})},
                      {"eventNotifyUri", "https://nef/notify"},
                      {"notifyCorrelationId", "7"},
                      {"nfId", "udm-1"},
                      {"supi", "imsi-999700000000001"},
                      {"options", {{"trigger", "ONE_TIME"}}}}}}));
    subscription["reportingOptions"]["maxNumOfReports"] = 5;
    EXPECT_EQ((*udm::amf_subscription(subscription, "x", "udm-1"))["subscription"]["options"],
              (json{{"trigger", "CONTINUOUS"}, {"maxReports", 5}}));
    EXPECT_FALSE(udm::smf_subscription(subscription, "x", "udm-1").has_value());

    const json place{{"nrLocation", {{"tai", {{"tac", "000001"}}}}}};
    const json answer{{"reportList",
                       {{{"type", "LOCATION_REPORT"},
                         {"timeStamp", "2027-01-01T00:00:00Z"},
                         {"location", place}}}}};
    EXPECT_EQ(udm::location_reports(subscription, answer),
              json::array({{{"referenceId", 7},
                            {"eventType", "LOCATION_REPORTING"},
                            {"timeStamp", "2027-01-01T00:00:00Z"},
                            {"report", {{"location", place}}}}}));
    EXPECT_TRUE(udm::location_reports(subscription, json::object()).empty());
}

} // namespace
