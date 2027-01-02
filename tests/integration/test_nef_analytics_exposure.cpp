// ADR-0937: analytics for an AF at the NEF (TS 29.522 4.4.14) with a scripted NWDAF and UDM. No
// processes.

#include "TS26510_CommonData_grp.hpp"
#include "TS29522_AnalyticsExposure.hpp"
#include "analytics_exposure.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;

const json kSlice{{"sst", 1}, {"sd", "000001"}};
const json kTai{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", "000001"}};
const json kNcgi{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"nrCellId", "000000010"}};

ClientResponse with(int status, const json& body) {
    return {.status = status, .headers = {}, .body = body.dump(), .tls_exports = {}};
}

class NefAnalytics : public ::testing::Test {
protected:
    nef::AfDocumentStore store{{.max_entries = 10, .max_per_consumer = 10}};
    struct Call {
        std::string method, url;
        json body;
    };
    std::vector<Call> at_nwdaf;
    std::vector<json> told;
    std::optional<ClientResponse> nwdaf = with(200, json::object());
    nef::AnalyticsExposureConfig config{.nwdaf_base = "https://nwdaf.test",
                                        .udm_base = "https://udm.test",
                                        .self_base = "https://nef.test"};
    nef::AnalyticsExposure make() {
        return {config,
                store,
                [this](const std::string& method,
                       const std::string& url,
                       const std::string& body) -> std::optional<ClientResponse> {
                    if (url.starts_with("https://udm.test")) {
                        if (url.find("msisdn-1") != std::string::npos) {
                            return with(200, {{"supi", "imsi-1"}});
                        }
                        if (url.find("imsi-1/") != std::string::npos) {
                            return with(200, {{"gpsi", "msisdn-1"}});
                        }
                        if (url.find("ext-group-id=g") != std::string::npos) {
                            return with(200, {{"intGroupId", "0a0b0c0d-999-70-01"}});
                        }
                        return with(404, {{"cause", "USER_NOT_FOUND"}});
                    }
                    at_nwdaf.push_back({method, url, body.empty() ? json() : json::parse(body)});
                    return nwdaf;
                },
                [this](const std::string&, const std::string&, const json& body) {
                    // What goes out is what the YAML describes.
                    told.push_back(json(body.get<sbi_gen::AnalyticsEventNotification>()));
                }};
    }
    static json subscription(const std::string& event, json extra = json::object()) {
        extra["analyEvent"] = event;
        return {{"analyEventsSubs", json::array({extra})},
                {"notifUri", "https://af.test/n"},
                {"notifId", "af-1-n"}};
    }
    std::string create(nef::AnalyticsExposure& exposure, const json& body) {
        nwdaf = with(201, json::object());
        nwdaf->headers.emplace("location", "/nnwdaf-eventssubscription/v1/subscriptions/s1");
        const auto r = exposure.create("af 1", "af", body);
        EXPECT_EQ(r.status, 201) << r.body;
        const auto at = r.headers.find("location");
        EXPECT_TRUE(at != r.headers.end() &&
                    at->second.starts_with(
                        "https://nef.test/3gpp-analyticsexposure/v1/af%201/subscriptions/"));
        return at == r.headers.end() ? "" : at->second.substr(at->second.rfind('/') + 1);
    }
    static json notification(json event) {
        event["timeStampGen"] = "2027-01-01T00:00:00Z";
        return {{"subscriptionId", "s1"}, {"eventNotifications", json::array({event})}};
    }
};

TEST_F(NefAnalytics, AFetchAsksWithTheNwdafsNamesAndTheUsersSupi) {
    auto exposure = make();
    nwdaf = with(200,
                 {{"abnorBehavrs",
                   json::array({{{"supis", json::array({"imsi-1"})},
                                 {"dnn", "internet"},
                                 {"excep", {{"excepId", "UNEXPECTED_LARGE_RATE_FLOW"}}}},
                                {{"supis", json::array({"imsi-unknown"})},
                                 {"excep", {{"excepId", "TOO_FREQUENT_SERVICE_ACCESS"}}}}})}});
    const auto r = exposure.fetch("af",
                                  {{"analyEvent", "ABNORMAL_BEHAVIOR"},
                                   {"suppFeat", "40000000c"},
                                   {"tgtUe", {{"gpsi", "msisdn-1"}}},
                                   {"analyEventFilter", {{"dnn", "internet"}}}});
    ASSERT_EQ(r.status, 200) << r.body;
    ASSERT_EQ(at_nwdaf.size(), 1U);
    const auto& url = at_nwdaf[0].url;
    EXPECT_NE(url.find("event-id=ABNORMAL_BEHAVIOUR"), std::string::npos) << url;
    EXPECT_NE(url.find("imsi-1"), std::string::npos) << url;
    EXPECT_EQ(url.find("msisdn"), std::string::npos) << url;
    EXPECT_NE(url.find("dnns"), std::string::npos) << url;
    const auto body = json::parse(r.body);
    EXPECT_NO_THROW((void)body.get<sbi_gen::AnalyticsData_AnalyticsExposure>());
    ASSERT_EQ(body["abnormalInfos"].size(), 1U) << "a user without GPSI is not told";
    EXPECT_EQ(body["abnormalInfos"][0]["gpsis"], json::array({"msisdn-1"}));
    EXPECT_FALSE(body["abnormalInfos"][0].contains("dnn"));
    EXPECT_EQ(r.body.find("imsi"), std::string::npos) << r.body;
    EXPECT_EQ(body["suppFeat"], "40000000c") << "features 3, 4 and 35 are ours";
}

TEST_F(NefAnalytics, DnPerformanceTellsNoSupiUpfOrArea) {
    auto exposure = make();
    const json perf{{"avgTrafficRate", "5 Mbps"},
                    {"trafRateUeIds", json::array({"imsi-1"})},
                    {"packDelayUeIds", json::array({"imsi-1"})},
                    {"packLossUeIds", json::array({"imsi-1"})}};
    const json one{{"perfData", perf},
                   {"upfInfo", {{"upfId", "upf-1"}}},
                   {"spatialValidCon", {{"tais", json::array({kTai})}}}};
    nwdaf = with(200, {{"dnPerfInfos", json::array({{{"dnPerf", json::array({one})}}})}});
    const auto r = exposure.fetch("af", {{"analyEvent", "DN_PERFORMANCE"}, {"suppFeat", "400"}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(json::parse(r.body)["dnPerfInfos"][0]["dnPerf"],
              json::array({{{"perfData", {{"avgTrafficRate", "5 Mbps"}}}}}))
        << r.body;
}

TEST_F(NefAnalytics, NoDataAndRefusalsAreTold) {
    auto exposure = make();
    const json request{{"analyEvent", "UE_COMM"}, {"suppFeat", "2"}};
    EXPECT_EQ(exposure.fetch("af", request).status, 204) << "an empty answer";
    nwdaf = with(204, json());
    EXPECT_EQ(exposure.fetch("af", request).status, 204);
    nwdaf = with(404, json::object());
    auto r = exposure.fetch("af", request);
    EXPECT_EQ(r.status, 500);
    EXPECT_EQ(json::parse(r.body)["cause"], "UNAVAILABLE_DATA");
    nwdaf = with(403, {{"cause", "USER_CONSENT_NOT_GRANTED"}});
    r = exposure.fetch("af", request);
    EXPECT_EQ(r.status, 403);
    EXPECT_EQ(json::parse(r.body)["cause"], "USER_CONSENT_NOT_GRANTED");
    nwdaf.reset();
    EXPECT_EQ(exposure.fetch("af", request).status, 500);
    const auto asked = at_nwdaf.size();
    auto unknown = request;
    unknown["tgtUe"] = {{"gpsi", "msisdn-9"}};
    EXPECT_EQ(exposure.fetch("af", unknown).status, 404);
    unknown["tgtUe"] = {{"gpsi", "msisdn-1"}, {"anyUeInd", true}};
    EXPECT_EQ(exposure.fetch("af", unknown).status, 400);
    EXPECT_EQ(exposure.fetch("af", {{"analyEvent", "WEATHER"}, {"suppFeat", "0"}}).status, 400);
    EXPECT_EQ(at_nwdaf.size(), asked) << "none of these reached the NWDAF";
    config.nwdaf_base.clear();
    EXPECT_EQ(make().fetch("af", request).status, 501);
}

TEST_F(NefAnalytics, ASubscriptionLivesAtTheNwdafUntilItIsRemovedThere) {
    auto exposure = make();
    auto wanted = subscription("NETWORK_PERFORMANCE",
                               {{"tgtUe", {{"exterGroupId", "g@example.org"}}},
                                {"analyEventFilter",
                                 {{"locArea", {{"nwAreaInfo", {{"tais", json::array({kTai})}}}}},
                                  {"snssai", kSlice},
                                  {"nwPerfReqs", json::array({{{"nwPerfType", "NUM_OF_UE"}}})}}}});
    wanted["analyRepInfo"] = {{"notifMethod", "PERIODIC"}, {"repPeriod", 10}};
    const auto id = create(exposure, wanted);
    ASSERT_EQ(at_nwdaf.size(), 1U);
    const auto sent = at_nwdaf[0].body;
    EXPECT_NO_THROW((void)sent.get<sbi_gen::NnwdafEventsSubscription>());
    EXPECT_EQ(sent["evtReq"]["repPeriod"], 10);
    EXPECT_EQ(sent["notificationURI"],
              "https://nef.test/nnef-callback/v1/analytics-notify/af%201/" + id);
    const auto& event = sent["eventSubscriptions"][0];
    EXPECT_EQ(event["networkArea"]["tais"][0], kTai);
    EXPECT_EQ(event["snssaia"], json::array({kSlice}));
    EXPECT_EQ(event["nwPerfRequs"][0]["nwPerfType"], "NUM_OF_UE");
    EXPECT_EQ(event["tgtUe"]["intGroupIds"][0], "0a0b0c0d-999-70-01");

    nwdaf = with(200, json::object());
    EXPECT_EQ(exposure.replace("af 1", id, subscription("UE_COMM")).status, 200);
    EXPECT_EQ(at_nwdaf.back().method, "PUT");
    EXPECT_EQ(at_nwdaf.back().url,
              "https://nwdaf.test/nnwdaf-eventssubscription/v1/subscriptions/s1");

    nwdaf = with(500, json::object());
    EXPECT_EQ(exposure.replace("af 1", id, subscription("DISPERSION")).status, 500);
    EXPECT_EQ(store.get("af 1", id)->at("analyEventsSubs")[0]["analyEvent"], "UE_COMM");
    EXPECT_EQ(exposure.remove("af 1", id).status, 500);
    EXPECT_TRUE(store.get("af 1", id)) << "4.4.14.1: not deleted when the NWDAF refuses";
    nwdaf = with(204, json());
    EXPECT_EQ(exposure.remove("af 1", id).status, 204);
    EXPECT_EQ(exposure.remove("af 1", id).status, 404);
    EXPECT_EQ(exposure.replace("af 1", id, subscription("UE_COMM")).status, 404);
}

TEST_F(NefAnalytics, ARefusedSubscriptionLeavesNothing) {
    auto exposure = make();
    nwdaf = with(400, {{"detail", "networkArea needed"}});
    EXPECT_EQ(exposure.create("af 1", "af", subscription("NETWORK_PERFORMANCE")).status, 400);
    const json city{{"locArea", {{"civicAddresses", json::array({{{"country", "AE"}}})}}}};
    const auto r =
        exposure.create("af 1", "af", subscription("UE_COMM", {{"analyEventFilter", city}}));
    EXPECT_EQ(r.status, 400);
    EXPECT_EQ(json::parse(r.body)["invalidParams"][0]["param"],
              "/analyEventsSubs/0/analyEventFilter/locArea");
    EXPECT_TRUE(store.list("af 1").empty());
}

TEST_F(NefAnalytics, NotificationsHideTheNetworkUnlessTheOperatorShowsIt) {
    const auto event = notification(
        {{"event", "UE_MOBILITY"},
         {"ueMobs",
          json::array({{{"ts", "2027-01-01T00:00:00Z"},
                        {"duration", 60},
                        {"locInfos",
                         json::array({{{"loc", {{"nrLocation", {{"tai", kTai}, {"ncgi", kNcgi}}}}},
                                       {"ratio", 100}}})}}})}});
    auto hidden = make();
    const auto id =
        create(hidden, subscription("UE_MOBILITY", {{"tgtUe", {{"gpsi", "msisdn-1"}}}}));
    EXPECT_EQ(hidden.notified("af 1", id, json::array({event})).status, 204);
    ASSERT_EQ(told.size(), 1U);
    EXPECT_EQ(told[0]["notifId"], "af-1-n");
    const auto& place = told[0]["analyEventNotifs"][0]["ueMobilityInfos"][0]["locInfo"][0];
    EXPECT_EQ(told[0]["analyEventNotifs"][0]["analyEvent"], "UE_MOBILITY");
    EXPECT_TRUE(place["loc"].empty()) << place;
    EXPECT_EQ(place["ratio"], 100);

    config.hide_network_area = false;
    auto shown = make();
    const auto other = create(shown, subscription("UE_MOBILITY"));
    EXPECT_EQ(shown.notified("af 1", other, json::array({event})).status, 204);
    ASSERT_EQ(told.size(), 2U);
    EXPECT_EQ(told[1]["analyEventNotifs"][0]["ueMobilityInfos"][0]["locInfo"][0]["loc"]
                  ["nwAreaInfo"]["tais"][0],
              kTai);
    EXPECT_EQ(shown.notified("af 1", "none", json::array({event})).status, 404);
}

// ADR-1080
TEST_F(NefAnalytics, OnlyWhomTheOperatorNamesFetchesTheCellsOfAPhone) {
    config.network_area_consumers = {"analytics-server"};
    auto exposure = make();
    nwdaf =
        with(200,
             {{"ueMobs",
               json::array(
                   {{{"ts", "2027-01-01T00:00:00Z"},
                     {"duration", 60},
                     {"locInfos",
                      json::array(
                          {{{"loc", {{"nrLocation", {{"tai", kTai}, {"ncgi", kNcgi}}}}}}})}}})}});
    const auto loc = [&](const char* who) {
        const auto resp = exposure.fetch(
            who,
            {{"analyEvent", "UE_MOBILITY"}, {"tgtUe", {{"gpsi", "msisdn-1"}}}, {"suppFeat", "1"}});
        EXPECT_EQ(resp.status, 200) << resp.body;
        return json::parse(resp.body)["ueMobilityInfos"][0]["locInfo"][0]["loc"];
    };
    EXPECT_TRUE(loc("another").empty());
    EXPECT_EQ(loc("analytics-server")["nwAreaInfo"]["ncgis"][0], kNcgi);
}

TEST_F(NefAnalytics, DispersionTellsNoHiddenPlaceOrSlice) {
    const json at_cell{{"ueLoc", {{"nrLocation", {{"tai", kTai}, {"ncgi", kNcgi}}}}},
                       {"disperAmount", 5}};
    const json on_slice{{"snssai", {{"sst", 1}}}, {"disperAmount", 7}};
    const auto event =
        notification({{"event", "DISPERSION"},
                      {"disperInfos",
                       json::array({{{"tsStart", "2027-01-01T00:00:00Z"},
                                     {"tsDuration", 60},
                                     {"disperType", "DVDA"},
                                     {"disperCollects", json::array({at_cell, on_slice})}}})}});
    const auto collects = [&](bool hide_area, bool hide_slice) {
        config.hide_network_area = hide_area;
        config.hide_dnn_and_slice = hide_slice;
        auto exposure = make();
        const auto id =
            create(exposure, subscription("DISPERSION", {{"tgtUe", {{"gpsi", "msisdn-1"}}}}));
        told.clear();
        EXPECT_EQ(exposure.notified("af 1", id, json::array({event})).status, 204);
        const auto infos = told.empty() ? json() : told[0]["analyEventNotifs"][0]["disperInfos"];
        return infos.is_null() ? json() : infos[0]["disperCollects"];
    };
    EXPECT_EQ(collects(true, false), json::array({on_slice}));
    EXPECT_EQ(collects(false, true), json::array({at_cell}));
    EXPECT_EQ(collects(false, false), json::array({at_cell, on_slice}));
    EXPECT_TRUE(collects(true, true).is_null());
}

TEST_F(NefAnalytics, SliceLoadCongestionAndFailuresHaveTheirOwnShapes) {
    auto exposure = make();
    const auto id = create(exposure, subscription("NS_LOAD_LEVEL"));
    EXPECT_EQ(at_nwdaf[0].body["eventSubscriptions"][0]["event"], "SLICE_LOAD_LEVEL");
    auto both =
        notification({{"event", "SLICE_LOAD_LEVEL"},
                      {"sliceLoadLevelInfo",
                       {{"loadLevelInformation", 40}, {"snssais", json::array({kSlice})}}}});
    both["eventNotifications"].push_back(
        {{"event", "USER_DATA_CONGESTION"},
         {"userDataCongInfos",
          json::array(
              {{{"networkArea", {{"tais", json::array({kTai})}}},
                {"congestionInfo",
                 {{"congType", "USER_PLANE"},
                  {"timeIntev",
                   {{"startTime", "2027-01-01T00:00:00Z"}, {"stopTime", "2027-01-01T00:05:00Z"}}},
                  {"nsi", {{"congLevel", 3}}}}}}})}});
    both["eventNotifications"].push_back(
        {{"event", "UE_COMMUNICATION"}, {"failNotifyCode", "UNAVAILABLE_DATA"}});
    EXPECT_EQ(exposure.notified("af 1", id, json::array({both})).status, 204);
    ASSERT_EQ(told.size(), 1U);
    const auto& events = told[0]["analyEventNotifs"];
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[0]["nsiLoadLevelData"][0]["loadLevelInformation"], 40);
    EXPECT_EQ(events[0]["nsiLoadLevelData"][0]["snssai"], kSlice);
    EXPECT_EQ(events[1]["analyEvent"], "CONGESTION");
    EXPECT_EQ(events[1]["congestInfos"][0]["cngAnas"][0]["cngType"], "USER_PLANE");
    EXPECT_EQ(events[2]["analyEvent"], "UE_COMM");
    EXPECT_EQ(events[2]["failNotifyCode"], "UNAVAILABLE_DATA");
}

} // namespace
