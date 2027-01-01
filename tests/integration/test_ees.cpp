// ADR-0927: the Edge Enabler Server and its charging on N49 (TS 32.257 clause 5.2.4), through the
// real nrf, ees and chf over mTLS with OAuth2, with a scripted catalogue and balance. The price is
// 0.10 for each registration and each discovery.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "charging.hpp"
#include "client_news.hpp"
#include "clients.hpp"
#include "cloud_servers.hpp"
#include "contexts.hpp"
#include "declarations.hpp"
#include "discovery.hpp"
#include "group_servers.hpp"
#include "influences.hpp"
#include "load_reports.hpp"
#include "moves.hpp"
#include "overload.hpp"
#include "places.hpp"
#include "qos_sessions.hpp"
#include "registrations.hpp"
#include "scripted_bss.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "watches.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

const json kGame{{"easId", "game.example.com"},
                 {"endPt", {{"fqdn", "edge1.example.com"}}},
                 {"provId", "asp-games"},
                 {"type", "OTHER"},
                 {"acIds", {"game-client"}},
                 {"easFeats", {"voice", "chat"}},
                 {"permLvl", {"GOLD"}},
                 {"svcContSupp", {"EEC_INITIATED"}}};

const json kPlmn{{"mcc", "999"}, {"mnc", "70"}};
json tai(const char* tac) {
    return {{"plmnId", kPlmn}, {"tac", tac}};
}
json asking(json filter = json::object(), std::optional<json> at = std::nullopt) {
    json out{{"requestorId", {{"eecId", "phone-1"}}}};
    if (!filter.empty()) {
        out["easDiscoveryFilter"] = std::move(filter);
    }
    if (at.has_value()) {
        const json cell{{"plmnId", kPlmn}, {"nrCellId", "000000010"}};
        out["locInf"]["userLocation"]["nrLocation"] = {{"tai", *at}, {"ncgi", cell}};
    }
    return out;
}
json servers(json characteristics) {
    return {{"easChars", json::array({std::move(characteristics)})}};
}

TEST(EesDiscovery, AServerFitsWhenItHasAllThatOneFilterAsksFor) {
    EXPECT_TRUE(ees::fits(kGame, asking()));
    EXPECT_TRUE(ees::fits(kGame,
                          asking(servers({{"easId", "game.example.com"},
                                          {"easProvId", "asp-games"},
                                          {"stdEasType", "OTHER"},
                                          {"svcFeats", {"chat"}},
                                          {"svcPermLevel", "GOLD"},
                                          {"easSvcContinuity", {"EEC_INITIATED"}}}))));
    for (const json& other : {json{{"easId", "map.example.com"}},
                              json{{"easProvId", "asp-maps"}},
                              json{{"stdEasType", "V2X"}},
                              json{{"easType", "OTHER"}},
                              json{{"svcFeats", {"chat", "video"}}},
                              json{{"svcPermLevel", "SILVER"}},
                              json{{"easSyncInd", true}},
                              json{{"easSvcContinuity", {"SOURCE_EAS_DECIDED"}}}}) {
        EXPECT_FALSE(ees::fits(kGame, asking(servers(other)))) << other;
    }
    json two = servers({{"easId", "map.example.com"}});
    two["easChars"].push_back({{"easId", "game.example.com"}});
    EXPECT_TRUE(ees::fits(kGame, asking(two)));

    const auto client = [](json profile) {
        return asking({{"acChars", json::array({{{"acProf", std::move(profile)}}})}});
    };
    EXPECT_TRUE(ees::fits(kGame, client({{"acId", "game-client"}})));
    EXPECT_FALSE(ees::fits(kGame, client({{"acId", "map-client"}})));
    EXPECT_FALSE(ees::fits(
        kGame, client({{"acId", "game-client"}, {"eass", json::array({{{"easId", "other"}}})}})));

    auto closed = kGame;
    closed["statusVal"] = "DISABLED";
    EXPECT_FALSE(ees::fits(closed, asking()));
    auto moving = asking();
    moving["eecSvcContinuity"] = {"SOURCE_EES_EXECUTED"};
    EXPECT_FALSE(ees::fits(kGame, moving));
}

TEST(EesDiscovery, AServerIsForThePhonesInItsArea) {
    auto local = kGame;
    local["svcArea"]["topServAr"]["tais"] = json::array({tai("000001")});
    EXPECT_TRUE(ees::fits(local, asking({}, tai("000001"))));
    EXPECT_FALSE(ees::fits(local, asking({}, tai("000002"))));
    EXPECT_TRUE(ees::fits(local, asking())) << "nobody knows where the phone is";
    EXPECT_TRUE(ees::fits(kGame, asking({}, tai("000002")))) << "it serves everywhere";
    auto national = kGame;
    national["svcArea"]["topServAr"]["plmnIds"] = json::array({kPlmn});
    EXPECT_TRUE(ees::fits(national, asking({}, tai("000002"))));
}

TEST(EesDiscovery, AFilterItCannotApplyIsNamed) {
    EXPECT_FALSE(ees::filter_error(asking(servers({{"easId", "x"}}))));
    EXPECT_EQ(ees::filter_error(asking(servers({{"appGrpId", "x"}}))),
              "easDiscoveryFilter/easChars/appGrpId");
    json group{{"appGrpId", "x"}, {"easId", "y"}};
    EXPECT_FALSE(ees::filter_error(asking({{"appGroupProfile", group}})));
    group["e2eRespTime"] = 5;
    EXPECT_EQ(ees::filter_error(asking({{"appGroupProfile", group}})),
              "easDiscoveryFilter/appGroupProfile/e2eRespTime");
}

TEST(EesRegistration, AProfileHasOneKindOfAddress) {
    EXPECT_FALSE(ees::profile_error(kGame));
    for (const auto& [name, value] :
         std::map<std::string, json>{{"endPt", json::object()},
                                     {"endPt", {{"fqdn", "a"}, {"uri", "https://a"}}},
                                     {"endPt", {{"ipv4Addrs", json::array()}}},
                                     {"easId", ""},
                                     {"provId", ""},
                                     {"flexEasType", "game"}}) {
        auto profile = kGame;
        profile[name] = value;
        EXPECT_TRUE(ees::profile_error(profile)) << name << value;
    }
}

TEST(EesCharging, TheRequestSaysWhoseServerAndWhichService) {
    const ees::ServiceEvent event{.service = ees::kDiscovery,
                                  .account = "asp-games",
                                  .eas_id = "game.example.com",
                                  .provider = "asp-games",
                                  .ue = "msisdn-99970000101"};
    const auto asked = ees::charging_request(event, "ees-1", 7, std::nullopt);
    EXPECT_EQ(asked.at("nfConsumerIdentification").at("nodeFunctionality"), "EES");
    EXPECT_EQ(asked.at("easid"), "game.example.com");
    EXPECT_EQ(asked.at("eASProviderIdentifier"), "asp-games");
    EXPECT_EQ(asked.at("oneTimeEventType"), "IEC");
    EXPECT_EQ(asked.at("directEdgeEnablingServiceChargingInformation"),
              (json{{"aPIName", "Eees_EASDiscovery"},
                    {"aPIDirection", "INVOCATION"},
                    {"externalIndividualIdentifier", "msisdn-99970000101"}}));
    EXPECT_EQ(asked.at("multipleUnitUsage")[0].at("requestedUnit").at("serviceSpecificUnits"), 1);
    const auto units = [&](int result) {
        const auto done = ees::charging_request(event, "ees-1", 7, result);
        return done.at("multipleUnitUsage")[0].at("usedUnitContainer")[0].at(
            "serviceSpecificUnits");
    };
    EXPECT_EQ(units(200), 1);
    EXPECT_EQ(units(500), 0);
}

TEST(EesCharging, SettingsThatCannotWorkAreRefused) {
    const json good{{"enabled", true},
                    {"chf_base_url", "https://chf"},
                    {"mode", "IEC"},
                    {"registration_rating_group", 7},
                    {"discovery_rating_group", 8}};
    EXPECT_TRUE(ees::parse_charging(good));
    for (const auto& [name, value] : std::map<std::string, json>{{"mode", "ECUR"},
                                                                 {"chf_base_url", ""},
                                                                 {"discovery_rating_group", 0},
                                                                 {"registration_rating_group", -1},
                                                                 {"workers", 0},
                                                                 {"typo", 1}}) {
        auto setting = good;
        setting[name] = value;
        EXPECT_FALSE(ees::parse_charging(setting)) << name;
    }
}

// ADR-1052: which of a phone's applications the registered servers can serve.
TEST(EesClients, AnApplicationIsServedWhenAServerSufficesItsNeeds) {
    auto profile = kGame;
    profile["svcKpi"] = {
        {"connBand", "1 Gbps"}, {"maxRespTime", 900}, {"avail", 99}, {"avlMem", 16}};
    const std::vector<ees::Registrations::Registration> servers{
        {.id = "1", .owner = "a", .profile = profile, .expires = std::nullopt}};
    const auto reason = [&](const json& needs, const json& client = json::object()) {
        json wanted{
            {"acId", "game-client"},
            {"eass", json::array({{{"easId", "game.example.com"}, {"minimumReqSvcKPIs", needs}}})}};
        wanted.update(client);
        const auto served = ees::serve(
            {{"eecId", "e"}, {"eecSvcContSupp", {"EEC_INITIATED"}}, {"acProfs", {wanted}}},
            servers);
        EXPECT_EQ(served.any, served.unfulfilled.empty());
        return served.unfulfilled.empty() ? ""
                                          : served.unfulfilled[0].at("reason").get<std::string>();
    };
    EXPECT_EQ(reason(json::object()), "");
    EXPECT_EQ(reason({{"connBand", "500 Mbps"}, {"respTime", 1}, {"avail", 99}, {"reqMem", "16"}}),
              "");
    for (const json& needs : {json{{"connBand", "2 Gbps"}},
                              json{{"respTime", 0}},
                              json{{"avail", 100}},
                              json{{"reqMem", "17"}},
                              json{{"reqMem", "much"}},
                              json{{"reqStrg", "1"}}}) {
        EXPECT_EQ(reason(needs), "REQ_UNFULFILLED") << needs;
    }
    const auto none = json::object();
    EXPECT_EQ(reason(none, {{"acId", "map-client"}}), "EAS_NOT_AVAILABLE");
    EXPECT_EQ(reason(none, {{"acSvcContSupp", {"EEC_INITIATED"}}}), "");
    EXPECT_EQ(reason(none, {{"acSvcContSupp", {"SOURCE_EAS_DECIDED"}}}), "REQ_UNFULFILLED");
    EXPECT_TRUE(ees::serve({{"eecId", "e"}}, {}).any) << "it asks for nothing yet";
}

TEST(EesClients, AnOldContextNeedsTheServerItIsAt) {
    EXPECT_FALSE(ees::client_error({{"eecId", "e"}}));
    EXPECT_TRUE(ees::client_error({{"eecId", ""}}));
    EXPECT_TRUE(ees::client_error({{"eecId", "e"}, {"eecCntxId", "1"}}));
    EXPECT_FALSE(ees::client_error({{"eecId", "e"},
                                    {"eecCntxId", "1"},
                                    {"srcEesId", "other"},
                                    {"endPt", {{"fqdn", "other.example.com"}}}}));
}

constexpr double kOne = 0.10;
constexpr const char* kBase = "https://127.0.0.1:7845";
constexpr const char* kRegistrations = "/eees-easregistration/v1/registrations";
constexpr const char* kClients = "/eees-eecregistration/v1/registrations";

json watching(const char* event = "EAS_AVAILABILITY_CHANGE") {
    return {{"eecId", "phone-1"},
            {"ueId", "msisdn-99970000101"},
            {"easEventType", event},
            {"notificationDestination", "https://phone.test/news"}};
}
json at_tai(const char* tac) {
    return asking(json::object(), tai(tac)).at("/locInf/userLocation"_json_pointer);
}
ees::Registrations::Registration registered(const char* id, json profile) {
    return {.id = id, .owner = "af", .profile = std::move(profile), .expires = std::nullopt};
}

TEST(EesWatches, AvailabilityIsWhichServersThereAreForThePhone) {
    auto harbour = kGame;
    harbour["svcArea"]["topServAr"]["tais"] = json::array({tai("000001")});
    auto film = kGame;
    film["easId"] = "film.example.com";
    const std::vector servers{registered("1", harbour), registered("2", film)};

    const auto here = ees::watched(watching(), at_tai("000001"), servers);
    EXPECT_EQ(here.state.size(), 2);
    const auto away = ees::watched(watching(), at_tai("000002"), servers);
    ASSERT_EQ(away.state.size(), 1);
    // "outside the [...] Service Area of an EAS": not told; so is one whose place nobody knows.
    EXPECT_EQ(ees::watched(watching(), json::object(), servers).state, away.state);

    const auto told = ees::news(watching(), here.state, away, 10);
    ASSERT_EQ(told.size(), 1);
    EXPECT_EQ(told[0]["eas"]["easId"], "film.example.com");
    EXPECT_TRUE(ees::news(watching(), here.state, here, 10).empty());

    // A new feature of a server is no change of its availability; that it is out of service is.
    harbour["easFeats"] = {"video"};
    const auto better = ees::watched(watching(), at_tai("000001"), {registered("1", harbour)});
    harbour["status"] = "DISABLED";
    EXPECT_EQ(better.state.size(), 1);
    EXPECT_TRUE(here.state.contains(better.state.begin().key()));
    EXPECT_TRUE(
        ees::watched(watching(), at_tai("000001"), {registered("1", harbour)}).state.empty());
}

TEST(EesWatches, DynamicInformationIsWhatThePhoneAsksFor) {
    auto wanted = watching("EAS_DYNAMIC_INFO_CHANGE");
    wanted["easDynInfoFilter"]["dynInfoFilter"] = {
        {{"eecId", "game.example.com"}, {"easStatus", true}, {"easPt", true}}};
    auto film = kGame;
    film["easId"] = "film.example.com";
    const auto look = [&](const json& subscription, const json& game) {
        return ees::watched(
            subscription, json::object(), {registered("1", game), registered("2", film)});
    };
    const auto before = look(wanted, kGame);
    EXPECT_EQ(before.state.size(), 1) << "of the one it named";
    auto changed = kGame;
    changed["easFeats"] = {"video"};
    EXPECT_EQ(look(wanted, changed).state, before.state) << "it did not ask for features";
    changed["status"] = "DISABLED";
    const auto told = ees::news(wanted, before.state, look(wanted, changed), 10);
    ASSERT_EQ(told.size(), 1);
    EXPECT_EQ(told[0]["eas"], changed);

    // Without a filter: every part, and only the server that changed.
    wanted.erase("easDynInfoFilter");
    changed.erase("status");
    const auto all = ees::news(wanted, look(wanted, kGame).state, look(wanted, changed), 10);
    ASSERT_EQ(all.size(), 1);
    EXPECT_EQ(all[0]["eas"]["easId"], "game.example.com");
    // A new server has nothing that changed.
    EXPECT_TRUE(ees::news(wanted, json::object(), look(wanted, kGame), 10).empty());
}

TEST(EesWatches, WhatItCannotDoIsRefused) {
    EXPECT_FALSE(ees::watch_error(watching()));
    for (const auto& [name, value] :
         json{{"easEventType", "SOMETHING"},
              {"eecTriggerRequest", true},
              {"notificationDestination", "http://phone.test"},
              {"easDiscoveryFilter", servers({{"appGrpId", "x"}})},
              {"easDynInfoFilter", {{"dynInfoFilter", {{{"eecId", "game.example.com"}}}}}}}
             .items()) {
        auto wanted = watching();
        wanted[name] = value;
        EXPECT_TRUE(ees::watch_error(wanted)) << name;
    }
}

TEST(EesContexts, WhatGoesToTheNextServerComesBackTheSame) {
    ees::Client client{
        .owner = "af",
        .context_id = "ctx-1",
        .expires = std::nullopt,
        .content = {{"eecId", "phone-1"},
                    {"ueId", "msisdn-99970000101"},
                    {"acProfs", {{{"acId", "game-client"}}}},
                    {"eecSvcContSupp", {"EEC_INITIATED"}}},
        .used = {{"game-client",
                  {{"easId", "game.example.com"},
                   {"endPt", {{"fqdn", "edge1.example.com"}}},
                   {"ways", {"EEC_INITIATED"}},
                   {"group", "team-red"}}},
                 {"film-client",
                  {{"easId", "film.example.com"}, {"endPt", {{"fqdn", "edge1.example.com"}}}}}}};
    const auto context = ees::context_of(client, {"sub-1"}, nullptr);
    EXPECT_EQ(context["cntxId"], "ctx-1");
    EXPECT_EQ(context["e1Subs"], json::array({"sub-1"}));
    EXPECT_EQ(context["sessCntxs"]["sessCntxs"].size(), 2);
    ees::Client there{
        .owner = "", .context_id = "ctx-1", .expires = std::nullopt, .content = {}, .used = {}};
    ees::take_context(there, context);
    EXPECT_EQ(there.content, client.content);
    EXPECT_EQ(there.used, client.used);

    // Only one of its applications moves.
    const json one{{"sessCntxs",
                    {{{"easId", "game.example.com"}, {"endPt", {{"fqdn", "edge1.example.com"}}}}}}};
    const auto part = ees::context_of(client, json::array(), one);
    ASSERT_EQ(part["sessCntxs"]["sessCntxs"].size(), 1);
    EXPECT_EQ(part["sessCntxs"]["sessCntxs"][0]["acId"], "game-client");
    EXPECT_FALSE(ees::forget_sessions(client, one)) << "the film is here still";
    EXPECT_FALSE(client.used.contains("game-client"));
    auto film = one;
    film["sessCntxs"][0]["easId"] = "film.example.com";
    EXPECT_TRUE(ees::forget_sessions(client, film));
}

TEST(EesContexts, OnlyAPeerWithItsOwnTokenIsOne) {
    const auto peers = ees::parse_peers(
        {{{"ees_id", "ees-far"}, {"base_url", "https://far.test"}, {"caller", "nf-1"}},
         {{"ees_id", "ees-mute"}, {"base_url", "https://mute.test"}}});
    ASSERT_TRUE(peers.has_value());
    EXPECT_NE(ees::peer_of(*peers, "ees-far", "nf-1"), nullptr);
    EXPECT_EQ(ees::peer_of(*peers, "ees-far", "nf-2"), nullptr);
    EXPECT_EQ(ees::peer_of(*peers, "ees-mute", ""), nullptr);
    EXPECT_FALSE(ees::parse_peers({{{"ees_id", "a"}, {"base_url", "http://a.test"}}}).has_value());
}

TEST(EesPlaces, WhatItCannotDoIsRefused) {
    const json request{{"ueId", "msisdn-1"}};
    EXPECT_FALSE(ees::place_error(request));
    for (const auto& [name, value] : std::map<std::string, json>{
             {"gran", "TA_RA"}, {"locQos", json::object()}, {"ueId", "imsi-1"}}) {
        auto other = request;
        other[name] = value;
        EXPECT_TRUE(ees::place_error(other)) << name;
    }
    json events{{"ueId", "msisdn-1"},
                {"notificationDestination", "https://game.test"},
                {"eventReq", {{"immRep", true}, {"maxReportNbr", 2}}}};
    EXPECT_FALSE(ees::place_events_error(events));
    ees::PlaceWatch watch{.owner = "af", .expires = std::nullopt, .content = events};
    watch.reports = 1;
    EXPECT_FALSE(watch.over(std::chrono::system_clock::now()));
    watch.reports = 2;
    EXPECT_TRUE(watch.over(std::chrono::system_clock::now())) << "it wanted two reports";
    events["eventReq"]["notifMethod"] = "PERIODIC";
    EXPECT_TRUE(ees::place_events_error(events));
    events.erase("eventReq");
    events["notificationDestination"] = "http://game.test";
    EXPECT_TRUE(ees::place_events_error(events));
}

json quality() {
    return {{"easId", "game.example.com"},
            {"ueIpv4Addr", "10.45.0.7"},
            {"ipFlows", {"permit out ip from 198.51.100.7 to assigned"}},
            {"qosReference", "gaming"}};
}

TEST(EesQos, WhatItCannotDoIsRefusedAndTheRestGoesToTheCore) {
    EXPECT_FALSE(ees::qos_error(quality()));
    for (const auto& [name, value] :
         std::map<std::string, json>{{"ueId", "msisdn-1"},
                                     {"extGrpId", "team@example.com"},
                                     {"ueIpv6Addr", "2001:db8::1"},
                                     {"maxbrUl", "1 Mbps"},
                                     {"qosReference", ""},
                                     {"events", {"SESSION_TERMINATION"}},
                                     {"notificationDestination", "http://game.test"}}) {
        auto other = quality();
        other[name] = value;
        EXPECT_TRUE(ees::qos_error(other)) << name;
    }
    auto wanted = quality();
    wanted["altQosReference"] = {"video"};
    wanted["snssai"] = {{"sst", 1}};
    const auto core = ees::qos_for_core(wanted, "https://ees.test/1");
    EXPECT_EQ(core,
              (json{{"notificationDestination", "https://ees.test/1"},
                    {"ueIpv4Addr", "10.45.0.7"},
                    {"qosReference", "gaming"},
                    {"altQoSReferences", {"video"}},
                    {"snssai", {{"sst", 1}}},
                    {"flowInfo",
                     {{{"flowId", 1},
                       {"flowDescriptions", {"permit out ip from 198.51.100.7 to assigned"}}}}}}));
    EXPECT_EQ(ees::qos_fixed(quality(), wanted), "snssai");
}

TEST(EesClientNews, AServerLearnsOnlyOfClientsForItThatItAsksFor) {
    const json game{{"acId", "game-client"}, {"acType", "games"}, {"prefEcsps", {"operator"}}};
    const json registration{
        {"eecId", "phone-1"}, {"ueId", "msisdn-1"}, {"acProfs", {game, {{"acId", "bank-client"}}}}};
    const auto seen = [&](const json& filter) {
        json subscription = json::object();
        if (!filter.is_null()) {
            subscription["acFltrs"] = {{{"acIdsList", {"nobody"}}}, filter};
        }
        const auto out = ees::clients_for(subscription, kGame, registration);
        EXPECT_TRUE(out.empty() || out == json::array({game})) << out;
        return !out.empty();
    };
    EXPECT_TRUE(seen(nullptr)) << "the bank is not its business";
    EXPECT_TRUE(seen({{"acIdsList", {"game-client"}},
                      {"acTypesList", {"games"}},
                      {"ecspIdsList", {"operator"}},
                      {"ueIds", {"msisdn-1"}}}));
    EXPECT_FALSE(seen({{"acIdsList", {"bank-client"}}}));
    EXPECT_FALSE(seen({{"acTypesList", {"films"}}}));
    EXPECT_FALSE(seen({{"ecspIdsList", {"another"}}}));
    EXPECT_FALSE(seen({{"acIdsList", {"game-client"}}, {"ueIds", {"msisdn-2"}}}));

    json wanted{{"easId", "game.example.com"}, {"notificationDestination", "https://game.test"}};
    EXPECT_FALSE(ees::client_news_error(wanted));
    for (const auto& [name, value] :
         std::map<std::string, json>{{"notificationDestination", "http://game.test"},
                                     {"acFltrs", {{{"locInfs", json::object()}}}},
                                     {"trigCondParams", {"ANALYTICS_INFO"}},
                                     {"eventReq", {{"notifMethod", "PERIODIC"}}}}) {
        auto other = wanted;
        other[name] = value;
        EXPECT_TRUE(ees::client_news_error(other)) << name;
    }
}

// kGame with an address and the way to it.
json game_at(const char* address) {
    auto out = kGame;
    out["endPt"] = {{"ipv4Addrs", {address}}};
    out["appLocs"] = {
        {{"dnai", "harbour"}, {"routeInfo", {{"ipv4Addr", "192.0.2.1"}, {"portNumber", 2152}}}}};
    return out;
}
json phone(const char* gpsi) {
    return {{"gpsi", gpsi}};
}

TEST(EesInfluences, WhichPhonesAreLedAfterARequest) {
    const json who{{"requestorId", "game"}};
    const auto with = [&](json more) {
        more.update(who);
        return more;
    };
    const auto after = [](const json& before, const json& request) {
        return ees::influence_after(std::optional<json>(std::in_place, before), request);
    };
    const auto one = with({{"tgtUes", {phone("msisdn-1")}}});
    EXPECT_EQ(ees::influence_after(std::nullopt,
                                   with({{"tgtUes", {phone("msisdn-1"), phone("msisdn-1")}}})),
              one);
    EXPECT_EQ(after(one, {{"addTgtUes", {phone("msisdn-2")}}, {"deleTgtUes", {phone("msisdn-1")}}}),
              with({{"tgtUes", {phone("msisdn-2")}}}));
    const auto all = with({{"anyUe", true}});
    EXPECT_EQ(after(one, {{"anyUe", true}}), all) << "tgtUes goes";
    EXPECT_EQ(after(all, {{"addTgtUes", {phone("msisdn-1")}}}), one) << "anyUe goes";

    for (const auto& wrong :
         {json::object(),
          json{{"anyUe", false}},
          json{{"addTgtUes", {phone("msisdn-1")}}},
          json{{"anyUe", true}, {"tgtUes", {phone("msisdn-1")}}},
          json{{"tgtUes", json::array()}},
          json{{"tgtUes", {json::object()}}},
          json{{"tgtUes", {{{"edgeUeId", "x"}}}}},
          json{{"tgtUes", {{{"intGrpId", "x"}}}}},
          json{{"tgtUes", {{{"gpsi", "msisdn-1"}, {"extGrpId", "a@b"}}}}},
          json{{"tgtUes", {{{"ueIpAddr", {{"ipv6Prefix", "2001:db8::/64"}}}}}}}}) {
        EXPECT_FALSE(ees::influence_after(std::nullopt, with(wrong)).has_value()) << wrong;
    }
    EXPECT_FALSE(after(one, {{"deleTgtUes", {phone("msisdn-1")}}}).has_value()) << "nobody is left";
    EXPECT_FALSE(
        after(one, {{"addTgtUes", {phone("msisdn-2")}}, {"deleTgtUes", {phone("msisdn-2")}}})
            .has_value());
}

TEST(EesInfluences, WhatTheCoreIsAskedFor) {
    EXPECT_FALSE(ees::influence_traffic(kGame).has_value()) << "no address";
    auto nowhere = game_at("198.51.100.7");
    nowhere.erase("appLocs");
    EXPECT_FALSE(ees::influence_traffic(nowhere).has_value()) << "no way to it";
    const auto game = game_at("198.51.100.7");
    const auto traffic = ees::influence_traffic(game);
    ASSERT_TRUE(traffic.has_value());
    json expected{
        {"trafficRoutes", game["appLocs"]},
        {"trafficFilters",
         {{{"flowId", 1}, {"flowDescriptions", {"permit out ip from 198.51.100.7 to assigned"}}}}}};
    EXPECT_EQ(*traffic, expected);
    const auto asked = [&](const json& target, const char* name, const json& value) {
        auto want = expected;
        want[name] = value;
        EXPECT_EQ(ees::influence_for_core(*traffic, target), want);
        // The NEF reads it with the type of the API file.
        EXPECT_EQ(json(want.get<sbi_gen::TrafficInfluSub_TrafficInfluence>()), want);
    };
    asked(json::object(), "anyUeInd", true);
    asked(phone("msisdn-1"), "gpsi", "msisdn-1");
    asked({{"extGrpId", "team@example.com"}}, "externalGroupId", "team@example.com");
    asked({{"ueIpAddr", {{"ipv4Addr", "10.45.0.7"}}}}, "ipv4Addr", "10.45.0.7");
}

TEST(EesMoves, WhoIsTold) {
    ees::Listener listener{.owner = "af",
                           .ue_id = "msisdn-1",
                           .expires = std::nullopt,
                           .content = {{"eecId", "phone-1"},
                                       {"easIds", {"game.example.com"}},
                                       {"eventIds", "ACR_COMPLETE"},
                                       {"notificationDestination", "https://phone.test"}}};
    EXPECT_FALSE(ees::phone_events_error(listener.content));
    ees::PhoneNews news{.ue_id = "msisdn-1",
                        .eas_id = "game.example.com",
                        .ac_id = "game-client",
                        .event = "ACR_COMPLETE",
                        .content = {}};
    EXPECT_TRUE(ees::wants(ees::to_json(listener), news));
    listener.content["acIds"] = {"film-client"};
    EXPECT_FALSE(ees::wants(ees::to_json(listener), news)) << "of another application";
    listener.content.erase("acIds");
    news.ue_id = "msisdn-2";
    EXPECT_FALSE(ees::wants(ees::to_json(listener), news)) << "of another phone";
    listener.content["eventIds"] = "SOMETHING";
    EXPECT_TRUE(ees::phone_events_error(listener.content));

    const json events{{"eventSubscs", {{{"event", "ACT_START_STOP"}}, {{"event", "UP_PATH_CHG"}}}}};
    EXPECT_EQ(ees::events_not_told(events),
              (json::array({{{"event", "UP_PATH_CHG"},
                             {"failureCode", "3GPP_UP_PATH_CHANGE_MON_NOT_AVAILABLE"}}})));
}

json declaring(const char* type = nullptr) {
    json out{{"eecId", "phone-1"}, {"acId", "game-client"}, {"selEasIds", {"game.example.com"}}};
    if (type != nullptr) {
        out["reqType"] = type;
    }
    return out;
}

// ADR-1078
TEST(EesOverload, OnlyApplicationsThatAnEesMayMoveLeave) {
    const auto now = ees::Registrations::Clock::now();
    auto server = kGame;
    server["svcContSupp"] = {"SOURCE_EES_EXECUTED"};
    const std::vector<ees::Registrations::Registration> servers{
        {.id = "s", .owner = "asp", .profile = server, .expires = std::nullopt}};
    const json here{{"eesId", "here"}, {"svcContSupp", {"SOURCE_EES_EXECUTED"}}};
    std::map<std::string, json> clients;
    const auto add = [&](const char* id, bool movable, bool over = false) {
        ees::Client client{.owner = "phone",
                           .context_id = id,
                           .expires = now + std::chrono::seconds(over ? -1 : 60),
                           .content = {{"eecId", id}, {"ueId", "msisdn-1"}}};
        if (movable) {
            client.content["eecSvcContSupp"] = {"SOURCE_EES_EXECUTED"};
        }
        client.used["game"] = {{"easId", server["easId"]}, {"endPt", server["endPt"]}};
        clients[id] = ees::to_json(client);
    };
    add("a", false);
    add("b", true);
    add("c", true);
    add("d", true);
    add("e", true, true);
    const auto moving = [&](int ratio) {
        std::string out;
        for (const auto& one : ees::choose_movers(clients, servers, here, ratio, now)) {
            out += one.client_id;
        }
        return out;
    };
    EXPECT_EQ(moving(0), "");
    EXPECT_EQ(moving(25), "b") << "a quarter of the four that are there";
    EXPECT_EQ(moving(26), "bc");
    EXPECT_EQ(moving(100), "bcd") << "the first cannot be moved by this server";
    EXPECT_EQ(json::parse(ees::load_of(servers, clients, now)),
              (json{{"eesConn", 4},
                    {"eas", {{server["easId"], {{"easConn", 4}, {"available", true}}}}}}));
}

TEST(EesDeclarations, WhatMayBeTogether) {
    constexpr const char* kAnnounced = "ACR_SCENARIO_SELECTION_ANNOUNCEMENT";
    constexpr const char* kAsked = "ACR_SCENARIO_SELECTION_REQUEST";
    const json ways{"EEC_INITIATED"};
    const json place = json::array({{{"fqdn", "edge1.example.com"}}});
    const auto with = [](json request, const json& more) {
        request.update(more);
        return ees::declaration_error(request).has_value();
    };
    EXPECT_FALSE(with(declaring(), json::object()));
    EXPECT_FALSE(
        with(declaring(kAnnounced), {{"selAcrScenarios", ways}, {"selEasEndPoints", place}}));
    EXPECT_TRUE(with(declaring(kAnnounced), {{"selAcrScenarios", ways}})) << "NOTE 1: the address";
    EXPECT_FALSE(with(declaring(kAsked), {{"eecSvcContSupp", ways}, {"selAcrScenarios", ways}}));
    EXPECT_TRUE(with(declaring(), {{"eecSvcContSupp", ways}})) << "NOTE 2";
    EXPECT_FALSE(with(declaring("EAS_SELECTION"), {{"appGrpId", "team"}}));
    EXPECT_TRUE(with(declaring(kAsked), {{"appGrpId", "team"}})) << "NOTE 4";
    EXPECT_TRUE(with(declaring("SOMETHING"), json::object()));
    EXPECT_TRUE(with(declaring(), {{"eecId", ""}}));
    EXPECT_TRUE(with(declaring(), {{"selEasIds", {"a", "b"}}}));
}

TEST(EesDeclarations, AllHaveToSupportAWayOfMoving) {
    const json ees{{"svcContSupp", {"EEC_INITIATED", "SOURCE_EES_EXECUTED"}}};
    const json eas{{"svcContSupp", {"SOURCE_EES_EXECUTED", "EEC_INITIATED", "SOURCE_EAS_DECIDED"}}};
    auto request = declaring();
    EXPECT_TRUE(ees::common_ways(request, ees, eas).empty()) << "the EEC says that it cannot";
    request["eecSvcContSupp"] = {"SOURCE_EAS_DECIDED", "SOURCE_EES_EXECUTED", "EEC_INITIATED"};
    EXPECT_EQ(ees::common_ways(request, ees, eas), (json{"SOURCE_EES_EXECUTED", "EEC_INITIATED"}));
    request["acProf"] = {{"acId", "game-client"}, {"acSvcContSupp", {"EEC_INITIATED"}}};
    EXPECT_EQ(ees::common_ways(request, ees, eas), json::array({"EEC_INITIATED"}));
    EXPECT_TRUE(ees::common_ways(request, json::object(), eas).empty());
    EXPECT_TRUE(ees::common_ways(request, ees, json::object()).empty());
}

class Ees : public ::testing::Test {
protected:
    static http2::TlsConfig tls_of(const char* nf) {
        return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
                .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
                .verify = {}};
    }

    Ees() : bss_server_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        bss.add_routes(bss_server_);
        add_nef_and_phone();
        bss_server_.start();
        for (int i = 0; i < 3; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~Ees() override {
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    void SetUp() override {
        const char* env = std::getenv("EES_REDIS_URL");
        const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
        try {
            sw::redis::Redis redis(url);
            std::vector<std::string> keys;
            redis.keys("ees-test*", std::back_inserter(keys));
            for (const auto& key : keys) {
                redis.del(key);
            }
        } catch (const std::exception&) {
            GTEST_SKIP() << "no Valkey at " << url;
        }
    }
    void start(const std::function<void(json&)>& change = [](json&) {}) {
        std::ifstream in(EES_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["state_name"] = "ees-test";
        auto& charging = cfg["edge_charging"];
        charging["enabled"] = true;
        charging["mode"] = "IEC";
        charging["timeout_ms"] = 20000; // a sanitizer build on a busy machine is slow
        charging["registration_rating_group"] = 7;
        charging["discovery_rating_group"] = 7;
        charging["relocation_rating_group"] = 7;
        charging["relocation_status_rating_group"] = 7;
        charging["relocation_events_rating_group"] = 7;
        charging["location_rating_group"] = 7;
        charging["session_with_qos_rating_group"] = 7;
        charging["client_information_rating_group"] = 7;
        change(cfg);
        std::ofstream(config) << cfg.dump(2);
        if (!nrf_.has_value()) {
            nrf_.emplace(NRF_PATH);
            nf_test::wait_tcp_listening(7777);
            nf_test::register_test_nf("6c9e5f3a-1d2b-4c8e-9a10-0000000010e1", "NEF");
            const auto bss_base = "https://127.0.0.1:" + std::to_string(bss_server_.local_port());
            ::setenv("CHF_PRODUCT_CATALOG_BASE", bss_base.c_str(), 1);
            ::setenv("CHF_BALANCE_MANAGEMENT_BASE", bss_base.c_str(), 1);
            chf_.emplace(CHF_PATH);
            ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
            ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
            ASSERT_TRUE(nf_test::wait_registered("CHF", "nchf-convergedcharging"));
        }
        ees_restart();
        // Tokens for two application servers.
        ASSERT_TRUE(nf_test::wait_registered("AF", "eees-easregistration"));
        mine = token_of(nf_test::kTestAfInstanceId);
        other = token_of(kOtherAf);
        ASSERT_FALSE(mine.empty());
        ASSERT_FALSE(other.empty());
        // The EES has its own token once a registration is charged.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                auto profile = kGame;
                profile["easId"] = "first";
                const auto resp = call("POST", kRegistrations, {{"easProf", profile}});
                return resp.status == 201 && call("DELETE", path_of(resp)).status == 204;
            },
            20s));
        ASSERT_TRUE(nf_test::wait_until_ready([this] { return bss.spent() > 0.0; }, 10s));
        spent_at_start = bss.spent();
    }

    void ees_restart() {
        ees_.reset();
        ::setenv("EES_CONFIG_FILE", config.c_str(), 1);
        ees_.emplace(EES_PATH);
        ::unsetenv("EES_CONFIG_FILE");
        nf_test::wait_tcp_listening(7845);
        // The client may still hold the connection to the one that ended. Only a GET is asked again
        // on a new one (ADR-1039).
        call("GET", kRegistrations);
    }

    static std::string token_of(const std::string& instance_id) {
        nf_test::register_test_nf(instance_id, "AF");
        http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" + instance_id +
                   "&scope=eees-easregistration%20eees-easdiscovery%20eees-eecregistration%20"
                   "eees-easinfoprov%20eees-eeccontextreloc%20"
                   "eees-appctxtreloc%20eees-acrevents%20eees-acrmgntevent%20eees-acrstatus-update%"
                   "20eees-uelocation%20eees-cea%20eees-tie%20eees-appclientinformation%20eees-"
                   "session-with-"
                   "qos%20eees-ueidentifier&"
                   "targetNfType=AF";
        const auto resp = nf_test::test_af_client().send(req);
        return resp.has_value() && resp->status == 200
                   ? json::parse(resp->body).at("access_token").get<std::string>()
                   : "";
    }
    http2::ClientResponse call(const std::string& method,
                               const std::string& path,
                               const json& body = nullptr,
                               std::optional<std::string> token = std::nullopt,
                               const std::string& type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = kBase + path;
        const auto used = token.value_or(mine);
        if (!used.empty()) {
            req.headers.emplace("authorization", "Bearer " + used);
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        if (!resp.has_value()) {
            http2::ClientResponse none;
            none.body = method + " " + path + ": " + resp.error();
            std::cerr << none.body << '\n';
            return none;
        }
        return *resp;
    }
    static std::string path_of(const http2::ClientResponse& created) {
        const auto it = created.headers.find("location");
        return it == created.headers.end() ? "" : it->second.substr(std::string(kBase).size());
    }
    http2::ClientResponse add(json profile, std::optional<std::string> token = std::nullopt) {
        return call("POST", kRegistrations, {{"easProf", std::move(profile)}}, std::move(token));
    }
    http2::ClientResponse discover(const json& request) {
        return call("POST", "/eees-easdiscovery/v1/eas-profiles/request-discovery", request);
    }
    // The NEF says at once where a phone is, and has the address for what comes later.
    void add_nef_and_phone() {
        bss_server_.add_route("POST",
                              "/3gpp-monitoring-event/v1/{af}/subscriptions",
                              [this](const http2::Request& req) {
                                  auto body = json::parse(req.body);
                                  const std::lock_guard lock(mutex_);
                                  const auto id = std::to_string(++asked_);
                                  if (body.at("monitoringType") == "LOCATION_REPORTING") {
                                      body["monitoringEventReport"] = {
                                          {"monitoringType", "LOCATION_REPORTING"},
                                          {"locationInfo", {{"userLocation", at_tai("000001")}}}};
                                      if (!body.contains("maximumNumberOfReports")) {
                                          follow_uri_ = body.at("notificationDestination");
                                      }
                                  }
                                  open_[id] = body;
                                  auto resp = http2::Response::json(201, body.dump());
                                  resp.headers.emplace(
                                      "location",
                                      "/3gpp-monitoring-event/v1/af/subscriptions/" + id);
                                  return resp;
                              });
        bss_server_.add_route("DELETE",
                              "/3gpp-monitoring-event/v1/{af}/subscriptions/{id}",
                              [this](const http2::Request& req) {
                                  const std::lock_guard lock(mutex_);
                                  http2::Response resp;
                                  resp.status =
                                      open_.erase(req.path_params.at("id")) != 0 ? 204 : 404;
                                  return resp;
                              });
        const auto order = [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            if (!refuse_quality_.empty()) {
                return http2::Response::json(403, json{{"cause", refuse_quality_}}.dump());
            }
            ordered_ = json::parse(req.body);
            auto resp = http2::Response::json(req.method == "POST" ? 201 : 200, req.body);
            resp.headers.emplace("location", "/3gpp-as-session-with-qos/v1/af/subscriptions/q1");
            return resp;
        };
        bss_server_.add_route("POST", "/3gpp-as-session-with-qos/v1/{af}/subscriptions", order);
        bss_server_.add_route("PUT", "/3gpp-as-session-with-qos/v1/af/subscriptions/q1", order);
        bss_server_.add_route("DELETE",
                              "/3gpp-as-session-with-qos/v1/af/subscriptions/q1",
                              [this](const http2::Request&) {
                                  const std::lock_guard lock(mutex_);
                                  ordered_ = nullptr;
                                  http2::Response resp;
                                  resp.status = 204;
                                  return resp;
                              });
        const auto lead = [this](const http2::Request& req) {
            const auto body = json::parse(req.body);
            const std::lock_guard lock(mutex_);
            if (nef_is_down_) {
                return http2::Response::json(503, "{}");
            }
            if (body.value("gpsi", "") == "msisdn-nobody") {
                return http2::Response::json(404, json{{"cause", "USER_NOT_FOUND"}}.dump());
            }
            const auto given = req.path_params.find("id");
            const auto id =
                given != req.path_params.end() ? given->second : std::to_string(++asked_to_lead_);
            led_[id] = body;
            auto resp = http2::Response::json(given != req.path_params.end() ? 200 : 201, req.body);
            resp.headers.emplace("location", "/3gpp-traffic-influence/v1/af/subscriptions/" + id);
            return resp;
        };
        bss_server_.add_route("POST", "/3gpp-traffic-influence/v1/{af}/subscriptions", lead);
        bss_server_.add_route("PUT", "/3gpp-traffic-influence/v1/{af}/subscriptions/{id}", lead);
        bss_server_.add_route("DELETE",
                              "/3gpp-traffic-influence/v1/{af}/subscriptions/{id}",
                              [this](const http2::Request& req) {
                                  const std::lock_guard lock(mutex_);
                                  http2::Response resp;
                                  resp.status = nef_is_down_                                ? 503
                                                : led_.erase(req.path_params.at("id")) != 0 ? 204
                                                                                            : 404;
                                  return resp;
                              });
        bss_server_.add_route("POST", "/3gpp-ueid/v1/retrieve", [](const http2::Request& req) {
            const auto asked = json::parse(req.body);
            if (asked["ueIpAddr"]["ipv4Addr"] != "10.45.0.7") {
                return http2::Response::json(404, json{{"cause", "UE_NOT_FOUND"}}.dump());
            }
            return http2::Response::json(
                200,
                json{{"externalId", "for-" + asked["afId"].get<std::string>() + "@op.test"}}
                    .dump());
        });
        // Another EES, which knows one phone.
        bss_server_.add_route(
            "GET", "/eees-eeccontextreloc/v1/eec-contexts", [this](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                asked_context_ = req.query_params.find("eec-cntx-id")->second + " for " +
                                 req.query_params.find("ees-id")->second;
                return http2::Response::json(200, theirs_.dump());
            });
        bss_server_.add_route(
            "POST", "/eees-eeccontextreloc/v1/eec-contexts", [this](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                pushed_ = json::parse(req.body);
                return http2::Response::json(200, theirs_.dump());
            });
        // The ECS, and the discovery of that EES.
        bss_server_.add_route(
            "POST", "/eecs-eesregistration/v1/registrations", [this](const http2::Request& req) {
                auto resp = http2::Response::json(201, req.body);
                resp.headers.emplace("location",
                                     outside() + "/eecs-eesregistration/v1/registrations/1");
                return resp;
            });
        bss_server_.add_route(
            "GET", "/eecs-targeteesdiscovery/v1/ees-profiles", [this](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                asked_sites_ = req.query_params.find("ue-id")->second;
                json sites = json::array();
                for (const char* id : {"ees-stranger", "ees-far"}) {
                    sites.push_back(
                        {{"eesId", id}, {"endPt", {{"uri", outside()}}}, {"eecRegConf", true}});
                }
                return http2::Response::json(
                    200,
                    json{{"ednCnfgInfo", {{{"ednConInfo", json::object()}, {"eess", sites}}}}}
                        .dump());
            });
        bss_server_.add_route(
            "POST",
            "/eees-easdiscovery/v1/eas-profiles/request-discovery",
            [this](const http2::Request&) {
                const std::lock_guard lock(mutex_);
                http2::Response none;
                none.status = 204;
                return far_server_.is_null()
                           ? none
                           : http2::Response::json(
                                 200, json{{"discoveredEas", {{{"eas", far_server_}}}}}.dump());
            });
        bss_server_.add_route("POST", "/eees-cea/v1/declare", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            http2::Response resp;
            resp.status = far_is_down_ ? 503 : 204;
            if (!far_is_down_) {
                announced_.push_back(json::parse(req.body));
            }
            return resp;
        });
        bss_server_.add_route(
            "POST", "/eees-acr-param/v1/send-acrparamsinfo", [this](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                details_ = json::parse(req.body);
                http2::Response resp;
                resp.status = 204;
                return resp;
            });
        bss_server_.add_route(
            "POST", "/ecas-selected-ees/v1/declare", [this](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                to_cloud_.push_back(json::parse(req.body));
                http2::Response resp;
                resp.status = 204;
                return resp;
            });
        bss_server_.add_route("POST", "/server", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            told_server_.push_back(json::parse(req.body));
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        bss_server_.add_route("POST", "/phone", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            told_.push_back(json::parse(req.body));
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
    }
    std::string outside() const {
        return "https://127.0.0.1:" + std::to_string(bss_server_.local_port());
    }
    // What the core leads to a server: the phones, and the address it is at.
    std::set<std::string> led() {
        const std::lock_guard lock(mutex_);
        std::set<std::string> out;
        for (const auto& [id, sub] : led_) {
            out.insert((sub.contains("anyUeInd") ? "all" : sub.value("gpsi", "?")) + " " +
                       sub["trafficFilters"][0]["flowDescriptions"][0].get<std::string>());
        }
        return out;
    }
    void far_is_down(bool down) {
        const std::lock_guard lock(mutex_);
        far_is_down_ = down;
    }
    std::vector<json> announced() {
        const std::lock_guard lock(mutex_);
        return announced_;
    }
    void nef_is_down(bool down) {
        const std::lock_guard lock(mutex_);
        nef_is_down_ = down;
    }
    std::vector<json> told() {
        const std::lock_guard lock(mutex_);
        return told_;
    }
    bool told_times(std::size_t times) {
        return nf_test::wait_until_ready([&] { return told().size() >= times; }, 15s);
    }
    std::string follow_uri() {
        const std::lock_guard lock(mutex_);
        return follow_uri_;
    }
    std::size_t open_at_nef() {
        const std::lock_guard lock(mutex_);
        return open_.size();
    }
    bool settles_at(int events) {
        const auto there = [&] {
            return std::abs(bss.spent() - spent_at_start - events * kOne) < 1e-6 &&
                   std::abs(bss.held()) < 1e-6;
        };
        if (!nf_test::wait_until_ready(there, 10s)) {
            ADD_FAILURE() << "spent " << bss.spent() - spent_at_start << ", held " << bss.held();
            return false;
        }
        std::this_thread::sleep_for(300ms);
        return there();
    }

    static constexpr const char* kOtherAf = "6c9e5f3a-1d2b-4c8e-9a10-000000000927";
    nf_test::ScriptedBss bss{7, kOne};
    double spent_at_start = 0.0;
    std::string mine, other;
    http2::Client client{tls_of("hello-nf")};
    const std::string config = std::string(::testing::TempDir()) + "ees.json";

private:
    std::map<std::string, json> open_; // subscriptions at the NEF
    std::string follow_uri_;

protected:
    std::mutex mutex_;
    json theirs_; // the EECContext at another EES
    std::string asked_context_;
    json pushed_;                // EECContextPush
    json details_;               // ACRParamsInfo
    std::vector<json> to_cloud_; // SelEESDecInfo
    std::vector<json> to_cloud() {
        const std::lock_guard lock(mutex_);
        return to_cloud_;
    }
    std::string asked_sites_;
    json ordered_;                    // AsSessionWithQoSSubscription
    std::map<std::string, json> led_; // subscriptions to TrafficInfluence, by their ID
    int asked_to_lead_ = 0;
    bool nef_is_down_ = false;
    bool far_is_down_ = false;
    std::vector<json> announced_;
    std::string refuse_quality_;
    json ordered() {
        const std::lock_guard lock(mutex_);
        return ordered_;
    }
    json far_server_; // EASProfile
    std::vector<json> told_server_;
    std::vector<json> told_server() {
        const std::lock_guard lock(mutex_);
        return told_server_;
    }

private:
    int asked_ = 0;
    std::vector<json> told_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server bss_server_;
    std::vector<std::thread> threads_;
    std::optional<nf_test::SpawnedProcess> nrf_, chf_, ees_;
};

TEST_F(Ees, AServerRegistersAPhoneFindsItAndTheProviderPaysForBoth) {
    start();
    const auto created = add(kGame);
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_EQ(json::parse(created.body).at("easProf"), kGame);
    EXPECT_TRUE(settles_at(1));

    auto request = asking(servers({{"easId", "game.example.com"}}));
    request["ueId"] = "msisdn-99970000101";
    const auto found = discover(request);
    ASSERT_EQ(found.status, 200) << found.body;
    const auto list = json::parse(found.body).at("discoveredEas");
    ASSERT_EQ(list.size(), 1);
    EXPECT_EQ(list[0].at("eas"), kGame);
    EXPECT_TRUE(list[0].contains("lifeTime"));
    EXPECT_TRUE(settles_at(2));

    EXPECT_EQ(discover(asking(servers({{"easId", "map.example.com"}}))).status, 204);
    EXPECT_EQ(call("DELETE", path_of(created)).status, 204);
    EXPECT_EQ(discover(request).status, 204);
    EXPECT_TRUE(settles_at(2)) << "nothing found, nothing to pay";
}

TEST_F(Ees, AClientRegistersBeforeItMayLookForServers) {
    start([](json& cfg) { cfg["ecs"]["profile"]["eecRegConf"] = true; });
    ASSERT_EQ(add(kGame).status, 201);
    ASSERT_TRUE(settles_at(1));
    const auto refused = discover(asking());
    EXPECT_EQ(refused.status, 403);
    EXPECT_EQ(json::parse(refused.body).at("cause"), "REGISTRATION_REQUIRED");

    json phone{{"eecId", "phone-1"},
               {"ueId", "msisdn-99970000101"},
               {"easSelReqInd", true},
               {"ueMobilityReq", true},
               {"acProfs", json::array({{{"acId", "map-client"}}})}};
    const auto nothing = call("POST", kClients, phone);
    EXPECT_EQ(nothing.status, 404) << "no server for any of its applications";
    EXPECT_EQ(json::parse(nothing.body).at("cause"), "RESOURCE_NOT_FOUND");
    phone["acProfs"].push_back({{"acId", "game-client"}});
    const auto created = call("POST", kClients, phone);
    ASSERT_EQ(created.status, 201) << created.body;
    const auto got = json::parse(created.body);
    EXPECT_EQ(got.at("unfulfillAcProfs"),
              json::array({{{"acId", "map-client"}, {"reason", "EAS_NOT_AVAILABLE"}}}));
    EXPECT_EQ(got.at("discoveredEas").at(0).at("eas"), kGame);
    EXPECT_TRUE(got.contains("expTime"));
    EXPECT_FALSE(got.at("eecCntxId").get<std::string>().empty());
    EXPECT_FALSE(got.contains("ueMobilityReq")) << "nobody follows it";
    EXPECT_TRUE(settles_at(1)) << "the registration of a client costs nothing";
    EXPECT_EQ(discover(asking()).status, 200);
    EXPECT_TRUE(settles_at(2));

    const auto path = path_of(created);
    const auto patch = [&](const json& body, const char* type = "application/merge-patch+json") {
        return call("PATCH", path, body, std::nullopt, type);
    };
    const json only_games{{"acProfs", json::array({{{"acId", "game-client"}}})}};
    EXPECT_EQ(patch(only_games, "application/json").status, 415);
    const auto patched = patch(only_games);
    ASSERT_EQ(patched.status, 200) << patched.body;
    EXPECT_FALSE(json::parse(patched.body).contains("unfulfillAcProfs"));
    EXPECT_EQ(json::parse(patched.body).at("eecCntxId"), got.at("eecCntxId"));
    auto renamed = phone;
    renamed["eecId"] = "phone-2";
    EXPECT_EQ(call("PUT", path, renamed).status, 400);
    EXPECT_EQ(call("PUT", path, phone, other).status, 403);
    ees_restart();
    EXPECT_EQ(call("PUT", path, phone).status, 200) << "it is known after a restart";
    const auto soon = sbi_core::format_rfc3339(std::chrono::system_clock::now() + 2s);
    ASSERT_EQ(patch({{"expTime", soon}}).status, 200);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return discover(asking()).status == 403; }, 10s));
    EXPECT_EQ(call("DELETE", path).status, 404) << "it was not renewed";
    const auto again = call("POST", kClients, phone);
    ASSERT_EQ(again.status, 201);
    EXPECT_EQ(call("DELETE", path_of(again)).status, 204);
    EXPECT_EQ(discover(asking()).status, 403);
}

TEST_F(Ees, AProviderWithoutCreditIsNotServed) {
    start();
    const auto created = add(kGame);
    ASSERT_EQ(created.status, 201);
    ASSERT_TRUE(settles_at(1));
    bss.credit = bss.spent();
    auto map = kGame;
    map["easId"] = "map.example.com";
    const auto refused = add(map);
    EXPECT_EQ(refused.status, 403);
    EXPECT_EQ(json::parse(refused.body).at("cause"), "QUOTA_EXCEEDED");
    EXPECT_EQ(discover(asking()).status, 204) << "its server is not shown";
    EXPECT_TRUE(settles_at(1));
    bss.credit = 10.0;
    const auto found = discover(asking());
    ASSERT_EQ(found.status, 200);
    EXPECT_EQ(json::parse(found.body).at("discoveredEas").size(), 1) << "the map was not stored";
}

TEST_F(Ees, AfterwardsItIsReportedWithoutWaitingForTheChf) {
    start([](json& cfg) { cfg["edge_charging"]["mode"] = "PEC"; });
    ASSERT_EQ(add(kGame).status, 201);
    EXPECT_TRUE(settles_at(1));
    EXPECT_EQ(discover(asking()).status, 200);
    EXPECT_TRUE(settles_at(2));
}

TEST_F(Ees, ARegistrationIsItsOwnersAndLivesUntilItsTime) {
    start([](json& cfg) { cfg["registration_max_lifetime_seconds"] = 3600; });
    const auto created = add(kGame);
    ASSERT_EQ(created.status, 201);
    const auto path = path_of(created);
    EXPECT_TRUE(json::parse(created.body).contains("expTime")) << "the EES has a limit";

    const json same{{"easProf", kGame}};
    EXPECT_EQ(call("GET", path, nullptr, other).status, 403);
    EXPECT_EQ(call("PUT", path, same, other).status, 403);
    EXPECT_EQ(call("DELETE", path, nullptr, other).status, 403);
    EXPECT_EQ(call("GET", path, nullptr, "").status, 401);
    EXPECT_EQ(call("GET", std::string(kRegistrations) + "/none").status, 404);

    auto changed = kGame;
    changed["endPt"] = {{"fqdn", "edge2.example.com"}};
    const auto put = call("PUT", path, {{"easProf", changed}});
    ASSERT_EQ(put.status, 200) << put.body;
    EXPECT_EQ(json::parse(call("GET", path).body).at("easProf"), changed);
    auto renamed = kGame;
    renamed["easId"] = "map.example.com";
    EXPECT_EQ(call("PUT", path, {{"easProf", renamed}}).status, 400);

    const auto patch = [&](const json& body) {
        return call("PATCH", path, body, std::nullopt, "application/merge-patch+json");
    };
    EXPECT_EQ(call("PATCH", path, same).status, 415);
    EXPECT_EQ(patch({{"expTime", "2020-01-01T00:00:00Z"}}).status, 400);
    const auto soon =
        sbi_core::format_rfc3339(std::chrono::system_clock::now() + std::chrono::seconds(3));
    const auto patched = patch({{"expTime", soon}});
    ASSERT_EQ(patched.status, 200) << patched.body;
    EXPECT_EQ(json::parse(patched.body).at("easProf"), changed) << "only the time was changed";

    // It is still there after a restart, and gone when its time is over.
    ees_restart();
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return call("GET", path).status == 404; }, 10s));
    EXPECT_EQ(discover(asking()).status, 204);
    EXPECT_TRUE(settles_at(1)) << "changes cost nothing";
}

TEST_F(Ees, OnlyWhoMayActForAProviderRegistersItsServers) {
    start([](json& cfg) {
        cfg["providers"] = {{"asp-games", {std::string(nf_test::kTestAfInstanceId)}}};
    });
    EXPECT_EQ(add(kGame).status, 201);
    EXPECT_EQ(add(kGame, other).status, 403);
    auto unknown = kGame;
    unknown.erase("provId");
    EXPECT_EQ(add(unknown).status, 403);
    auto wrong = kGame;
    wrong["endPt"] = json::object();
    EXPECT_EQ(add(wrong).status, 400);
    EXPECT_EQ(discover(asking(servers({{"appGrpId", "x"}}))).status, 400);
    EXPECT_EQ(discover({{"requestorId", {{"eecId", "a"}, {"easId", "b"}}}}).status, 400);
    EXPECT_TRUE(settles_at(1));
}

TEST_F(Ees, ASubscriberIsToldWhenServersComeAndGoAndWhenItMoves) {
    start([this](json& cfg) { cfg["nef_base_url"] = outside(); });
    constexpr const char* kWatches = "/eees-easdiscovery/v1/subscriptions";
    auto harbour = kGame;
    harbour["svcArea"]["topServAr"]["tais"] = json::array({tai("000001")});
    ASSERT_EQ(add(harbour).status, 201);
    auto wanted = watching();
    EXPECT_EQ(call("POST", kWatches, wanted, "").status, 401);
    wanted["easEventType"] = "SOMETHING";
    EXPECT_EQ(call("POST", kWatches, wanted).status, 400);
    wanted = watching();
    wanted["notificationDestination"] = outside() + "/phone";
    const auto created = call("POST", kWatches, wanted);
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_TRUE(
        json::parse(created.body).contains("expTime")); // "shall include the expiration time"
    const auto path = path_of(created);
    EXPECT_EQ(call("PATCH", path, {{"easEventType", "EAS_AVAILABILITY_CHANGE"}}).status, 415);
    EXPECT_EQ(call("DELETE", path, nullptr, other).status, 403);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !follow_uri().empty(); }, 15s));
    EXPECT_TRUE(told().empty()) << "nothing has changed";

    // A second server comes.
    auto film = kGame;
    film["easId"] = "film.example.com";
    const auto second = add(film);
    ASSERT_EQ(second.status, 201);
    ASSERT_TRUE(told_times(1));
    EXPECT_EQ(told()[0].at("subId"), path.substr(path.rfind('/') + 1));
    EXPECT_EQ(told()[0].at("eventType"), "EAS_AVAILABILITY_CHANGE");
    EXPECT_EQ(told()[0].at("discoveredEas").size(), 2);

    // The phone leaves the harbour.
    http2::ClientRequest report;
    report.method = "POST";
    report.url = follow_uri();
    report.headers.emplace("content-type", "application/json");
    report.body = json{{"monitoringEventReports",
                        {{{"monitoringType", "LOCATION_REPORTING"},
                          {"locationInfo", {{"userLocation", at_tai("000002")}}}}}}}
                      .dump();
    const auto taken = client.send(report);
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(taken->status, 204);
    ASSERT_TRUE(told_times(2));
    ASSERT_EQ(told()[1].at("discoveredEas").size(), 1);
    EXPECT_EQ(told()[1]["discoveredEas"][0]["eas"]["easId"], "film.example.com");

    // Now it wants to hear of changes of the server itself, also after a restart of the EES.
    ASSERT_EQ(call("PATCH",
                   path,
                   {{"easEventType", "EAS_DYNAMIC_INFO_CHANGE"}},
                   std::nullopt,
                   "application/merge-patch+json")
                  .status,
              200);
    ees_restart();
    film["easFeats"] = {"video"};
    ASSERT_EQ(call("PUT", path_of(second), {{"easProf", film}}).status, 200);
    ASSERT_TRUE(told_times(3));
    EXPECT_EQ(told()[2]["discoveredEas"][0]["eas"], film);

    EXPECT_EQ(call("DELETE", path).status, 204);
    EXPECT_EQ(call("DELETE", path).status, 404);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return open_at_nef() == 0; }, 15s))
        << "the phone is not followed any more";
    EXPECT_TRUE(settles_at(2)) << "two registrations; news cost nothing";
}

TEST_F(Ees, AClientTellsWhichServerItUses) {
    constexpr const char* kDeclare = "/eees-easinfoprov/v1/declare";
    start([](json& cfg) {
        cfg["ecs"]["profile"]["eecRegConf"] = true;
        cfg["ecs"]["profile"]["svcContSupp"] = {"EEC_INITIATED"};
    });
    ASSERT_EQ(add(kGame).status, 201);
    EXPECT_EQ(call("POST", kDeclare, declaring(), "").status, 401);
    EXPECT_EQ(call("POST", kDeclare, declaring()).status, 403) << "it has to register first";
    ASSERT_EQ(call("POST", kClients, {{"eecId", "phone-1"}}).status, 201);

    // It has the name of the server only: where it is.
    const auto where = call("POST", kDeclare, declaring());
    ASSERT_EQ(where.status, 200) << where.body;
    EXPECT_EQ(json::parse(where.body).at("instEasInfo").at("eas"), kGame);
    auto known = declaring();
    known["selEasEndPoints"] = json::array({kGame["endPt"]});
    EXPECT_EQ(call("POST", kDeclare, known).status, 204);
    known["selEasEndPoints"] = json::array({{{"fqdn", "gone.example.com"}}});
    EXPECT_EQ(call("POST", kDeclare, known).status, 404);

    // How the application moves later.
    auto asked = declaring("ACR_SCENARIO_SELECTION_REQUEST");
    asked["selEasEndPoints"] = json::array({kGame["endPt"]});
    asked["eecSvcContSupp"] = {"SOURCE_EAS_DECIDED", "EEC_INITIATED"};
    const auto ways = call("POST", kDeclare, asked);
    ASSERT_EQ(ways.status, 200) << ways.body;
    EXPECT_EQ(json::parse(ways.body), (json{{"selAcrScenarioList", {"EEC_INITIATED"}}}));

    auto group = declaring("EAS_SELECTION");
    group["appGrpId"] = "team-red";
    EXPECT_EQ(call("POST", kDeclare, group).status, 503) << "nobody keeps the common server";
    EXPECT_TRUE(settles_at(1)) << "a declaration costs nothing";
}

TEST_F(Ees, AClientComesFromAnotherServerAndGoesToTheNext) {
    constexpr const char* kContexts = "/eees-eeccontextreloc/v1/eec-contexts";
    start([this](json& cfg) {
        cfg["ecs"]["profile"]["eesId"] = "ees-here";
        cfg["ecs"]["profile"]["eecRegConf"] = true;
        cfg["ecs"]["profile"]["svcContSupp"] = {"EEC_INITIATED"};
        cfg["peer_ees"] = {{{"ees_id", "ees-far"},
                            {"base_url", outside()},
                            {"caller", std::string(nf_test::kTestAfInstanceId)}}};
    });
    ASSERT_EQ(add(kGame).status, 201);
    const json session{{"acId", "game-client"},
                       {"easId", "game.example.com"},
                       {"endPt", {{"fqdn", "far.example.com"}}},
                       {"acrList", {"EEC_INITIATED"}}};
    const json context{{"eecId", "phone-1"},
                       {"cntxId", "ctx-far"},
                       {"ueId", "msisdn-99970000101"},
                       {"acProfs", {{{"acId", "game-client"}}}},
                       {"sessCntxs", {{"sessCntxs", {session}}}},
                       {"eecSrvContSupp", {{"srvContSupp", false}}}};
    theirs_ = context;
    // The phone brings the ID of its context, TS 23.558 8.9.2.2. The address is not used: this EES
    // knows its peers.
    const auto came = call("POST",
                           kClients,
                           {{"eecId", "phone-1"},
                            {"eecCntxId", "ctx-far"},
                            {"srcEesId", "ees-far"},
                            {"endPt", {{"uri", "https://wrong.test"}}}});
    ASSERT_EQ(came.status, 201) << came.body;
    EXPECT_EQ(asked_context_, "ctx-far for ees-here");
    const auto here = json::parse(came.body);
    EXPECT_EQ(here["ueId"], "msisdn-99970000101") << "from the other EES";
    const auto id = here["eecCntxId"].get<std::string>();
    EXPECT_NE(id, "ctx-far");

    // It goes on: the next EES asks here.
    const auto ask = std::string(kContexts) + "?ees-id=ees-far&eec-cntx-id=";
    EXPECT_EQ(call("GET", ask + id, nullptr, other).status, 403) << "not the token of that EES";
    EXPECT_EQ(call("GET", ask + "ctx-far").status, 404);
    EXPECT_EQ(call("GET", kContexts).status, 400);
    const auto given = call("GET", ask + id);
    ASSERT_EQ(given.status, 200) << given.body;
    auto same = context;
    same["cntxId"] = id;
    EXPECT_EQ(json::parse(given.body), same);

    // Another one is brought here, with a server that it will use.
    auto pushed = context;
    pushed["eecId"] = "phone-2";
    pushed["cntxId"] = "ctx-2";
    pushed["eecSrvContSupp"] = {{"srvContSupp", true},
                                {"acrScenarios", {"SOURCE_EAS_DECIDED", "EEC_INITIATED"}}};
    json push{{"eesId", "ees-far"},
              {"eecCntx", pushed},
              {"tgtEas", kGame["endPt"]},
              {"acrScenariosSelReq", true}};
    EXPECT_EQ(call("POST", kContexts, push, other).status, 403);
    const auto taken = call("POST", kContexts, push);
    ASSERT_EQ(taken.status, 200) << taken.body;
    const auto answer = json::parse(taken.body);
    EXPECT_EQ(answer["selAcrScenariosList"], json::array({"EEC_INITIATED"}));
    const auto registration =
        std::string(kClients) + "/" + answer["implReg"]["regId"].get<std::string>();
    EXPECT_EQ(json::parse(call("POST", kContexts, push).body)["implReg"]["regId"],
              answer["implReg"]["regId"])
        << "the same context again changes it";
    push["tgtEas"] = {{"fqdn", "gone.example.com"}};
    EXPECT_EQ(call("POST", kContexts, push).status, 404);
    // It is registered, and the first who knows the registration has it.
    EXPECT_EQ(call("DELETE", registration, nullptr, other).status, 204);
    EXPECT_EQ(call("DELETE", registration, nullptr, other).status, 404);
}

// TS 23.558 8.8.2.3: the phone moves its application by this EES, the source.
TEST_F(Ees, AnApplicationMovesToAnotherSiteWhileItIsUsed) {
    constexpr const char* kPhoneEvents = "/eees-acrevents/v1/subscriptions";
    constexpr const char* kServerEvents = "/eees-acrmgntevent/v1/subscriptions";
    constexpr const char* kUe = "msisdn-99970000101";
    start([this](json& cfg) {
        cfg["ecs"]["profile"]["eesId"] = "ees-here";
        cfg["ecs"]["profile"]["eecRegConf"] = true;
        cfg["peer_ees"] = {{{"ees_id", "ees-far"}, {"base_url", outside()}}};
    });
    ASSERT_EQ(add(kGame).status, 201);

    // The server wants to hear of moves.
    const json events{{"easId", "game.example.com"},
                      {"eventSubscs", {{{"event", "ACT_START_STOP"}}, {{"event", "UP_PATH_CHG"}}}},
                      {"notificationDestination", outside() + "/server"}};
    EXPECT_EQ(call("POST", kServerEvents, events, other).status, 403) << "not its server";
    const auto listening = call("POST", kServerEvents, events);
    ASSERT_EQ(listening.status, 201) << listening.body;
    EXPECT_EQ(json::parse(listening.body)["failEventReports"][0]["event"], "UP_PATH_CHG");
    const auto listed = json::parse(call("GET", kServerEvents).body);
    ASSERT_EQ(listed.size(), 1);
    EXPECT_EQ(path_of(listening),
              listed[0]["self"].get<std::string>().substr(std::string(kBase).size()));
    EXPECT_EQ(json::parse(call("GET", kServerEvents, nullptr, other).body), json::array());

    // So does the phone, which plays.
    const auto client =
        call("POST",
             kClients,
             {{"eecId", "phone-1"}, {"ueId", kUe}, {"acProfs", {{{"acId", "game-client"}}}}});
    ASSERT_EQ(client.status, 201) << client.body;
    auto used = declaring();
    used["acId"] = "game-client";
    ASSERT_EQ(call("POST", "/eees-easinfoprov/v1/declare", used).status, 200);
    json moves{{"eecId", "phone-1"},
               {"easIds", {"game.example.com"}},
               {"eventIds", "TARGET_INFORMATION"},
               {"notificationDestination", outside() + "/phone"}};
    ASSERT_EQ(call("POST", kPhoneEvents, moves).status, 201);
    moves["eventIds"] = "ACR_COMPLETE";
    const auto complete = call("POST", kPhoneEvents, moves);
    ASSERT_EQ(complete.status, 201) << complete.body;
    EXPECT_TRUE(json::parse(complete.body).contains("expTime"));

    // The server has found the next one: the phone gets its address.
    const json far{{"fqdn", "far.example.com"}};
    const json chosen{{"requestorId", "game.example.com"},
                      {"ueId", kUe},
                      {"tEasId", "game.example.com"},
                      {"tEasEndpoint", far}};
    EXPECT_EQ(call("POST", "/eees-appctxtreloc/v1/declare", chosen, other).status, 403);
    ASSERT_EQ(call("POST", "/eees-appctxtreloc/v1/declare", chosen).status, 204);
    ASSERT_TRUE(told_times(1));
    EXPECT_EQ(told()[0]["eventId"], "TARGET_INFORMATION");
    EXPECT_EQ(told()[0]["trgtInfo"]["trgetEASInfo"]["eas"]["endPt"], far);

    // The phone starts the move, and its context goes along.
    theirs_ = {{"implReg", {{"regId", "far-1"}}}, {"selAcrScenariosList", {"EEC_INITIATED"}}};
    json move{{"requestorId", "phone-1"},
              {"ueId", kUe},
              {"acId", "game-client"},
              {"easId", "game.example.com"},
              {"tEasEndpoint", far},
              {"easNotifInd", true},
              {"eecCtxtReloc",
               {{"eecCtxtId", json::parse(client.body)["eecCntxId"]}, {"tEesId", "ees-far"}}}};
    EXPECT_EQ(call("POST", "/eees-appctxtreloc/v1/initiate", move).status, 400)
        << "whom to tell is not said";
    move["sEasEndpoint"] = {{"fqdn", "gone.example.com"}};
    EXPECT_EQ(call("POST", "/eees-appctxtreloc/v1/initiate", move).status, 404);
    move["sEasEndpoint"] = kGame["endPt"];
    const auto started = call("POST", "/eees-appctxtreloc/v1/initiate", move);
    ASSERT_EQ(started.status, 204) << started.body;
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return told_server().size() == 1; }, 10s));
    const auto report = told_server()[0]["eventReports"][0];
    EXPECT_EQ(report["event"], "ACT_START_STOP");
    EXPECT_EQ(report["actStatus"], "ACT_START");
    EXPECT_EQ(report["easEndPoint"], far);
    EXPECT_EQ(report["ueId"]["gpsi"], kUe);

    // It is done: the phone hears it, with its registration at the next site.
    const json ended{
        {"easId", "game.example.com"},
        {"actResultInfo", {{"actResult", "SUCCESSFUL"}, {"ueId", kUe}, {"easEndPoint", far}}}};
    EXPECT_EQ(call("POST", "/eees-acrstatus-update/v1/request-acrupdate", ended, other).status,
              403);
    ASSERT_EQ(call("POST", "/eees-acrstatus-update/v1/request-acrupdate", ended).status, 204);
    ASSERT_TRUE(told_times(2));
    EXPECT_EQ(told()[1]["eventId"], "ACR_COMPLETE");
    EXPECT_EQ(told()[1]["acrStatus"], (json{{"acrRes", true}, {"tEasEndpoint", far}}));
    EXPECT_EQ(told()[1]["eecCtxtReloc"]["implReg"]["regId"], "far-1");
    EXPECT_EQ(told()[1]["acrScenarioList"], json::array({"EEC_INITIATED"}));
    {
        const std::lock_guard lock(mutex_);
        EXPECT_EQ(pushed_["eesId"], "ees-here");
        EXPECT_EQ(pushed_["tgtEas"], far);
        EXPECT_EQ(pushed_["eecCntx"]["eecId"], "phone-1");
        EXPECT_EQ(pushed_["eecCntx"]["sessCntxs"]["sessCntxs"][0]["acId"], "game-client");
    }

    // The server gives its subscription another address.
    const auto id = path_of(listening).substr(std::string(kServerEvents).size() + 1);
    json address{{"easId", "game.example.com"},
                 {"e3SubscIds", {id}},
                 {"e3NotificationUri", outside() + "/other"}};
    const auto renewed = call("POST", "/eees-acrstatus-update/v1/request-acrupdate", address);
    ASSERT_EQ(renewed.status, 200) << renewed.body;
    EXPECT_EQ(json::parse(renewed.body)["e3SubscsStatus"], "SUCCESSFUL");
    EXPECT_EQ(json::parse(call("GET", path_of(listening)).body)["notificationDestination"],
              outside() + "/other");
    EXPECT_EQ(call("DELETE", path_of(listening)).status, 204);
    EXPECT_EQ(call("DELETE", path_of(complete)).status, 204);
    EXPECT_TRUE(settles_at(5))
        << "a registration, a subscription of the server, a move and two reports of it";
}

// TS 23.558 8.8.3.9: both servers hear until when the phone is expected at its next place.
TEST_F(Ees, TheNextServerHearsTheDetailsOfAMove) {
    constexpr const char* kDetails = "/eees-acr-param/v1/send-acrparamsinfo";
    constexpr const char* kUe = "msisdn-99970000101";
    const json until{{"predictExpTime", "2099-01-01T00:00:00Z"}};
    const json far{{"fqdn", "far.example.com"}};
    start([this](json& cfg) {
        cfg["ecs"]["profile"]["eesId"] = "ees-here";
        cfg["peer_ees"] = {{{"ees_id", "ees-far"},
                            {"base_url", outside()},
                            {"caller", std::string(nf_test::kTestAfInstanceId)}}};
    });
    ASSERT_EQ(add(kGame).status, 201);
    ASSERT_EQ(call("POST",
                   "/eees-acrmgntevent/v1/subscriptions",
                   {{"easId", "game.example.com"},
                    {"eventSubscs", {{{"event", "ACT_START_STOP"}}}},
                    {"notificationDestination", outside() + "/server"}})
                  .status,
              201);
    const auto client =
        call("POST",
             kClients,
             {{"eecId", "phone-1"}, {"ueId", kUe}, {"acProfs", {{{"acId", "game-client"}}}}});
    ASSERT_EQ(client.status, 201) << client.body;

    // An application leaves: the next EES gets the details after the context.
    json move{{"requestorId", "phone-1"},
              {"ueId", kUe},
              {"acId", "game-client"},
              {"sEasEndpoint", kGame["endPt"]},
              {"tEasEndpoint", far},
              {"easNotifInd", true},
              {"acrParams", {{"predictExpTime", "soon"}}},
              {"eecCtxtReloc",
               {{"eecCtxtId", json::parse(client.body)["eecCntxId"]}, {"tEesId", "ees-far"}}}};
    EXPECT_EQ(call("POST", "/eees-appctxtreloc/v1/initiate", move).status, 400);
    move["acrParams"] = until;
    ASSERT_EQ(call("POST", "/eees-appctxtreloc/v1/initiate", move).status, 204);
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex_);
            return details_.is_object();
        },
        10s));
    {
        const std::lock_guard lock(mutex_);
        EXPECT_TRUE(pushed_.is_object()) << "by its context the next EES knows the phone";
        EXPECT_EQ(details_,
                  (json{{"requestorId", "ees-here"},
                        {"eecId", "phone-1"},
                        {"acId", "game-client"},
                        {"sAsEndPoint", kGame["endPt"]},
                        {"tAsEndPoint", far},
                        {"acrParams", until}}));
    }
    ASSERT_EQ(told_server().size(), 1);
    EXPECT_EQ(told_server()[0]["eventReports"][0]["acrParams"], until);

    // An application comes here: its server hears them.
    json coming{{"requestorId", "ees-far"},
                {"eecId", "phone-1"},
                {"acId", "game-client"},
                {"sAsEndPoint", far},
                {"tAsEndPoint", kGame["endPt"]},
                {"acrParams", until}};
    EXPECT_EQ(call("POST", kDetails, coming, "").status, 401);
    EXPECT_EQ(call("POST", kDetails, coming, other).status, 403);
    coming["tAsEndPoint"] = far;
    EXPECT_EQ(call("POST", kDetails, coming).status, 404);
    coming["tAsEndPoint"] = kGame["endPt"];
    coming["acrParams"]["predictExpTime"] = "soon";
    EXPECT_EQ(call("POST", kDetails, coming).status, 400);
    coming["acrParams"] = until;
    ASSERT_EQ(call("POST", kDetails, coming).status, 204);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return told_server().size() == 2; }, 10s));
    const auto hears = told_server()[1]["eventReports"][0];
    EXPECT_EQ(hears["actStatus"], "ACT_START");
    EXPECT_EQ(hears["easEndPoint"], far);
    EXPECT_EQ(hears["acrParams"], until);
    EXPECT_EQ(hears["ueId"]["gpsi"], kUe);

    // Both servers are at this site.
    auto second = kGame;
    second["endPt"] = {{"fqdn", "second.example.com"}};
    ASSERT_EQ(add(second).status, 201);
    move["tEasEndpoint"] = second["endPt"];
    move.erase("eecCtxtReloc");
    ASSERT_EQ(call("POST", "/eees-appctxtreloc/v1/initiate", move).status, 204);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return told_server().size() == 4; }, 10s));
    EXPECT_EQ(told_server()[3]["eventReports"][0]["easEndPoint"], kGame["endPt"]);
}

// TS 23.558 8.8.3.10: no edge site has a server, and the application goes to the cloud.
TEST_F(Ees, TheServerInTheCloudHearsWhichEesAPhoneHad) {
    constexpr const char* kUe = "msisdn-99970000101";
    const json cloud{{"fqdn", "cloud.example.com"}};
    start([this](json& cfg) {
        cfg["ecs"]["profile"]["eesId"] = "ees-here";
        cfg["cloud_servers"] = {{{"eas_id", "game.example.com"},
                                 {"fqdn", "cloud.example.com"},
                                 {"base_url", outside()}}};
    });
    ASSERT_EQ(add(kGame).status, 201);
    json move{{"requestorId", "phone-1"},
              {"ueId", kUe},
              {"acId", "game-client"},
              {"sEasEndpoint", kGame["endPt"]},
              {"tEasEndpoint", {{"fqdn", "far.example.com"}}},
              {"easNotifInd", true}};
    ASSERT_EQ(call("POST", "/eees-appctxtreloc/v1/initiate", move).status, 204);
    move["tEasEndpoint"] = cloud;
    ASSERT_EQ(call("POST", "/eees-appctxtreloc/v1/initiate", move).status, 204);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !to_cloud().empty(); }, 10s));
    json expected{{"ueId", kUe},
                  {"seleEesId", "ees-here"},
                  {"seleEndpoint", {{"uri", kBase}}},
                  {"easId", "game.example.com"},
                  {"acId", "game-client"}};
    EXPECT_EQ(to_cloud()[0], expected) << "and nothing of the move to another edge site";

    // The server itself sends two phones there.
    ASSERT_EQ(call("POST",
                   "/eees-appctxtreloc/v1/declare",
                   {{"requestorId", "game.example.com"},
                    {"ueId", kUe},
                    {"appGrpUeIds", {kUe, "msisdn-99970000102"}},
                    {"tEasId", "game.example.com"},
                    {"tEasEndpoint", cloud}})
                  .status,
              204);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return to_cloud().size() == 3; }, 10s));
    expected.erase("acId");
    EXPECT_EQ(to_cloud()[1], expected);
    EXPECT_EQ(to_cloud()[2]["ueId"], "msisdn-99970000102");
}

TEST(EesCloud, SettingsThatCannotWorkAreRefused) {
    const json good{{"eas_id", "game"}, {"fqdn", "a.example.com"}, {"base_url", "https://a"}};
    const auto with = [&](const json& change) {
        auto one = good;
        one.merge_patch(change);
        return ees::parse_cloud_servers(json::array({one})).has_value();
    };
    EXPECT_TRUE(with(json::object()));
    EXPECT_TRUE(with({{"fqdn", ""}, {"uri", "https://a/game"}}));
    EXPECT_FALSE(with({{"uri", "https://a/game"}})) << "one address";
    EXPECT_FALSE(with({{"fqdn", nullptr}}));
    EXPECT_FALSE(with({{"eas_id", ""}}));
    EXPECT_FALSE(with({{"base_url", "http://a"}}));
    EXPECT_FALSE(ees::parse_cloud_servers(json::array({good, good})).has_value());
}

// TS 23.558 8.8.2.5: the EES finds the next site and moves the application.
TEST_F(Ees, TheServerFindsTheNextSiteForAPhone) {
    constexpr const char* kDetermine = "/eees-appctxtreloc/v1/determine";
    constexpr const char* kUe = "msisdn-99970000101";
    start([this](json& cfg) {
        cfg["ecs"]["enabled"] = true;
        cfg["ecs"]["base_url"] = outside();
        cfg["ecs"]["profile"]["eesId"] = "ees-here";
        cfg["peer_ees"] = {{{"ees_id", "ees-far"}, {"base_url", outside()}}};
    });
    ASSERT_EQ(add(kGame).status, 201);
    ASSERT_EQ(call("POST",
                   "/eees-acrmgntevent/v1/subscriptions",
                   {{"easId", "game.example.com"},
                    {"eventSubscs", {{{"event", "ACT_START_STOP"}}}},
                    {"notificationDestination", outside() + "/server"}})
                  .status,
              201);
    json move{{"requestorId", "phone-1"},
              {"ueId", kUe},
              {"acId", "game-client"},
              {"sEasEndpoint", kGame["endPt"]}};
    EXPECT_EQ(call("POST", kDetermine, move).status, 403) << "it has to register first";
    ASSERT_EQ(call("POST",
                   kClients,
                   {{"eecId", "phone-1"}, {"ueId", kUe}, {"acProfs", {{{"acId", "game-client"}}}}})
                  .status,
              201);
    for (const char* event : {"TARGET_INFORMATION", "ACR_COMPLETE"}) {
        ASSERT_EQ(call("POST",
                       "/eees-acrevents/v1/subscriptions",
                       {{"eecId", "phone-1"},
                        {"easIds", {"game.example.com"}},
                        {"eventIds", event},
                        {"notificationDestination", outside() + "/phone"}})
                      .status,
                  201);
    }

    // Nobody has such a server where the phone is.
    ASSERT_EQ(call("POST", kDetermine, move).status, 204);
    ASSERT_TRUE(told_times(1));
    EXPECT_EQ(told()[0]["eventId"], "ACR_COMPLETE");
    EXPECT_FALSE(told()[0]["acrStatus"]["acrRes"].get<bool>());
    EXPECT_TRUE(told_server().empty()) << "nothing moves";

    {
        const std::lock_guard lock(mutex_);
        EXPECT_EQ(asked_sites_, kUe);
        far_server_ = kGame;
        far_server_["endPt"] = {{"fqdn", "far.example.com"}};
        theirs_ = {{"implReg", {{"regId", "far-1"}}}};
    }
    ASSERT_EQ(call("POST", kDetermine, move).status, 204);
    ASSERT_TRUE(told_times(2));
    EXPECT_EQ(told()[1]["eventId"], "TARGET_INFORMATION");
    EXPECT_EQ(told()[1]["trgtInfo"]["trgetEASInfo"]["eas"]["endPt"]["fqdn"], "far.example.com");
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return told_server().size() == 1; }, 10s));
    EXPECT_EQ(told_server()[0]["eventReports"][0]["easEndPoint"]["fqdn"], "far.example.com");
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex_);
            return pushed_.is_object() && pushed_["eecCntx"]["eecId"] == "phone-1";
        },
        10s));

    move["expectedLocArea"] = json::object();
    EXPECT_EQ(call("POST", kDetermine, move).status, 400) << "a place to come";
    EXPECT_TRUE(settles_at(4)) << "a registration, a subscription and two searches";
}

TEST_F(Ees, AnApplicationServerLearnsWhereAPhoneIs) {
    constexpr const char* kFetch = "/eees-uelocation/v1/fetch";
    constexpr const char* kPlaces = "/eees-uelocation/v1/subscriptions";
    constexpr const char* kUe = "msisdn-99970000101";
    start([this](json& cfg) {
        cfg["nef_base_url"] = outside();
        cfg["location_providers"] = {"asp-games"};
    });
    EXPECT_EQ(call("POST", kFetch, {{"ueId", kUe}}).status, 403) << "it has no server here";
    auto stranger = kGame;
    stranger["provId"] = "asp-other";
    ASSERT_EQ(add(stranger, other).status, 201);
    EXPECT_EQ(call("POST", kFetch, {{"ueId", kUe}}, other).status, 403)
        << "the operator has not named its provider";
    ASSERT_EQ(add(kGame).status, 201);

    const auto where = call("POST", kFetch, {{"ueId", kUe}});
    ASSERT_EQ(where.status, 200) << where.body;
    EXPECT_EQ(json::parse(where.body)["ueLocation"]["userLocation"], at_tai("000001"));
    EXPECT_EQ(call("POST", kFetch, {{"ueId", kUe}, {"gran", "PLMN"}}).status, 400);

    json wanted{{"easId", "game.example.com"},
                {"ueId", kUe},
                {"notificationDestination", outside() + "/server"}};
    EXPECT_EQ(call("POST", kPlaces, wanted, other).status, 403);
    const auto created = call("POST", kPlaces, wanted);
    ASSERT_EQ(created.status, 201) << created.body;
    const auto path = path_of(created);
    EXPECT_EQ(call("GET", path, nullptr, other).status, 403);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !follow_uri().empty(); }, 15s));
    EXPECT_TRUE(told_server().empty()) << "it did not ask for a report at once";

    // The phone moves.
    http2::ClientRequest report;
    report.method = "POST";
    report.url = follow_uri();
    report.headers.emplace("content-type", "application/json");
    report.body = json{{"subscription", "x"},
                       {"monitoringEventReports",
                        {{{"monitoringType", "LOCATION_REPORTING"},
                          {"locationInfo", {{"userLocation", at_tai("000002")}}}}}}}
                      .dump();
    ASSERT_TRUE(client.send(report).has_value());
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return told_server().size() == 1; }, 10s));
    const auto event = told_server()[0]["locEvs"][0];
    EXPECT_EQ(told_server()[0]["subId"], path.substr(path.rfind('/') + 1));
    EXPECT_EQ(event["ueId"], kUe);
    EXPECT_EQ(event["locInf"]["userLocation"], at_tai("000002"));

    EXPECT_EQ(call("PATCH", path, {{"expTime", "2020-01-01T00:00:00Z"}}).status, 415);
    wanted["ueId"] = "msisdn-1";
    EXPECT_EQ(call("PUT", path, wanted).status, 400) << "another phone";
    EXPECT_EQ(call("DELETE", path).status, 204);
    EXPECT_EQ(call("GET", path).status, 404);
    EXPECT_TRUE(settles_at(5)) << "two servers, a request, a subscription and a report";
}

TEST_F(Ees, AnApplicationServerOrdersTheQualityOfAConnection) {
    constexpr const char* kQos = "/eees-session-with-qos/v1/sessions";
    start([this](json& cfg) { cfg["nef_base_url"] = outside(); });
    ASSERT_EQ(add(kGame).status, 201);
    auto wanted = quality();
    wanted["events"] = {"SUCCESSFUL_RESOURCES_ALLOCATION"};
    wanted["notificationDestination"] = outside() + "/server";
    EXPECT_EQ(call("POST", kQos, wanted, other).status, 403) << "not its server";
    const auto created = call("POST", kQos, wanted);
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_EQ(json::parse(created.body), wanted);
    const auto path = path_of(created);
    EXPECT_EQ(ordered()["qosReference"], "gaming");
    EXPECT_EQ(call("GET", path, nullptr, other).status, 403);
    EXPECT_EQ(json::parse(call("GET", std::string(kQos) + "?eas-id=game.example.com").body).size(),
              1);
    EXPECT_EQ(json::parse(call("GET", std::string(kQos) + "?eas-id=other").body).size(), 0);

    // The core has news of it.
    http2::ClientRequest news;
    news.method = "POST";
    news.url = ordered()["notificationDestination"];
    news.headers.emplace("content-type", "application/json");
    news.body = json{{"transaction", "x"},
                     {"eventReports", {{{"event", "SUCCESSFUL_RESOURCES_ALLOCATION"}}}}}
                    .dump();
    const auto taken = client.send(news);
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(taken->status, 204) << taken->body;
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return told_server().size() == 1; }, 10s));
    EXPECT_EQ(told_server()[0],
              (json{{"sessionId", path.substr(path.rfind('/') + 1)},
                    {"eventReports", {{{"event", "SUCCESSFUL_RESOURCES_ALLOCATION"}}}}}));

    // Better, and another phone is not the same session.
    const auto patch = [&](const json& body) {
        return call("PATCH", path, body, std::nullopt, "application/merge-patch+json");
    };
    ASSERT_EQ(patch({{"qosReference", "tournament"}}).status, 200);
    EXPECT_EQ(ordered()["qosReference"], "tournament");
    wanted["ueIpv4Addr"] = "10.45.0.8";
    EXPECT_EQ(call("PUT", path, wanted).status, 400);

    // The core refuses: what was ordered before stays.
    {
        const std::lock_guard lock(mutex_);
        refuse_quality_ = "REQUESTED_SERVICE_NOT_AUTHORIZED";
    }
    const auto refused = patch({{"qosReference", "impossible"}});
    EXPECT_EQ(refused.status, 403);
    EXPECT_EQ(json::parse(refused.body)["cause"], "REQUESTED_SERVICE_NOT_AUTHORIZED");
    EXPECT_EQ(json::parse(call("GET", path).body)["qosReference"], "tournament");

    EXPECT_EQ(call("DELETE", path).status, 204);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return ordered().is_null(); }, 10s));
    EXPECT_EQ(call("GET", path).status, 404);
}

TEST_F(Ees, AnApplicationServerHasPhonesLedToIt) {
    constexpr const char* kLead = "/eees-tie/v1/instances";
    const std::string here = " permit out ip from 198.51.100.7 to assigned";
    const std::string there = " permit out ip from 198.51.100.8 to assigned";
    const auto start_it = [&](const json& providers) {
        start([&](json& cfg) {
            cfg["nef_base_url"] = outside();
            cfg["influence_providers"] = providers;
            cfg["max_influenced_phones"] = 2;
        });
    };
    start_it({"asp-games"});
    const json wanted{{"requestorId", "game.example.com"}, {"tgtUes", {phone("msisdn-1")}}};
    EXPECT_EQ(call("POST", kLead, wanted).status, 403) << "it has no server here";
    auto stranger = game_at("198.51.100.9");
    stranger["provId"] = "asp-other";
    ASSERT_EQ(add(stranger, other).status, 201);
    EXPECT_EQ(call("POST", kLead, wanted, other).status, 403)
        << "the operator has not named its provider";
    const auto registered = add(game_at("198.51.100.7"));
    ASSERT_EQ(registered.status, 201) << registered.body;

    EXPECT_EQ(call("POST", kLead, {{"tgtUes", {phone("msisdn-1")}}}).status, 400);
    auto many = wanted;
    many["tgtUes"] = {phone("msisdn-1"), phone("msisdn-2"), phone("msisdn-3")};
    EXPECT_EQ(call("POST", kLead, many).status, 400) << "two at most";
    many["tgtUes"] = {phone("msisdn-1"), phone("msisdn-nobody")};
    const auto refused = call("POST", kLead, many);
    EXPECT_EQ(refused.status, 403);
    EXPECT_EQ(json::parse(refused.body)["cause"], "USER_NOT_FOUND");
    EXPECT_TRUE(led().empty()) << "all or nothing";

    const auto created = call("POST", kLead, wanted);
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_EQ(json::parse(created.body), wanted);
    EXPECT_EQ(led(), (std::set<std::string>{"msisdn-1" + here}));
    const auto path = path_of(created);
    EXPECT_EQ(call("GET", path, nullptr, other).status, 403);
    EXPECT_EQ(json::parse(call("GET", path).body), wanted);

    const auto patch = [&](const json& body) {
        return call("PATCH", path, body, std::nullopt, "application/merge-patch+json");
    };
    EXPECT_EQ(patch({{"addTgtUes", {phone("msisdn-nobody")}}}).status, 403);
    EXPECT_EQ(json::parse(call("GET", path).body), wanted) << "it stays as it was";
    EXPECT_EQ(led(), (std::set<std::string>{"msisdn-1" + here}));
    const auto changed =
        patch({{"addTgtUes", {phone("msisdn-2")}}, {"deleTgtUes", {phone("msisdn-1")}}});
    ASSERT_EQ(changed.status, 200) << changed.body;
    EXPECT_EQ(json::parse(changed.body)["tgtUes"], json::array({phone("msisdn-2")}));
    EXPECT_EQ(led(), (std::set<std::string>{"msisdn-2" + here}));
    EXPECT_EQ(call("PUT", path, {{"requestorId", "other"}, {"anyUe", true}}).status, 400);
    ASSERT_EQ(call("PUT", path, {{"requestorId", "game.example.com"}, {"anyUe", true}}).status,
              200);
    EXPECT_EQ(led(), (std::set<std::string>{"all" + here}));

    // The server gets another address, and the core follows.
    ASSERT_EQ(call("PUT", path_of(registered), {{"easProf", game_at("198.51.100.8")}}).status, 200);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return led() == std::set<std::string>{"all" + there}; }, 25s));

    // The core does not answer: the influence stays, and can be ended later.
    nef_is_down(true);
    EXPECT_EQ(call("DELETE", path).status, 503);
    EXPECT_EQ(call("GET", path).status, 200);
    nef_is_down(false);
    EXPECT_EQ(call("DELETE", path).status, 204);
    EXPECT_EQ(call("GET", path).status, 404);
    EXPECT_TRUE(led().empty());

    // It is kept over a restart, and ends when the operator does not allow it any more.
    ASSERT_EQ(call("POST", kLead, wanted).status, 201);
    EXPECT_EQ(led().size(), 1);
    ees_restart();
    EXPECT_EQ(led().size(), 1);
    start_it(json::array());
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return led().empty(); }, 25s));
}

TEST_F(Ees, AnApplicationServerLearnsWhichPhonesHaveAClientForIt) {
    constexpr const char* kNews = "/eees-appclientinformation/v1/subscriptions";
    start([](json& cfg) { cfg["client_info_providers"] = {"asp-games"}; });
    const auto phone_with = [&](const char* eec, const char* gpsi, const json& profiles) {
        return call("POST", kClients, {{"eecId", eec}, {"ueId", gpsi}, {"acProfs", profiles}});
    };
    const json game{{"acId", "game-client"}};
    json wanted{{"easId", "game.example.com"},
                {"notificationDestination", outside() + "/server"},
                {"eventReq", {{"immRep", true}}}};
    const auto early = call("POST", kNews, wanted);
    EXPECT_EQ(early.status, 403);
    EXPECT_EQ(json::parse(early.body)["cause"], "REGISTRATION_REQUIRED");
    auto stranger = kGame;
    stranger["provId"] = "asp-other";
    ASSERT_EQ(add(stranger, other).status, 201);
    EXPECT_EQ(call("POST", kNews, wanted, other).status, 403)
        << "the operator has not named its provider";
    ASSERT_EQ(add(kGame).status, 201);
    const auto first = phone_with("phone-1", "msisdn-99970000101", json::array({game}));
    ASSERT_EQ(first.status, 201) << first.body;

    // Who is here already.
    const auto created = call("POST", kNews, wanted);
    ASSERT_EQ(created.status, 201) << created.body;
    const auto path = path_of(created);
    const auto told_of = [&](std::size_t times, const char* gpsi, const json& profile) {
        ASSERT_TRUE(nf_test::wait_until_ready([&] { return told_server().size() >= times; }, 10s))
            << gpsi;
        ASSERT_EQ(told_server().size(), times);
        EXPECT_EQ(told_server().back(),
                  (json{{"subId", path.substr(path.rfind('/') + 1)},
                        {"acInfs", {{{"acProfs", {profile}}, {"ueIds", {gpsi}}}}}}));
    };
    told_of(1, "msisdn-99970000101", game);

    // Who comes, and whose application changes; not who only renews.
    const auto second = phone_with("phone-2", "msisdn-99970000102", json::array({game}));
    ASSERT_EQ(second.status, 201);
    told_of(2, "msisdn-99970000102", game);
    json again{{"eecId", "phone-2"}, {"ueId", "msisdn-99970000102"}, {"acProfs", {game}}};
    ASSERT_EQ(call("PUT", path_of(second), again).status, 200);
    again["acProfs"][0]["acType"] = "games";
    ASSERT_EQ(call("PUT", path_of(second), again).status, 200);
    told_of(3, "msisdn-99970000102", again["acProfs"][0]);

    // Only one phone, and only one message more.
    EXPECT_EQ(call("GET", path, nullptr, other).status, 403);
    const auto patched = call(
        "PATCH",
        path,
        {{"acFltrs", {{{"ueIds", {"msisdn-99970000104"}}}}}, {"eventReq", {{"maxReportNbr", 4}}}},
        std::nullopt,
        "application/merge-patch+json");
    ASSERT_EQ(patched.status, 200) << patched.body;
    ASSERT_EQ(phone_with("phone-3", "msisdn-99970000103", json::array({game})).status, 201);
    ASSERT_EQ(phone_with("phone-4", "msisdn-99970000104", json::array({game})).status, 201);
    told_of(4, "msisdn-99970000104", game);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return call("GET", path).status == 404; }, 5s))
        << "it wanted four";
    EXPECT_TRUE(settles_at(8)) << "two servers, a subscription, its change and four messages";

    wanted.erase("eventReq");
    const auto last = call("POST", kNews, wanted);
    ASSERT_EQ(last.status, 201);
    wanted["easId"] = "other";
    EXPECT_EQ(call("PUT", path_of(last), wanted).status, 400);
    EXPECT_EQ(call("DELETE", path_of(last)).status, 204);
    EXPECT_EQ(call("GET", path_of(last)).status, 404);
}

// TS 23.558 8.19: "ees-far" and "ees-here" have no ECS between them.
TEST_F(Ees, AGroupPlaysTogetherAlthoughItsPhonesAreAtTwoSites) {
    constexpr const char* kAnnounce = "/eees-cea/v1/declare";
    constexpr const char* kDeclare = "/eees-easinfoprov/v1/declare";
    far_is_down(true);
    start([this](json& cfg) {
        cfg["ecs"]["profile"]["eesId"] = "ees-here";
        cfg["peer_ees"] = {{{"ees_id", "ees-far"},
                            {"base_url", outside()},
                            {"caller", std::string(nf_test::kTestAfInstanceId)}}};
    });
    ASSERT_EQ(add(kGame).status, 201);
    const auto find = [&](const char* group) {
        const auto resp = discover(
            asking({{"appGroupProfile", {{"appGrpId", group}, {"easId", "game.example.com"}}}}));
        EXPECT_EQ(resp.status, 200) << resp.body;
        return json::parse(resp.body).at("discoveredEas");
    };
    const auto choose = [&](const char* group) {
        auto chosen = declaring("EAS_SELECTION");
        chosen["appGrpId"] = group;
        return call("POST", kDeclare, chosen);
    };
    const json there{{"fqdn", "far.example.com"}};
    const json far_ees{{"uri", outside()}};
    const auto told = [&](const char* group, const char* who = "ees-far") {
        return json{{"requestorId", who},
                    {"requestorEndPt", far_ees},
                    {"easId", "game.example.com"},
                    {"easEndPt", there},
                    {"appGrpId", group}};
    };

    // The other site has settled it.
    EXPECT_EQ(call("POST", kAnnounce, told("team-red"), "").status, 401);
    EXPECT_EQ(call("POST", kAnnounce, told("team-red"), other).status, 403);
    EXPECT_EQ(call("POST", kAnnounce, told("team-red", "ees-else")).status, 403);
    EXPECT_EQ(call("POST", kAnnounce, told("")).status, 400);
    EXPECT_EQ(find("team-red")[0]["eas"], kGame) << "nothing is settled";
    ASSERT_EQ(call("POST", kAnnounce, told("team-red")).status, 204);
    EXPECT_EQ(find("team-red"),
              json::array({{{"eas", {{"easId", "game.example.com"}, {"endPt", there}}},
                            {"eesEndPt", far_ees}}}));
    const auto joined = choose("team-red");
    ASSERT_EQ(joined.status, 200) << joined.body;
    EXPECT_EQ(json::parse(joined.body)["comEasEndpoint"], there);
    EXPECT_EQ(json::parse(joined.body)["comEesEndpoint"], far_ees);
    EXPECT_TRUE(announced().empty());

    // This site settles one, and tells the other when that is there again, after a restart too.
    ASSERT_EQ(choose("team-blue").status, 200);
    EXPECT_EQ(find("team-blue")[0]["eas"], kGame);
    ees_restart();
    far_is_down(false);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !announced().empty(); }, 25s));
    EXPECT_EQ(announced()[0],
              (json{{"requestorId", "ees-here"},
                    {"requestorEndPt", {{"uri", kBase}}},
                    {"easId", "game.example.com"},
                    {"easEndPt", kGame["endPt"]},
                    {"appGrpId", "team-blue"}}));
    EXPECT_FALSE(nf_test::wait_until_ready([&] { return announced().size() > 1; }, 12s))
        << "once is enough";

    // Both have settled one at the same moment: "ees-far" comes before "ees-here".
    ASSERT_EQ(call("POST", kAnnounce, told("team-blue")).status, 204);
    EXPECT_EQ(find("team-blue")[0]["eas"]["endPt"], there);
}

class NothingKept final : public nf_config::StateMap {
public:
    void put(const std::string& /*key*/, const std::string& /*value*/) override {}
    void remove(const std::string& /*key*/) override {}
    std::vector<std::pair<std::string, std::string>> load() override { return {}; }
};

TEST(EesGroups, OfTwoCommonServersTheSameOneHoldsAtBothSites) {
    NothingKept map;
    ue_tracking::Resources kept(map, 2);
    ees::GroupServers groups({.nrf_base = "https://127.0.0.1:1",
                              .instance_id = "x",
                              .self_base = "https://ees-b.test",
                              .ees_id = "ees-b",
                              .lifetime = std::chrono::seconds(60)},
                             {},
                             kept,
                             {});
    const auto info = [](const char* who, const char* group, const char* host) {
        return json{{"requestorId", who},
                    {"easId", "game"},
                    {"easEndPt", {{"fqdn", host}}},
                    {"appGrpId", group}};
    };
    using Taken = ees::GroupServers::Taken;
    EXPECT_EQ(groups.take(info("ees-c", "team", "c")), Taken::Yes);
    EXPECT_EQ(groups.take(info("ees-d", "team", "d")), Taken::Ours);
    EXPECT_EQ(groups.take(info("ees-d", "team", "c")), Taken::Yes) << "they agree";
    EXPECT_EQ(groups.take(info("ees-a", "team", "a")), Taken::Yes);
    EXPECT_EQ(groups.take(info("ees-c", "team", "c")), Taken::Ours);
    EXPECT_EQ(groups.take(info("ees-a", "team", "a2")), Taken::Yes) << "it has moved";
    EXPECT_EQ(groups.find("team", "game")->at("endPt").at("fqdn"), "a2");
    EXPECT_FALSE(groups.find("team", "film"));
    EXPECT_EQ(groups.take(info("ees-a", "team-2", "a")), Taken::Yes);
    EXPECT_EQ(groups.take(info("ees-a", "team-3", "a")), Taken::Full);
}

TEST_F(Ees, AnApplicationServerLearnsItsOwnNameForAPhone) {
    start([this](json& cfg) { cfg["nef_base_url"] = outside(); });
    ASSERT_EQ(add(kGame).status, 201);
    const json who{{"easIds", {"game.example.com"}}, {"ipAddr", {{"ipv4Addr", "10.45.0.7"}}}};
    const auto got = call("POST", "/eees-ueidentifier/v1/get", who);
    ASSERT_EQ(got.status, 200) << got.body;
    EXPECT_EQ(json::parse(got.body),
              (json{{"ueIds",
                     {{{"afSpecUeId", "extid-for-game.example.com@op.test"},
                       {"easId", "game.example.com"}}}}}));
    EXPECT_EQ(call("POST", "/eees-ueidentifier/v1/get", who, other).status, 403);
    auto nobody = who;
    nobody["ipAddr"]["ipv4Addr"] = "10.45.0.8";
    EXPECT_EQ(call("POST", "/eees-ueidentifier/v1/get", nobody).status, 404);
    const auto old = call("POST",
                          "/eees-ueidentifier/v1/fetch",
                          {{"easId", "game.example.com"}, {"ipAddr", who["ipAddr"]}});
    ASSERT_EQ(old.status, 200) << old.body;
    EXPECT_EQ(json::parse(old.body), "extid-for-game.example.com@op.test");
}

} // namespace
