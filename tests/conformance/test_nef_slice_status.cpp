// ADR-0898: the AF's MonitoringEvent subscription as a Nnsacf_SliceEventExposure one.

#include "slice_status.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace ss = nef::slice_status;

sbi_gen::MonitoringEventSubscription af(const json& more) {
    json out{{"notificationDestination", "https://af/notify"},
             {"monitoringType", "NUM_OF_ESTD_PDU_SESSIONS"},
             {"snssai", {{"sst", 1}, {"sd", "000001"}}}};
    out.update(more);
    return out.get<sbi_gen::MonitoringEventSubscription>();
}

TEST(NefSliceStatusMapping, TheNsacfIsAskedForWhatTheAfWants) {
    const auto request = ss::at_nsacf(af({{"tgtNsThreshold", {{"percValueNumPduSess", 80}}},
                                          {"maximumNumberOfReports", 3},
                                          {"monitorExpireTime", "2027-01-01T00:00:00Z"}}),
                                      {},
                                      "00000000-0000-4000-8000-000000000001",
                                      "https://nef/callback");
    ASSERT_TRUE(request.has_value()) << request.error().reason;
    const json body = *request;
    EXPECT_EQ(body.at("event").at("eventType"), "NUM_OF_ESTD_PDU_SESSIONS");
    EXPECT_EQ(body.at("event").at("eventTrigger"), "THRESHOLD");
    EXPECT_EQ(body.at("event").at("notifThreshold").at("percValueNumPduSess"), 80);
    EXPECT_EQ(body.at("event").at("eventFilter"), json::array({{{"sst", 1}, {"sd", "000001"}}}));
    EXPECT_EQ(body.at("eventNotifyUri"), "https://nef/callback");
    EXPECT_EQ(body.at("maxReports"), 3);
    EXPECT_EQ(body.at("expiry"), "2027-01-01T00:00:00Z");
}

TEST(NefSliceStatusMapping, OnlyOneReportWithImmediateReportingIsOneTime) {
    EXPECT_TRUE(ss::is_one_time(af({{"maximumNumberOfReports", 1}, {"immediateRep", true}})));
    EXPECT_FALSE(ss::is_one_time(af({{"maximumNumberOfReports", 1}})));
    EXPECT_FALSE(ss::is_one_time(af({{"maximumNumberOfReports", 2}, {"immediateRep", true}})));
    EXPECT_FALSE(ss::is_slice_status(af({{"monitoringType", "LOCATION_REPORTING"}})));
}

TEST(NefSliceStatusMapping, ASliceWithoutAMaximumIsReportedAsANumber) {
    const auto item =
        json{{"eventType", "NUM_OF_ESTD_PDU_SESSIONS"},
             {"eventState", {{"active", true}}},
             {"timeStamp", "2026-12-25T20:00:00Z"},
             {"eventFilter", {{"sst", 1}}},
             {"sliceStautsInfo", {{"reachedNumPduSess", {{"numericValNumPduSess", 7}}}}}}
            .get<sbi_gen::SACEventReportItem>();
    const json report = ss::af_report(item, af({{"nsRepFormat", "PERCENTAGE"}}));
    EXPECT_EQ(report.at("nSStatusInfo").at("reachedNumPduSess").at("numericValNumPduSess"), 7);
    EXPECT_EQ(report.at("eventTime"), "2026-12-25T20:00:00Z");
}

TEST(NefSliceStatusMapping, AWrongServiceTableIsRefused) {
    EXPECT_TRUE(ss::parse_af_services({{"game", {{"sst", 2}}}}).has_value());
    EXPECT_FALSE(ss::parse_af_services({{"game", "2"}}).has_value());
    EXPECT_FALSE(ss::parse_af_services(json::array()).has_value());
}

} // namespace
