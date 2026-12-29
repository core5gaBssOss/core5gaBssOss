// ADR-0651: the AMF's Namf_EventExposure_Notify report builder (nfs/amf/src/event_exposure.cpp),
// checked against TS 29.518 V19.8.0 6.2.6.2.2-6.2.6.2.8 and the TS29518_Namf_EventExposure.yaml
// AmfEventNotification shape. The delivery path (NGAP registration -> POST to eventNotifyUri) is
// tested end to end in tests/integration/test_amf_ngap_handover.cpp
// (AmfNgapTestGnb.RegistrationIsNotifiedToNamfEventExposureSubscribers).

#include <nlohmann/json.hpp>

#include <chrono>

#include "event_exposure.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

constexpr const char* kSupi = "imsi-999700000000001";
constexpr const char* kAmfId = "00000000-0000-4000-8000-0000000000aa";

sbi_gen::AmfEventSubscription subscription(const json& extra) {
    json j = {{"eventList",
               json::array({json{{"type", "REGISTRATION_STATE_REPORT"}},
                            json{{"type", "LOCATION_REPORT"}}})},
              {"eventNotifyUri", "https://127.0.0.1:19996/amf-ee"},
              {"notifyCorrelationId", "corr-1"},
              {"nfId", "00000000-0000-4000-8000-0000000000bb"}};
    j.update(extra);
    return j.get<sbi_gen::AmfEventSubscription>();
}

amf::UeEvent registered(bool with_location) {
    amf::UeEvent ev;
    ev.kind = amf::UeEvent::Kind::Registered;
    ev.supi = kSupi;
    ev.at = std::chrono::system_clock::now();
    if (with_location) {
        li_core::xiri::UserLocation uli;
        li_core::xiri::NrLocation nr;
        nr.tai.plmn = {"999", "70"};
        nr.tai.tac = {0x00, 0x00, 0x01};
        nr.ncgi.plmn = {"999", "70"};
        nr.ncgi.nr_cell_id = 0x000000010;
        uli.nr = nr;
        ev.location = amf::to_sbi_user_location(uli);
    }
    return ev;
}

TEST(AmfEventExposure, RegistrationOfASubscribedUeReportsRmStateAndNrLocation) {
    bool last = false;
    const auto n = amf::build_notification(
        subscription({{"supi", kSupi}, {"options", {{"trigger", "CONTINUOUS"}}}}),
        registered(true),
        0,
        kAmfId,
        last);
    ASSERT_TRUE(n.has_value());
    EXPECT_FALSE(last);
    const json j = *n;
    EXPECT_EQ(j.at("notifyCorrelationId"), "corr-1");
    EXPECT_EQ(j.at("amfId"), kAmfId);
    ASSERT_EQ(j.at("reportList").size(), 2U);
    const auto& rm = j.at("reportList").at(0);
    EXPECT_EQ(rm.at("type"), "REGISTRATION_STATE_REPORT");
    EXPECT_EQ(rm.at("supi"), kSupi);
    EXPECT_TRUE(rm.at("state").at("active").get<bool>());
    EXPECT_EQ(rm.at("rmInfoList").at(0).at("rmState"), "REGISTERED");
    EXPECT_EQ(rm.at("rmInfoList").at(0).at("accessType"), "3GPP_ACCESS");
    EXPECT_FALSE(rm.contains("anyUe")) << "anyUe is only for bulk subscriptions";
    const auto& loc = j.at("reportList").at(1);
    EXPECT_EQ(loc.at("type"), "LOCATION_REPORT");
    const auto& nr = loc.at("location").at("nrLocation");
    EXPECT_EQ(nr.at("tai").at("plmnId").at("mcc"), "999");
    EXPECT_EQ(nr.at("tai").at("plmnId").at("mnc"), "70");
    EXPECT_EQ(nr.at("tai").at("tac"), "000001");
    EXPECT_EQ(nr.at("ncgi").at("nrCellId"), "000000010");
    EXPECT_FALSE(j.at("reportList").at(0).contains("subscriptionId"))
        << "subscriptionId is only for an AMF-change notification (Table 6.2.6.2.5-1)";
}

// ADR-0945: how many requests each UE sent, once per repPeriod.
TEST(AmfEventExposure, SignallingOfEachUeIsCountedPerPeriod) {
    using T = sbi_gen::UeSignallingType;
    const auto start = std::chrono::system_clock::now();
    const auto at = [&](int seconds) { return start + std::chrono::seconds(seconds); };
    const json event{{"type", "SIGNALLING_MEASUREMENT_UE_RELATED_REPORT"}};
    const auto one = subscription(
        {{"eventList", json::array({event})},
         {"supi", kSupi},
         {"options", {{"trigger", "PERIODIC"}, {"repPeriod", 10}, {"maxReports", 2}}}});
    amf::SignallingCounts counts;
    counts.note(kSupi, T::SERVICE_REQUEST); // nobody asked yet
    EXPECT_TRUE(counts.due({{"sub-1", one}}, kAmfId, at(0)).empty());
    counts.note(kSupi, T::SERVICE_REQUEST);
    counts.note(kSupi, T::SERVICE_REQUEST);
    counts.note(kSupi, T::SERVICE_REQUEST, /*rejected=*/true);
    counts.note("imsi-999700000000099", T::SERVICE_REQUEST);
    EXPECT_TRUE(counts.due({{"sub-1", one}}, kAmfId, at(9)).empty());

    auto told = counts.due({{"sub-1", one}}, kAmfId, at(10));
    ASSERT_EQ(told.size(), 1U);
    EXPECT_FALSE(told[0].last);
    ASSERT_EQ(told[0].notifications.size(), 1U);
    const json first = json(told[0].notifications[0]).at("reportList").at(0);
    EXPECT_EQ(first.at("state").at("remainReports"), 1);
    EXPECT_EQ(first.at("signallingMeasurementUeRelatedInfo"),
              json::parse(R"({"ueRelatedInfoList":[{"supi":"imsi-999700000000001",
                  "ueSignallingInfoList":[{"ueSignallingType":"SERVICE_REQUEST",
                                           "numOfReq":2,"numOfReqReject":1}]}]})"));

    told = counts.due({{"sub-1", one}}, kAmfId, at(20));
    ASSERT_EQ(told.size(), 1U);
    EXPECT_TRUE(told[0].last) << "maxReports";
    EXPECT_TRUE(json(told[0].notifications.at(0))
                    .at("reportList")[0]
                    .at("signallingMeasurementUeRelatedInfo")
                    .empty())
        << "none since the first report";
}

TEST(AmfEventExposure, SignallingOfManyUesIsToldInParts) {
    const json event{{"type", "SIGNALLING_MEASUREMENT_UE_RELATED_REPORT"}};
    const auto all = subscription({{"eventList", json::array({event})},
                                   {"anyUE", true},
                                   {"options", {{"trigger", "PERIODIC"}, {"repPeriod", 1}}}});
    amf::SignallingCounts counts;
    const auto start = std::chrono::system_clock::now();
    EXPECT_TRUE(counts.due({{"sub-1", all}}, kAmfId, start).empty());
    for (std::size_t i = 0; i < amf::SignallingCounts::kUes + 1; ++i) {
        counts.note("imsi-" + std::to_string(i), sbi_gen::UeSignallingType::UL_NAS_TRANSPORT);
    }
    const auto told = counts.due({{"sub-1", all}}, kAmfId, start + std::chrono::seconds(1));
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0].notifications.size(), 2U);
}

TEST(AmfEventExposure, SignallingNeedsAPeriod) {
    const auto why = [](const json& more, const json& options) {
        json event{{"type", "SIGNALLING_MEASUREMENT_UE_RELATED_REPORT"}};
        event.update(more);
        return amf::signalling_error(subscription(
            {{"eventList", json::array({event})}, {"anyUE", true}, {"options", options}}));
    };
    const json good{{"trigger", "PERIODIC"}, {"repPeriod", 60}};
    EXPECT_FALSE(why(json::object(), good).has_value());
    EXPECT_TRUE(why(json::object(), {{"trigger", "PERIODIC"}}).has_value());
    EXPECT_TRUE(why(json::object(), {{"trigger", "CONTINUOUS"}, {"repPeriod", 60}}).has_value());
    json window{{"startTime", "2026-12-27T10:00:00Z"}, {"stopTime", "2026-12-27T11:00:00Z"}};
    EXPECT_TRUE(why({{"twList", json::array({window})}}, good).has_value());
    EXPECT_FALSE(amf::signalling_error(subscription({{"supi", kSupi}})).has_value());
}

TEST(AmfEventExposure, AbsentOptionsMeansOneTimeAndEndsTheSubscription) {
    bool last = false;
    const auto n = amf::build_notification(
        subscription({{"supi", kSupi}}), registered(false), 0, kAmfId, last);
    ASSERT_TRUE(n.has_value());
    EXPECT_TRUE(last);
    const json j = *n;
    ASSERT_EQ(j.at("reportList").size(), 1U) << "no location, so no LOCATION_REPORT";
    EXPECT_FALSE(j.at("reportList").at(0).at("state").at("active").get<bool>());
}

TEST(AmfEventExposure, AnyUeSubscriptionMarksTheReportAndHonoursTheExcludeList) {
    bool last = false;
    auto n = amf::build_notification(
        subscription({{"anyUE", true}, {"options", {{"trigger", "CONTINUOUS"}}}}),
        registered(false),
        0,
        kAmfId,
        last);
    ASSERT_TRUE(n.has_value());
    EXPECT_TRUE(json(*n).at("reportList").at(0).at("anyUe").get<bool>());

    n = amf::build_notification(subscription({{"anyUE", true},
                                              {"excludeSupiList", json::array({kSupi})},
                                              {"options", {{"trigger", "CONTINUOUS"}}}}),
                                registered(false),
                                0,
                                kAmfId,
                                last);
    EXPECT_FALSE(n.has_value());
}

TEST(AmfEventExposure, OtherUeAndUnsupportedTriggersProduceNothing) {
    bool last = false;
    EXPECT_FALSE(
        amf::build_notification(
            subscription({{"supi", "imsi-999700000000099"}}), registered(true), 0, kAmfId, last)
            .has_value());
    EXPECT_FALSE(amf::build_notification(
                     subscription({{"supi", kSupi},
                                   {"options", {{"trigger", "PERIODIC"}, {"repPeriod", 60}}}}),
                     registered(true),
                     0,
                     kAmfId,
                     last)
                     .has_value());
}

TEST(AmfEventExposure, MaxReportsCountsDownAndTheLastReportIsInactive) {
    const auto sub = subscription(
        {{"supi", kSupi}, {"options", {{"trigger", "CONTINUOUS"}, {"maxReports", 2}}}});
    bool last = false;
    auto n = amf::build_notification(sub, registered(false), 0, kAmfId, last);
    ASSERT_TRUE(n.has_value());
    EXPECT_FALSE(last);
    EXPECT_EQ(json(*n).at("reportList").at(0).at("state").at("remainReports"), 1);
    n = amf::build_notification(sub, registered(false), 1, kAmfId, last);
    ASSERT_TRUE(n.has_value());
    EXPECT_TRUE(last);
    EXPECT_EQ(json(*n).at("reportList").at(0).at("state").at("remainReports"), 0);
    EXPECT_FALSE(json(*n).at("reportList").at(0).at("state").at("active").get<bool>());
}

TEST(AmfEventExposure, ExpiredSubscriptionIsReportedForRemoval) {
    bool last = false;
    const auto n = amf::build_notification(
        subscription(
            {{"supi", kSupi},
             {"options", {{"trigger", "CONTINUOUS"}, {"expiry", "2020-01-01T00:00:00Z"}}}}),
        registered(false),
        0,
        kAmfId,
        last);
    EXPECT_FALSE(n.has_value());
    EXPECT_TRUE(last);
}

TEST(AmfEventExposure, DeregistrationReportsOnlyTheRmState) {
    amf::UeEvent ev = registered(true);
    ev.kind = amf::UeEvent::Kind::Deregistered;
    bool last = false;
    const auto n = amf::build_notification(
        subscription({{"supi", kSupi}, {"options", {{"trigger", "CONTINUOUS"}}}}),
        ev,
        0,
        kAmfId,
        last);
    ASSERT_TRUE(n.has_value());
    const json j = *n;
    ASSERT_EQ(j.at("reportList").size(), 1U);
    EXPECT_EQ(j.at("reportList").at(0).at("rmInfoList").at(0).at("rmState"), "DEREGISTERED");
}

// ADR-0899, TS 29.518 5.3.1 UEs-In-Area-Report.
json area_event(const json& presence) {
    return {{"type", "UES_IN_AREA_REPORT"},
            {"immediateFlag", true},
            {"areaList", json::array({{{"presenceInfo", presence}}})}};
}
json tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}

TEST(AmfEventExposure, UesInAnAreaAreCountedByTheirLastKnownLocation) {
    amf::UeLocations locations;
    const auto count = [&](const json& presence) -> std::int64_t {
        bool done = false;
        const auto reports = amf::immediate_reports(
            subscription({{"anyUE", true}, {"eventList", json::array({area_event(presence)})}}),
            locations,
            std::chrono::system_clock::now(),
            done);
        EXPECT_TRUE(done);
        const json report = reports.at(0);
        EXPECT_FALSE(report.contains("supi")); // table 6.2.6.2.5-1 NOTE 1
        EXPECT_FALSE(report.at("state").at("active").get<bool>());
        return report.at("numberOfUes").get<std::int64_t>();
    };
    const json here{{"trackingAreaList", json::array({tai("000001")})}};
    EXPECT_EQ(count(here), 0);
    locations.note(registered(true));
    auto other = registered(true);
    other.supi = "imsi-999700000000002";
    locations.note(other);
    EXPECT_EQ(count(here), 2);
    EXPECT_EQ(count({{"trackingAreaList", json::array({tai("000002")})}}), 0);
    const json cell{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"nrCellId", "000000010"}};
    EXPECT_EQ(count({{"ncgiList", json::array({cell})}}), 2);
    // In the area by its cell and by its tracking area: still one UE each.
    EXPECT_EQ(count({{"ncgiList", json::array({cell})},
                     {"trackingAreaList", json::array({tai("000001")})}}),
              2);

    other.kind = amf::UeEvent::Kind::LocationChanged;
    other.location->nrLocation->tai.tac = "00000A";
    locations.note(other);
    EXPECT_EQ(count(here), 1);
    EXPECT_EQ(count({{"trackingAreaList", json::array({tai("00000a")})}}), 1);

    auto left = registered(false);
    left.kind = amf::UeEvent::Kind::Deregistered;
    left.access = amf::Access::NonThreeGpp;
    locations.note(left);
    EXPECT_EQ(count(here), 1) << "it is still registered over the gNB";
    left.access = amf::Access::ThreeGpp;
    locations.note(left);
    EXPECT_EQ(count(here), 0);
}

TEST(AmfEventExposure, AnAreaCountThatWouldBeWrongIsNotReported) {
    const amf::UeLocations locations;
    const auto reports = [&](const json& extra, const json& event_extra) {
        auto event = area_event({{"trackingAreaList", json::array({tai("000001")})}});
        event.update(event_extra);
        json sub{{"anyUE", true}, {"eventList", json::array({event})}};
        sub.update(extra);
        bool done = false;
        const auto out = amf::immediate_reports(
            subscription(sub), locations, std::chrono::system_clock::now(), done);
        return std::pair(out.size(), done);
    };
    EXPECT_EQ(reports(json::object(), {{"immediateFlag", false}}),
              std::pair(std::size_t{0}, false));
    EXPECT_EQ(reports(json::object(), {{"ueInAreaFilter", {{"aerialSrvDnnInd", true}}}}),
              std::pair(std::size_t{0}, false));
    EXPECT_EQ(reports({{"anyUE", false}, {"supi", kSupi}}, json::object()),
              std::pair(std::size_t{0}, false));
    EXPECT_EQ(reports({{"options", {{"trigger", "CONTINUOUS"}}}}, json::object()),
              std::pair(std::size_t{1}, false));
}

// ADR-0921, TS 29.518 table 6.2.6.3.3-1, TS 23.502 Annex D.1.
TEST(AmfEventExposure, PresenceInAnAreaIsReportedWhenItChanges) {
    constexpr const char* kOther = "imsi-999700000000002";
    amf::UeLocations locations;
    amf::AreaPresence presence;
    locations.note(registered(true));
    const auto sub = subscription(
        {{"anyUE", true},
         {"options", {{"trigger", "CONTINUOUS"}}},
         {"eventList",
          json::array(
              {{{"type", "PRESENCE_IN_AOI_REPORT"},
                {"immediateFlag", true},
                {"notifyForSupiList", {kSupi, kOther}},
                {"areaList",
                 json::array({{{"presenceInfo",
                                {{"trackingAreaList", json::array({tai("000001")})}}}}})}}})}});
    const auto states = [](const std::vector<sbi_gen::AmfEventReport>& reports) {
        std::vector<std::string> out;
        for (const auto& one : reports) {
            const json report = one;
            out.push_back(
                report.value("supi", "nobody") + " " +
                report.at("areaList")[0].at("presenceInfo").value("presenceState", std::string{}));
        }
        return out;
    };
    const std::string in = std::string(kSupi) + " IN_AREA";
    const std::string out = std::string(kSupi) + " OUT_OF_AREA";
    using Said = std::vector<std::string>;
    bool done = true;
    EXPECT_EQ(states(amf::immediate_reports(
                  sub, locations, std::chrono::system_clock::now(), done, &presence, "s1")),
              Said{in})
        << "the other is not known here";
    EXPECT_FALSE(done);
    EXPECT_EQ(states(presence.changed("s1", sub, registered(true))), Said{}) << "still there";
    auto moved = registered(true);
    moved.location->nrLocation->tai.tac = "000002";
    EXPECT_EQ(states(presence.changed("s1", sub, moved)), Said{out});
    EXPECT_EQ(states(presence.changed("s1", sub, moved)), Said{});
    EXPECT_EQ(states(presence.changed("s1", sub, registered(true))), Said{in});
    auto gone = registered(false);
    gone.kind = amf::UeEvent::Kind::Deregistered;
    EXPECT_EQ(presence.changed("s1", sub, gone).size(), 1U);
    EXPECT_EQ(presence.changed("s1", sub, gone).size(), 0U);
    auto stranger = registered(true);
    stranger.supi = "imsi-999700000000003";
    EXPECT_EQ(states(presence.changed("s1", sub, stranger)), Said{}) << "not asked for";
}

} // namespace
