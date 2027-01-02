// ADR-1114: positions from cells (LMF), who may locate whom (GMLC, UDR), and the log of requests.

#include "sbi_core/datetime.hpp"

#include <chrono>
#include <cmath>
#include <numbers>
#include <string>
#include <thread>

#include "../../nfs/gmlc/src/clients.hpp"
#include "../../nfs/lmf/src/cells.hpp"
#include "../../nfs/udr/src/location_privacy.hpp"
#include "../function_tables_database.hpp"
#include "nf_config/table_log.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;

const auto kNow = *sbi_core::parse_rfc3339("2027-01-02T12:00:00Z");

json ncgi(const std::string& cell) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"nrCellId", cell}};
}

const lmf::Cells kCells({{{"network", "99970"},
                          {"cell", "00000000a"},
                          {"name", "Harbour"},
                          {"latitude", 25.1},
                          {"longitude", 55.2},
                          {"radius_m", 800}}});

} // namespace

TEST(PositionFromTheCell, IsTheAreaOfTheCell) {
    const auto got = lmf::locate(kCells, {{"ncgi", ncgi("00000000A")}}, kNow); // as some send it
    ASSERT_EQ(got.status, 200) << got.detail;
    const auto& area = got.body.at("locationEstimate");
    EXPECT_EQ(area.at("shape"), "POINT_UNCERTAINTY_CIRCLE");
    EXPECT_EQ(area.at("point"), json({{"lat", 25.1}, {"lon", 55.2}}));
    EXPECT_EQ(area.at("uncertainty"), 800);
    EXPECT_EQ(got.body.at("positioningDataList").at(0).at("method"), "CELLID");
    EXPECT_FALSE(got.body.contains("accuracyFulfilmentIndicator"));
}

TEST(PositionFromTheCell, NothingIsInventedForAnUnknownCellOrALaterTime) {
    EXPECT_EQ(lmf::locate(kCells, {{"ncgi", ncgi("00000000b")}}, kNow).cause, "POSITIONING_FAILED");
    EXPECT_EQ(lmf::locate(kCells, json::object(), kNow).status, 500);
    EXPECT_EQ(lmf::locate({}, {{"ncgi", ncgi("00000000a")}}, kNow).status, 500);
    const auto later =
        lmf::locate(kCells, {{"ncgi", ncgi("00000000a")}, {"ldrType", "PERIODIC"}}, kNow);
    EXPECT_EQ(later.status, 501);
    EXPECT_EQ(later.cause, "UNSUPPORTED_EVENT_TYPE");
}

TEST(PositionFromTheCell, TheAccuracyAskedForIsAnswered) {
    const auto with = [](double metres, const char* quality) {
        return lmf::locate(kCells,
                           {{"ncgi", ncgi("00000000a")},
                            {"locationQoS", {{"hAccuracy", metres}, {"lcsQosClass", quality}}}},
                           kNow);
    };
    EXPECT_EQ(with(1000, "ASSURED").body.at("accuracyFulfilmentIndicator"),
              "REQUESTED_ACCURACY_FULFILLED");
    EXPECT_EQ(with(50, "BEST_EFFORT").body.at("accuracyFulfilmentIndicator"),
              "REQUESTED_ACCURACY_NOT_FULFILLED");
    EXPECT_EQ(with(50, "ASSURED").status, 500);
}

TEST(PositionFromTheCell, TheShapeIsOneThatTheClientUnderstands) {
    const auto with = [](json shapes) {
        return lmf::locate(
            kCells, {{"ncgi", ncgi("00000000a")}, {"supportedGADShapes", std::move(shapes)}}, kNow);
    };
    EXPECT_EQ(with(json::array({"POINT"})).body.at("locationEstimate").at("shape"), "POINT");
    EXPECT_EQ(with(json::array({"POLYGON"})).status, 500);
}

TEST(LocationClients, OnlyWhoIsInTheTableMayAsk) {
    const gmlc::Clients clients(
        {{{"client", "taxi"},
          {"kind", "VALUE_ADDED_SERVICES"},
          {"allowed", true},
          {"valid_until", "2027-01-03T00:00:00+00:00"}},
         {{"client", "112"}, {"kind", "EMERGENCY_SERVICES"}, {"allowed", true}},
         {{"client", "late"}, {"kind", "VALUE_ADDED_SERVICES"}, {"allowed", false}}});
    const auto cause = [&](const char* id, const char* kind, bool unknown_may = false) {
        return gmlc::refused_client(clients.of(id), kind, unknown_may, kNow).value_or("");
    };
    EXPECT_EQ(cause("taxi", "VALUE_ADDED_SERVICES"), "");
    EXPECT_EQ(cause("112", "EMERGENCY_SERVICES"), "");
    EXPECT_EQ(cause("late", "VALUE_ADDED_SERVICES"), "POSITIONING_DENIED");
    EXPECT_EQ(cause("nobody", "VALUE_ADDED_SERVICES"), "UNKOWN_EXTERNAL_CLIENT_OR_AF");
    EXPECT_EQ(cause("nobody", "VALUE_ADDED_SERVICES", true), "");
    // Who says that they are an emergency service is none for that.
    EXPECT_EQ(cause("taxi", "EMERGENCY_SERVICES"), "POSITIONING_DENIED");
    EXPECT_EQ(cause("nobody", "EMERGENCY_SERVICES", true), "UNKOWN_EXTERNAL_CLIENT_OR_AF");
    EXPECT_EQ(cause("112", "LAWFUL_INTERCEPT_SERVICES"), "POSITIONING_DENIED");
    EXPECT_EQ(gmlc::refused_client(
                  clients.of("taxi"), "VALUE_ADDED_SERVICES", false, kNow + std::chrono::hours(24)),
              "POSITIONING_DENIED");
}

TEST(LocationClients, TheSubscriberDecidesForEachClient) {
    const auto entered = udr::privacy_of(
        {{{"subscriber", "imsi-1"},
          {"client", "taxi"},
          {"action", "LOCATION_ALLOWED_WITHOUT_NOTIFICATION"},
          {"valid_until", "2027-01-03T00:00:00+00:00"}},
         {{"subscriber", "imsi-2"},
          {"client", ""},
          {"action", "LOCATION_ALLOWED_WITHOUT_NOTIFICATION"}},
         {{"subscriber", "imsi-2"}, {"client", "spy"}, {"action", "LOCATION_NOT_ALLOWED"}}});
    const json ask{{"externalClientType", "VALUE_ADDED_SERVICES"}};
    const auto agrees = [&](const char* who, const char* client, gmlc::WallTime at = kNow) {
        return gmlc::subscriber_agrees(entered.at(who), client, ask, true, at);
    };
    EXPECT_TRUE(agrees("imsi-1", "taxi"));
    EXPECT_FALSE(agrees("imsi-1", "taxi", kNow + std::chrono::hours(24)));
    EXPECT_FALSE(agrees("imsi-1", "other"));
    EXPECT_TRUE(agrees("imsi-2", "other"));
    EXPECT_FALSE(agrees("imsi-2", "spy"));
    EXPECT_TRUE(gmlc::subscriber_agrees(
        entered.at("imsi-1"), "112", {{"externalClientType", "EMERGENCY_SERVICES"}}, false, kNow));
    EXPECT_FALSE(gmlc::subscriber_agrees(nullptr, "taxi", ask, false, kNow));
    EXPECT_TRUE(gmlc::subscriber_agrees(nullptr, "taxi", ask, true, kNow));
}

TEST(LocationClients, WhatNeedsAQuestionOnThePhoneIsANo) {
    const json ask{{"externalClientType", "VALUE_ADDED_SERVICES"}, {"codeWord", "blue"}};
    const auto with = [&](json rest) {
        return gmlc::subscriber_agrees(
            {{"unrelatedClass", {{"defaultUnrelatedClass", std::move(rest)}}}},
            "taxi",
            ask,
            true,
            kNow);
    };
    const char* const kYes = "LOCATION_ALLOWED_WITHOUT_NOTIFICATION";
    EXPECT_FALSE(with({{"privacyCheckRelatedAction", "LOCATION_ALLOWED_WITH_NOTIFICATION"}}));
    EXPECT_FALSE(
        with({{"privacyCheckRelatedAction", kYes}, {"codeWordInd", "CODEWORD_CHECK_IN_UE"}}));
    EXPECT_TRUE(with({{"privacyCheckRelatedAction", kYes},
                      {"codeWordInd", "CODEWORD_CHECK_IN_GMLC"},
                      {"codeWordList", json::array({"blue"})}}));
    EXPECT_FALSE(with({{"privacyCheckRelatedAction", kYes},
                       {"codeWordInd", "CODEWORD_CHECK_IN_GMLC"},
                       {"codeWordList", json::array({"red"})}}));
    EXPECT_FALSE(gmlc::subscriber_agrees(
        {{"lpi", {{"locationPrivacyInd", "LOCATION_DISALLOWED"}}}}, "taxi", ask, true, kNow));
}

TEST(LocationClients, NotMoreRequestsInAMinuteThanAgreed) {
    gmlc::Pace pace;
    const auto start = gmlc::Pace::Clock::now();
    EXPECT_TRUE(pace.take("taxi", 2, start));
    EXPECT_TRUE(pace.take("taxi", 2, start + 1s));
    EXPECT_FALSE(pace.take("taxi", 2, start + 2s));
    EXPECT_TRUE(pace.take("other", 2, start + 2s));
    EXPECT_TRUE(pace.take("taxi", 2, start + 61s));
}

// The phone stays inside what is told, and the middle does not give the exact place away.
TEST(LocationClients, ACoarsePositionStillCoversThePhone) {
    for (const double lat : {25.1234, -33.9, 69.65, 0.0}) {
        for (const double lon : {55.2345, -179.9, 0.0}) {
            json area{{"shape", "POINT_UNCERTAINTY_CIRCLE"},
                      {"point", {{"lat", lat}, {"lon", lon}}},
                      {"uncertainty", 100.0}};
            gmlc::make_coarse(area, 5000);
            const double north = (area.at("point").at("lat").get<double>() - lat) * 111'320.0;
            const double east = (area.at("point").at("lon").get<double>() - lon) * 111'320.0 *
                                std::cos(lat * std::numbers::pi / 180.0);
            EXPECT_GE(area.at("uncertainty").get<double>() + 1, std::hypot(north, east) + 100);
            EXPECT_GE(area.at("uncertainty"), 5000);
            json near = area;
            near["point"] = {{"lat", lat + 0.0001}, {"lon", lon}};
            gmlc::make_coarse(near, 5000);
        }
    }
    json one{{"shape", "POINT"}, {"point", {{"lat", 25.1001}, {"lon", 55.2001}}}};
    json two{{"shape", "POINT"}, {"point", {{"lat", 25.1002}, {"lon", 55.2002}}}};
    gmlc::make_coarse(one, 5000);
    gmlc::make_coarse(two, 5000);
    EXPECT_EQ(one, two);
    EXPECT_EQ(one.at("shape"), "POINT_UNCERTAINTY_CIRCLE");
}

using LocationLog = nf_test::FunctionTablesDatabase;

TEST_F(LocationLog, EachRequestIsThereNewestFirstAndOldOnesAreDeleted) {
    const auto row = [](int hours_ago, int number, const char* result) {
        return json{{"at",
                     sbi_core::format_rfc3339(std::chrono::system_clock::now() -
                                              std::chrono::hours(hours_ago))},
                    {"id", "00000000-0000-4000-8000-00000000000" + std::to_string(number)},
                    {"client", "taxi"},
                    {"subscriber", "imsi-1"},
                    {"result", result}};
    };
    {
        pqxx::connection c(url);
        pqxx::work txn(c);
        txn.exec("INSERT INTO gmlc.location_request(at, id, result) VALUES"
                 " (now() - interval '30 hours', 'old', 'located')");
        txn.commit();
    }
    {
        nf_config::TableLog log(as("gmlc"), "gmlc", "location_request", "at", 24h);
        log.add(row(3, 1, "located"));
        log.add(row(1, 2, "refused"));
        log.add(row(2, 3, "nonsense")); // one that does not fit does not stop what comes after it
        log.add(row(2, 4, "failed"));
    } // what waits is written before it ends
    const auto rows = tables->rows("gmlc", "location_request", "", nullptr).at("rows");
    ASSERT_EQ(rows.size(), 3U) << rows.dump(1);
    EXPECT_EQ(rows.at(0).at("result"), "refused");
    EXPECT_EQ(rows.at(1).at("result"), "failed");
    EXPECT_EQ(rows.at(2).at("result"), "located");
    const auto next = tables->rows("gmlc", "location_request", "", rows.at(0)).at("rows");
    EXPECT_EQ(next.size(), 2U) << "the page after the newest row";
    EXPECT_TRUE(node_config::FunctionTables::personal("gmlc", "location_request"));
    EXPECT_FALSE(node_config::FunctionTables::personal("gmlc", "client"));
}
