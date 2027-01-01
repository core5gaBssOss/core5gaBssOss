// ADR-1078, step 1: the analytics server with the real nrf, ecs and ees over mTLS with OAuth2. The
// edge server reports how many applications it has; the ECS hears of too many and has a share of
// them move to the next site, which is scripted.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "edge_load.hpp"
#include "groups.hpp"
#include "reporting.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "usage.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

adaes::Sample sample(std::int64_t at, std::int64_t clients, std::int64_t games, bool works = true) {
    return {.at = at,
            .answered = true,
            .clients = clients,
            .applications = {{"game", {.connections = games, .available = works}},
                             {"map", {.connections = 1, .available = true}}}};
}
adaes::Sample silence(std::int64_t at) {
    return {.at = at, .answered = false, .clients = 0, .applications = {}};
}
json asking(json about) {
    about["analyticsType"] = {{"category", "STATISTICS"}};
    about["notifUri"] = "https://127.0.0.1/news";
    return about;
}

TEST(AdaesEdgeLoad, StatisticsOfASiteAndOfADataNetwork) {
    const auto sites = adaes::parse_sites(json::parse(R"([
        {"ees_id": "harbour", "base_url": "https://harbour", "dnn": "edge1", "dnais": ["d1"]},
        {"ees_id": "airport", "base_url": "https://airport", "dnn": "edge1", "dnais": ["d2"]},
        {"ees_id": "valley", "base_url": "https://valley", "dnn": "edge2"}])"));
    ASSERT_TRUE(sites.has_value()) << sites.error();
    const std::map<std::string, adaes::History> said{
        {"harbour", {sample(1000, 4, 3), sample(2000, 6, 5, false), silence(3000), silence(4000)}},
        {"airport", {sample(3000, 10, 9)}}};
    const auto of = [&](const json& about) {
        const auto out = adaes::edge_analytics(asking(about), *sites, said);
        return out.has_value() ? *out : json();
    };
    // Harbour: a mean of 5 phones and 4 + 1 applications. Airport: 10 and 9 + 1.
    auto all = of({{"dnn", "edge1"}});
    EXPECT_EQ(all.at("analyticsId"), "EDGE_PLATFORM");
    EXPECT_EQ(all.at("platAnalytics").at("eesConn"), 15);
    EXPECT_EQ(all.at("platAnalytics").at("easConn"), 15);
    EXPECT_EQ(all.at("platAnalytics").at("timeWnd").at("startTime"),
              sbi_core::format_rfc3339(adaes::Clock::time_point(1s)));
    EXPECT_EQ(of({{"dnai", "d2"}}).at("platAnalytics").at("eesConn"), 10);
    EXPECT_EQ(of({{"destinationEesId", "harbour"}}).at("eesAnalytics").at("eesUnavailPer"), 50);
    // The application: it did not work once, and twice the site was silent.
    EXPECT_EQ(of({{"destinationEasInfo", "game"}, {"destinationEesId", "harbour"}})
                  .at("easAnalytics")
                  .at("easUnavailPer"),
              75);
    EXPECT_TRUE(of({{"dnn", "edge2"}}).is_null()) << "it has said nothing";
    EXPECT_TRUE(of({{"destinationEasInfo", "film"}}).is_null());
    const auto part =
        of({{"dnai", "d1"},
            {"timeInterval",
             {{"startTime", "1970-01-01T00:00:02Z"}, {"stopTime", "1970-01-01T00:00:02Z"}}}});
    EXPECT_EQ(part.at("platAnalytics").at("easConn"), 6);

    EXPECT_EQ(adaes::to_json(adaes::history_of(adaes::to_json(said.at("harbour")))),
              adaes::to_json(said.at("harbour")));
}

TEST(AdaesEdgeLoad, WhatItCannotDoIsNamed) {
    EXPECT_FALSE(adaes::edge_error(asking({{"dnn", "edge1"}})).has_value());
    EXPECT_TRUE(adaes::edge_error(asking(json::object())).has_value());
    EXPECT_TRUE(adaes::edge_error(asking({{"dnn", "edge1"}, {"dnai", "d1"}})).has_value());
    EXPECT_TRUE(adaes::edge_error(asking({{"dnn", "e"}, {"analyticsId", "EAS"}})).has_value());
    auto future = asking({{"dnn", "edge1"}});
    future["analyticsType"]["category"] = "PREDICTIVE";
    EXPECT_TRUE(adaes::edge_error(future).has_value());
    EXPECT_TRUE(adaes::edge_error(asking({{"dnn", "e"}, {"area", json::object()}})).has_value());
    EXPECT_FALSE(adaes::sample_of("not ours", 1).has_value());
}

TEST(AdaesReporting, WhenASubscriptionIsTold) {
    const auto now = adaes::Clock::now();
    const auto rules = [](const json& wanted) { return adaes::parse_rules(wanted); };
    adaes::Listener listener{.owner = "me",
                             .kind = "k",
                             .content = {},
                             .expires = std::nullopt,
                             .last = std::nullopt,
                             .sent = 0,
                             .told = json()};
    const auto change = *rules(json());
    EXPECT_TRUE(adaes::due(listener, change, 5, now));
    listener.told = 5;
    listener.sent = 1;
    listener.last = now - 30s;
    EXPECT_FALSE(adaes::due(listener, change, 5, now));
    EXPECT_TRUE(adaes::due(listener, change, 6, now));
    EXPECT_FALSE(adaes::due(listener, *rules({{"notifMethod", "ONE_TIME"}}), 6, now));
    EXPECT_FALSE(adaes::due(listener, *rules({{"maxReportNbr", 1}}), 6, now));
    EXPECT_TRUE(adaes::due(listener, *rules({{"repPeriod", 30}}), 5, now));
    EXPECT_FALSE(adaes::due(listener, *rules({{"repPeriod", 31}}), 6, now));
    EXPECT_FALSE(rules({{"notifMethod", "PERIODIC"}}).has_value()) << "how often?";
    EXPECT_FALSE(rules({{"monDur", "2020-01-01T00:00:00Z"}}).has_value());
    EXPECT_FALSE(rules({{"sampRatio", 50}}).has_value());
    EXPECT_EQ(adaes::to_json(adaes::listener_of(adaes::to_json(listener))),
              adaes::to_json(listener));
}

// ADR-1079.
adaes::Clock::time_point at_time(const char* text) {
    return *sbi_core::parse_rfc3339(text);
}

TEST(AdaesUsage, TheDayOfASlice) {
    adaes::SliceHistory history;
    const auto note = [&](const char* when, int load) {
        adaes::note_load(history, load, at_time(when), 48h);
    };
    note("2027-01-01T08:10:00Z", 99); // too old in the end
    note("2027-01-03T08:10:00Z", 20);
    note("2027-01-03T08:50:00Z", 40);
    note("2027-01-03T20:00:00Z", 90);
    note("2027-01-04T08:30:00Z", 60);
    auto asked = asking({{"sliceId", {{"sst", 1}, {"sd", "00000A"}}}});
    const auto out = adaes::slice_usage(asked, adaes::slice_history_of(adaes::to_json(history)));
    ASSERT_TRUE(out.has_value());
    EXPECT_EQ(out->at("from"), "2027-01-03T08:00:00.000Z");
    EXPECT_EQ(out->at("to"), "2027-01-04T09:00:00.000Z");
    EXPECT_EQ(out->at("averageLoadPercent"), 53) << "210 / 4";
    EXPECT_EQ(out->at("highestLoadPercent"), 90);
    EXPECT_EQ(out->at("busiestHourUtc"), 20);
    EXPECT_EQ(out->at("byHourUtc"),
              (json{{"08", {{"average", 40}, {"highest", 60}}},
                    {"20", {{"average", 90}, {"highest", 90}}}}));
    EXPECT_EQ(adaes::slice_key(asked.at("sliceId")), "1-00000a");

    asked["historicTimeInt"] = {{"startTime", "2027-01-04T00:00:00Z"},
                                {"stopTime", "2027-01-05T00:00:00Z"}};
    EXPECT_FALSE(adaes::slice_error(asked).has_value());
    EXPECT_EQ(adaes::slice_usage(asked, history)->at("averageLoadPercent"), 60);
    asked["historicTimeInt"]["stopTime"] = "2027-01-03T00:00:00Z";
    EXPECT_TRUE(adaes::slice_error(asked).has_value());
    EXPECT_FALSE(adaes::slice_usage(asked, {}).has_value());
}

const json kServices = json::parse(R"([{"val_service_id": "drive", "val_server_id": "drive-1",
    "dnn": "cars", "snssai": {"sst": 1}}])");

TEST(AdaesUsage, TheDataRatesOfPhones) {
    const auto rates = adaes::rates_of(json::parse(R"({"notifId": "n", "analyEventNotifs": [
        {"analyEvent": "DN_PERFORMANCE", "timeStamp": "2027-01-01T00:00:00Z", "dnPerfInfos": [
            {"dnPerf": [{"perfData": {"avgTrafficRate": "2 Mbps", "maxTrafficRate": "9.5 Mbps"}},
                        {"perfData": {"avgTrafficRate": "4000 Kbps"}}]}]}]})"));
    ASSERT_TRUE(rates.has_value());
    EXPECT_EQ(rates->average, 3'000'000);
    EXPECT_EQ(rates->highest, 9'500'000);
    EXPECT_FALSE(adaes::rates_of(json{{"analyEventNotifs", json::array()}}).has_value());

    const auto services = *adaes::parse_services(kServices);
    auto asked = asking({{"valServiceId", "drive"},
                         {"valUeIds", {{{"valUeId", "msisdn-1"}}, {{"valUeId", "msisdn-2"}}}}});
    EXPECT_FALSE(adaes::performance_error(asked, services).has_value());
    const std::map<std::string, adaes::Rates> known{
        {"msisdn-1", {.average = 100, .highest = 300}},
        {"msisdn-2", {.average = 200, .highest = 250}},
        {"msisdn-3", {.average = 900, .highest = 900}}}; // of another subscription
    const auto out = adaes::performance(asked, known);
    EXPECT_EQ(*out,
              (json{{"analyticsId", "VAL_SERVER_PERF"},
                    {"valServ", {{"avgDataRate", "150 bps"}, {"maxDataRate", "300 bps"}}}}));
    EXPECT_FALSE(adaes::performance(asked, {}).has_value());
    auto told = adaes::performance_notification(asked, services, *out);
    EXPECT_EQ(told.at("valServerId"), "drive-1");
    EXPECT_EQ(json::parse(told.at("output").get<std::string>()), *out);
    asked["analyticsId"] = "VAL_SERVER_PERF";
    told = adaes::performance_notification(asked, services, *out);
    EXPECT_EQ(told.at("analyticsOutput"), *out);
    EXPECT_FALSE(told.contains("output"));

    const auto refused = [&](const json& change) {
        auto one = asked;
        one.merge_patch(change);
        return adaes::performance_error(one, services).has_value();
    };
    EXPECT_TRUE(refused({{"valServiceId", "sail"}}));
    EXPECT_TRUE(refused({{"valServerId", "another"}}));
    EXPECT_TRUE(refused({{"valUeIds", nullptr}}));
    EXPECT_TRUE(refused({{"valUeIds", {{{"valUeId", "imsi-1"}}}}})) << "no SUPI";
    EXPECT_TRUE(refused({{"valUeIds", {{{"valUserId", "anna"}}}}}));
    EXPECT_TRUE(refused({{"analyticsId", "VAL_SESSION_PERF"}})) << "two phones";
    EXPECT_TRUE(refused({{"repThrs", json::array()}}));
    EXPECT_FALSE(adaes::parse_services(json::array({{{"val_service_id", "x"}}})).has_value());
}

TEST(AdaesUsage, TheUseOfAServiceApiNamesNoCaller) {
    const auto logs = json::parse(R"([
        {"aefId": "a", "apiInvokerId": "secret-1", "logs": [
            {"apiVersion": "v1", "result": "200", "invocationLatency": 10},
            {"apiVersion": "v1", "result": "404", "invocationLatency": 30}]},
        {"aefId": "a", "apiInvokerId": "secret-2", "logs": [
            {"apiVersion": "v2", "result": "429"},
            {"apiVersion": "v2", "result": "503"}]}])");
    const auto usage =
        adaes::api_usage(logs, at_time("2027-01-01T00:00:00Z"), at_time("2027-01-01T00:10:00Z"));
    auto asked = asking({{"serviceApiName", "maps"}, {"eventCriteria", "ALL"}});
    const auto all = adaes::api_analytics(asked, usage);
    EXPECT_EQ(adaes::without_period(all),
              (json{{"serviceApiName", "maps"},
                    {"invocations", 4},
                    {"failures", 3},
                    {"throttled", 1},
                    {"averageLatencyMs", 20},
                    {"versions", {{"v1", 2}, {"v2", 2}}}}));
    EXPECT_EQ(all.dump().find("secret"), std::string::npos);
    asked["eventCriteria"] = "FAILURES";
    EXPECT_EQ(adaes::without_period(adaes::api_analytics(asked, usage)),
              (json{{"serviceApiName", "maps"}, {"invocations", 4}, {"failures", 3}}));
    EXPECT_FALSE(adaes::api_error(asked).has_value());
    asked["eventCriteria"] = "MOOD";
    EXPECT_TRUE(adaes::api_error(asked).has_value());
}

// ADR-1080.
json slot(const char* from, int seconds, const std::string& cell) {
    return {{"ts", from},
            {"duration", seconds},
            {"locInfo",
             {{{"loc", {{"nwAreaInfo", {{"ncgis", json::array({{{"nrCellId", cell}}})}}}}}}}}};
}
json in_cells(json slots) {
    return {{"timeStampGen", "2027-01-01T01:00:00Z"}, {"ueMobilityInfos", std::move(slots)}};
}

TEST(AdaesGroups, WhoTravelsTogether) {
    const adaes::Way bus{{0, 100, "a"}, {100, 200, "b"}, {200, 300, "c"}};
    EXPECT_TRUE(adaes::together(bus, {{5, 103, "a"}, {103, 198, "b"}, {198, 300, "c"}}));
    EXPECT_FALSE(adaes::together(bus, {{0, 300, "a"}})) << "one of them did not travel";
    EXPECT_FALSE(adaes::together(bus, {{300, 400, "a"}, {400, 500, "b"}})) << "the next bus";
    EXPECT_FALSE(adaes::together({{0, 300, "a"}}, {{0, 300, "a"}})) << "neighbours";
    EXPECT_FALSE(adaes::together(bus, {{0, 100, "a"}, {100, 130, "b"}, {130, 300, "d"}}))
        << "the ways part";

    const auto way = adaes::way_of(
        in_cells({slot("1970-01-01T00:01:40Z", 100, "b"), slot("1970-01-01T00:00:00Z", 100, "a")}));
    ASSERT_EQ(way.size(), 2U);
    EXPECT_EQ(way[0].to, 100);
    EXPECT_EQ(way[1].from, 100);
    EXPECT_TRUE(adaes::way_of(in_cells({{{"ts", "1970-01-01T00:00:00Z"},
                                         {"duration", 1},
                                         {"locInfo", {{{"loc", json::object()}}}}}}))
                    .empty())
        << "the NEF hides the cells";

    auto asked = asking(
        {{"analyticsFilt", {{"valTrgUes", {"msisdn-3", "msisdn-1", "msisdn-2", "msisdn-4"}}}}});
    EXPECT_FALSE(adaes::group_error(asked).has_value());
    EXPECT_FALSE(adaes::group_routes(asked, {{"msisdn-1", bus}}).has_value());
    EXPECT_EQ(*adaes::group_routes(asked, {{"msisdn-1", bus}, {"msisdn-2", {{0, 300, "a"}}}}),
              (json{{"analyticsId", "GROUP_ROUTE"}}));
    EXPECT_EQ(
        *adaes::group_routes(asked,
                             {{"msisdn-1", bus},
                              {"msisdn-2", {{0, 300, "a"}}},
                              {"msisdn-3", bus},
                              {"msisdn-9", bus}}),
        (json{{"analyticsId", "GROUP_ROUTE"},
              {"ueGroupRoute", {{{"routeId", "route-1"}, {"valUes", {"msisdn-1", "msisdn-3"}}}}}}));
    const auto refused = [&](const json& change) {
        auto one = asked;
        one.merge_patch(change);
        return adaes::group_error(one).has_value();
    };
    EXPECT_TRUE(refused({{"analyticsId", "GROUP_MEMBER_DEVIATION"}}));
    EXPECT_TRUE(refused({{"analyticsFilt", {{"groupId", "bus"}}}}));
    EXPECT_TRUE(refused({{"analyticsFilt", {{"valTrgUes", {"msisdn-1", "msisdn-1"}}}}}));
    EXPECT_TRUE(refused({{"analyticsFilt", {{"valTrgUes", {"msisdn-1", "imsi-2"}}}}}));
}

constexpr const char* kAdaes = "https://127.0.0.1:7860";
constexpr const char* kEcs = "https://127.0.0.1:7859";
constexpr const char* kEes = "https://127.0.0.1:7845";
constexpr const char* kEdgeLoad = "/ss-adae-el/v1/edge-load";

class Adaes : public ::testing::Test {
protected:
    static http2::TlsConfig tls_of(const char* nf) {
        return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
                .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
                .verify = {}};
    }
    Adaes() : outside_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        outside_.add_route("POST", "/news", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            news_.push_back(json::parse(req.body));
            return empty();
        });
        // The next site: it has the game too, and takes the phones.
        outside_.add_route("POST",
                           "/eees-easdiscovery/v1/eas-profiles/request-discovery",
                           [](const http2::Request&) {
                               return http2::Response::json(
                                   200, json{{"discoveredEas", {{{"eas", game("far")}}}}}.dump());
                           });
        outside_.add_route(
            "POST", "/eees-eeccontextreloc/v1/eec-contexts", [this](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                moved_.insert(json::parse(req.body).at("eecCntx").at("eecId").get<std::string>());
                return http2::Response::json(200, json{{"implReg", {{"regId", "far-1"}}}}.dump());
            });
        // The NEF's analytics exposure.
        outside_.add_route(
            "POST", "/3gpp-analyticsexposure/v1/adaes/fetch", [this](const http2::Request& req) {
                const auto asked = json::parse(req.body);
                const std::lock_guard lock(mutex_);
                if (asked.at("analyEvent") == "UE_MOBILITY") {
                    const auto way = ways_.find(asked.at("/tgtUe/gpsi"_json_pointer));
                    if (way == ways_.end()) {
                        return empty();
                    }
                    auto data = in_cells(way->second);
                    data["suppFeat"] = "1";
                    return http2::Response::json(200, data.dump());
                }
                if (!slice_load_.has_value()) {
                    return empty();
                }
                return http2::Response::json(
                    200,
                    json{{"timeStampGen", "2027-01-01T00:00:00Z"},
                         {"suppFeat", "100000000"},
                         {"nsLoadLevelData",
                          {{{"loadLevelInformation", *slice_load_},
                            {"snssai", asked.at("/analyEventFilter/snssais/0"_json_pointer)}}}}}
                        .dump());
            });
        const std::string rates = "/3gpp-analyticsexposure/v1/adaes/subscriptions";
        outside_.add_route("POST", rates, [this, rates](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            const auto id = std::to_string(++rate_orders_);
            at_nef_[id] = json::parse(req.body);
            auto resp = http2::Response::json(201, at_nef_[id].dump());
            resp.headers.emplace("location", outside + rates + "/" + id);
            return resp;
        });
        outside_.add_route("GET", rates + "/{id}", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            const auto found = at_nef_.find(req.path_params.at("id"));
            return found == at_nef_.end()
                       ? http2::problem_response(404, "Not Found", "", std::nullopt)
                       : http2::Response::json(200, found->second.dump());
        });
        outside_.add_route("DELETE", rates + "/{id}", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            at_nef_.erase(req.path_params.at("id"));
            return empty();
        });
        outside_.start();
        for (int i = 0; i < 2; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
        outside = "https://127.0.0.1:" + std::to_string(outside_.local_port());
    }
    ~Adaes() override {
        ees_.reset();
        ecs_.reset();
        adaes_.reset();
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    void SetUp() override {
        const char* env = std::getenv("ADAES_REDIS_URL");
        const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
        try {
            sw::redis::Redis redis(url);
            for (const char* pattern : {"adaes-test*", "ecs-adaestest*", "ees-adaestest*"}) {
                std::vector<std::string> keys;
                redis.keys(pattern, std::back_inserter(keys));
                for (const auto& key : keys) {
                    redis.del(key);
                }
            }
        } catch (const std::exception&) {
            GTEST_SKIP() << "no Valkey at " << url;
        }
        for (const char* name : {"ADAES_REDIS_URL", "ECS_REDIS_URL", "EES_REDIS_URL"}) {
            ::setenv(name, url.c_str(), 1);
        }
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        // The scripted NEF: the NRF gives out a token only for what is registered.
        nf_test::register_test_nf("6c9e5f3a-1d2b-4c8e-9a10-000000001079", "NEF");
        mine = token_of(nf_test::kTestAfInstanceId);
        other = token_of("6c9e5f3a-1d2b-4c8e-9a10-000000001078");
        ASSERT_FALSE(mine.empty());
        ASSERT_FALSE(other.empty());
    }
    static http2::Response empty() {
        http2::Response resp;
        resp.status = 204;
        return resp;
    }
    static json game(const std::string& where) {
        return {{"easId", "game.example.com"},
                {"endPt", {{"fqdn", where + ".example.com"}}},
                {"acIds", {"game"}},
                {"svcContSupp", {"SOURCE_EES_EXECUTED"}}};
    }
    // A program with its settings changed.
    void spawn(std::optional<nf_test::SpawnedProcess>& nf,
               const char* path,
               const std::string& name,
               const char* env,
               int port,
               json change) {
        std::ifstream in(std::string(CONFIG_TEMPLATES) + "/" + name + ".json");
        auto cfg = json::parse(in);
        change["state_name"] = name == "adaes" ? "adaes-test" : name + "-adaestest";
        cfg.merge_patch(change);
        const auto file = std::string(::testing::TempDir()) + name + "-of-adaes.json";
        std::ofstream(file) << cfg.dump(2);
        ::setenv(env, file.c_str(), 1);
        nf.reset();
        nf.emplace(path);
        ::unsetenv(env);
        nf_test::wait_tcp_listening(port);
    }
    void start_adaes() {
        spawn(adaes_,
              ADAES_PATH,
              "adaes",
              "ADAES_CONFIG_FILE",
              7860,
              {{"nef_base_url", outside},
               {"val_services", kServices},
               {"group_consumers", {nf_test::kTestAfInstanceId}},
               {"collection_period_seconds", 1},
               {"statistics_window_seconds", 1},
               {"edge_sites", {{{"ees_id", "ees-here"}, {"base_url", kEes}, {"dnn", "edge1"}}}}});
    }
    void start_ecs(int most) {
        spawn(ecs_,
              ECS_PATH,
              "ecs",
              "ECS_CONFIG_FILE",
              7859,
              {{"nef_base_url", ""},
               {"edge_load",
                {{"adaes_base_url", kAdaes}, {"report_seconds", 1}, {"pause_seconds", 60}}},
               {"edge_data_networks",
                {{{"dnn", "edge1"}, {"dnais", {"dnai-here"}}, {"max_connections", most}},
                 {{"dnn", "edge2"}, {"dnais", {"dnai-far"}}}}}});
    }
    void start_ees(bool overload) {
        spawn(ees_,
              EES_PATH,
              "ees",
              "EES_CONFIG_FILE",
              7845,
              {{"ecs",
                {{"enabled", true},
                 {"base_url", kEcs},
                 {"lifetime_seconds", 30},
                 {"profile",
                  {{"eesId", "ees-here"},
                   {"appLocs", {"dnai-here"}},
                   {"svcContSupp", {"SOURCE_EES_EXECUTED"}}}}}},
               {"peer_ees", {{{"ees_id", "ees-far"}, {"base_url", outside}}}},
               {"overload", {{"enabled", overload}, {"dnn", "edge1"}}}});
    }
    // Phones with their game at this site. Those whose client cannot be moved by an EES stay.
    void play(int first, int last, bool movable) {
        for (int i = first; i <= last; ++i) {
            const auto name = "phone-" + std::to_string(i);
            json client{{"eecId", name},
                        {"ueId", "msisdn-9997000010" + std::to_string(i)},
                        {"acProfs", {{{"acId", "game"}}}}};
            if (movable) {
                client["eecSvcContSupp"] = {"SOURCE_EES_EXECUTED"};
            }
            const auto registered =
                call("POST", std::string(kEes) + "/eees-eecregistration/v1/registrations", client);
            ASSERT_EQ(registered.status, 201) << registered.body;
            const auto declared =
                call("POST",
                     std::string(kEes) + "/eees-easinfoprov/v1/declare",
                     {{"eecId", name}, {"acId", "game"}, {"selEasIds", {"game.example.com"}}});
            ASSERT_EQ(declared.status, 200) << declared.body;
        }
    }
    static std::string token_of(const std::string& instance_id) {
        nf_test::register_test_nf(instance_id, "AF");
        http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" + instance_id +
                   "&scope=ss-adae-el%20ss-adae-pa%20ss-adae-sup%20ss-adae-sa%20ss-adae-lruga%20ss-"
                   "adccf-dc%20eecs-"
                   "ae%20eecs-eesregistration%20"
                   "eees-easregistration%20eees-eecregistration%20eees-easinfoprov"
                   "&targetNfType=AF";
        const auto resp = nf_test::test_af_client().send(req);
        return resp.has_value() && resp->status == 200
                   ? json::parse(resp->body).at("access_token").get<std::string>()
                   : "";
    }
    http2::ClientResponse call(const std::string& method,
                               const std::string& url,
                               const json& body = nullptr,
                               std::optional<std::string> token = std::nullopt,
                               const std::string& type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (const auto used = token.value_or(mine); !used.empty()) {
            req.headers.emplace("authorization", "Bearer " + used);
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }
    static std::string location_of(const http2::ClientResponse& created) {
        const auto it = created.headers.find("location");
        return it == created.headers.end() ? "" : it->second;
    }
    json edge(json about) const {
        about["analyticsType"] = {{"category", "STATISTICS"}};
        about["notifUri"] = outside + "/news";
        return about;
    }
    std::vector<json> news() {
        const std::lock_guard lock(mutex_);
        return news_;
    }
    std::size_t moved() {
        const std::lock_guard lock(mutex_);
        return moved_.size();
    }
    // The load by one immediate report; null: there is none yet.
    json load_now(json about) {
        about["analyticsId"] = about.contains("destinationEesId") ? "EES" : "EDGE_PLATFORM";
        about["reportReq"] = {{"immRep", true}, {"notifMethod", "ONE_TIME"}};
        const auto resp = call("POST", std::string(kAdaes) + kEdgeLoad, edge(std::move(about)));
        return resp.status == 201
                   ? json::parse(resp.body).value("/report/output"_json_pointer, json())
                   : json();
    }

    json last_news() {
        const auto all = news();
        return all.empty() ? json() : all.back();
    }
    void slice_load(std::optional<int> percent) {
        const std::lock_guard lock(mutex_);
        slice_load_ = percent;
    }
    std::map<std::string, json> at_nef() {
        const std::lock_guard lock(mutex_);
        return at_nef_;
    }
    void travels(const std::string& phone, const std::vector<std::string>& cells) {
        json slots = json::array();
        const std::array starts{"2027-01-01T00:00:00Z", "2027-01-01T00:01:00Z"};
        for (std::size_t i = 0; i < cells.size(); ++i) {
            slots.push_back(slot(starts.at(i), 60, cells[i]));
        }
        const std::lock_guard lock(mutex_);
        ways_[phone] = std::move(slots);
    }
    void forget_at_nef() {
        const std::lock_guard lock(mutex_);
        at_nef_.clear();
    }

    std::string mine, other, outside;
    std::optional<nf_test::SpawnedProcess> adaes_, ecs_, ees_;

private:
    http2::Client client_{tls_of("hello-nf")};
    std::mutex mutex_;
    std::vector<json> news_;
    std::set<std::string> moved_;
    std::map<std::string, json> ways_; // the time slots of a phone
    std::optional<int> slice_load_;
    std::map<std::string, json> at_nef_; // subscriptions of the ADAES
    int rate_orders_ = 0;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server outside_;
    std::vector<std::thread> threads_;
    std::optional<nf_test::SpawnedProcess> nrf_;
};

TEST_F(Adaes, AnApplicationServerHearsHowItsSliceIsUsed) {
    start_adaes();
    ASSERT_TRUE(nf_test::wait_registered("AF", "ss-adae-sup"));
    const auto at = std::string(kAdaes) + "/ss-adae-sup/v1/slice-usage-pattern";
    EXPECT_EQ(call("POST", at, edge({{"sliceId", {{"sst", 1}}}, {"dnn", "cars"}})).status, 400);
    auto asked = edge({{"sliceId", {{"sst", 1}}}});
    asked["repReq"] = {{"immRep", true}};
    auto created = call("POST", at, asked);
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_FALSE(json::parse(created.body).contains("immNotif")) << "nothing is known yet";
    std::this_thread::sleep_for(1500ms);
    EXPECT_TRUE(news().empty()) << "the NEF has no data";
    slice_load(70);
    const auto output = [&] {
        const auto told = last_news();
        return told.is_null() ? json() : json::parse(told.at("output").get<std::string>());
    };
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !output().is_null(); }, 10s));
    EXPECT_EQ(output().at("highestLoadPercent"), 70);
    EXPECT_EQ(call("DELETE", location_of(created)).status, 204);

    // What was collected is still there after a restart.
    slice_load(std::nullopt);
    start_adaes();
    created = call("POST", at, asked);
    ASSERT_EQ(created.status, 201);
    const auto at_once = json::parse(created.body).at("immNotif").at("output").get<std::string>();
    EXPECT_EQ(json::parse(at_once).at("averageLoadPercent"), 70);
    EXPECT_FALSE(json::parse(call("GET", location_of(created)).body).contains("immNotif"));
}

TEST_F(Adaes, AnApplicationServerHearsHowFastItsPhonesAre) {
    start_adaes();
    ASSERT_TRUE(nf_test::wait_registered("AF", "ss-adae-pa"));
    const auto at = std::string(kAdaes) + "/ss-adae-pa/v1/application-performance";
    const auto asked = edge({{"valServiceId", "drive"},
                             {"analyticsId", "VAL_SESSION_PERF"},
                             {"valUeIds", {{{"valUeId", "msisdn-999700001079"}}}}});
    const auto created = call("POST", at, asked);
    ASSERT_EQ(created.status, 201) << created.body;
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return at_nef().size() == 1; }, 10s));
    auto order = at_nef().begin()->second;
    EXPECT_EQ(order.at("analyEventsSubs"),
              json::array({{{"analyEvent", "DN_PERFORMANCE"},
                            {"analyEventFilter", {{"dnn", "cars"}, {"snssai", {{"sst", 1}}}}},
                            {"tgtUe", {{"gpsi", "msisdn-999700001079"}}}}}));
    const auto report = [&](const std::string& uri, const char* rate) {
        return call("POST",
                    uri,
                    {{"notifId", order.at("notifId")},
                     {"analyEventNotifs",
                      {{{"analyEvent", "DN_PERFORMANCE"},
                        {"timeStamp", "2027-01-01T00:00:00Z"},
                        {"dnPerfInfos",
                         {{{"dnPerf",
                            {{{"perfData",
                               {{"avgTrafficRate", rate}, {"maxTrafficRate", "8 Mbps"}}}}}}}}}}}}},
                    "")
            .status;
    };
    EXPECT_EQ(report(order.at("notifUri").get<std::string>() + "x", "1 Mbps"), 404);
    EXPECT_EQ(report(order.at("notifUri"), "3 Mbps"), 204);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !news().empty(); }, 10s));
    EXPECT_EQ(
        last_news(),
        (json{{"valServerId", "drive-1"},
              {"valUeIds", {{{"valUeId", "msisdn-999700001079"}}}},
              {"analyticsOutput",
               {{"analyticsId", "VAL_SESSION_PERF"},
                {"valSess", {{"avgDataRate", "3000000 bps"}, {"maxDataRate", "8000000 bps"}}}}}}));

    // One order, also after a restart; a new one when the NEF has lost it.
    start_adaes();
    std::this_thread::sleep_for(2500ms);
    EXPECT_EQ(at_nef().size(), 1U);
    EXPECT_EQ(report(order.at("notifUri"), "3 Mbps"), 204);
    forget_at_nef();
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return at_nef().size() == 1; }, 10s));
    // Nobody asks any more, so the phone is not measured any more.
    EXPECT_EQ(call("DELETE", location_of(created)).status, 204);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return at_nef().empty(); }, 10s));
}

TEST_F(Adaes, AnApplicationServerHearsWhoTravelsTogether) {
    start_adaes();
    ASSERT_TRUE(nf_test::wait_registered("AF", "ss-adae-lruga"));
    const auto at = std::string(kAdaes) + "/ss-adae-lruga/v1/subscriptions";
    const auto of = [](const json& phones) {
        return json{{"analyticsFilt", {{"valTrgUes", phones}}}};
    };
    const auto asked = edge(of({"msisdn-1", "msisdn-2"}));
    EXPECT_EQ(call("POST", at, asked, other).status, 403) << "the operator has not named it";
    travels("msisdn-1", {"a", "b"});
    travels("msisdn-2", {"a", "b"});
    travels("msisdn-3", {"c", "d"});
    travels("msisdn-4", {"c", "d"});
    const auto created = call("POST", at, asked);
    ASSERT_EQ(created.status, 201) << created.body;
    const auto one = location_of(created);
    const auto groups = [&] {
        const auto told = last_news();
        return told.is_null()
                   ? json::array()
                   : told.value("/analyticsOutput/ueGroupRoute"_json_pointer, json::array());
    };
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return groups().size() == 1; }, 10s));
    EXPECT_EQ(groups()[0].at("valUes"), json({"msisdn-1", "msisdn-2"}));
    EXPECT_EQ(last_news().dump().find("nrCellId"), std::string::npos) << "not where they were";

    const std::string merge = "application/merge-patch+json";
    EXPECT_EQ(call("PATCH", one, of({"msisdn-3", "msisdn-4"})).status, 415);
    EXPECT_EQ(call("PATCH", one, {{"analyticsId", "GROUP_ROUTE"}}, mine, merge).status, 400);
    EXPECT_EQ(call("PATCH", one, of({"msisdn-3"}), mine, merge).status, 400);
    EXPECT_EQ(call("PATCH", one, of({"msisdn-3", "msisdn-4"}), other, merge).status, 403);
    EXPECT_EQ(call("PATCH", one, of({"msisdn-3", "msisdn-4"}), mine, merge).status, 200);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return groups().size() == 1 && groups()[0].at("valUes")[0] == "msisdn-3"; }, 10s));
    EXPECT_EQ(call("PUT", one, edge(of({"msisdn-1", "msisdn-3"}))).status, 200);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return groups().empty(); }, 10s));
    EXPECT_EQ(call("DELETE", one).status, 204);
    EXPECT_EQ(call("PUT", one, asked).status, 404);
}

TEST_F(Adaes, AnApplicationServerHearsHowLoadedASiteIs) {
    start_ecs(0);
    start_ees(false);
    start_adaes();
    ASSERT_TRUE(nf_test::wait_registered("AF", "ss-adae-el"));
    ASSERT_EQ(call("POST",
                   std::string(kEes) + "/eees-easregistration/v1/registrations",
                   {{"easProf", game("here")}})
                  .status,
              201);
    const auto at = std::string(kAdaes) + kEdgeLoad;
    EXPECT_EQ(call("POST", at, edge({{"dnn", "edge1"}}), "").status, 401);
    EXPECT_EQ(call("POST", at, edge(json::object())).status, 400);
    auto wrong = edge({{"dnn", "edge1"}});
    wrong["reportReq"] = {{"notifMethod", "PERIODIC"}};
    EXPECT_EQ(call("POST", at, wrong).status, 400);

    // By the word of the standard without the feature ADAE_Ext1, a text.
    const auto created = call("POST", at, edge({{"dnn", "edge1"}}));
    ASSERT_EQ(created.status, 201) << created.body;
    const auto one = location_of(created);
    EXPECT_EQ(call("GET", one, nullptr, other).status, 403);
    EXPECT_EQ(json::parse(call("GET", one).body), json::parse(created.body));
    const auto connections = [&] {
        const auto all = news();
        return all.empty() ? -1
                           : json::parse(all.back().at("analyticsOutput").get<std::string>())
                                 .at("platAnalytics")
                                 .at("easConn")
                                 .get<int>();
    };
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return connections() == 0; }, 20s));
    play(1, 3, false);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return connections() == 3; }, 20s));
    const auto told = news().size();
    std::this_thread::sleep_for(3s);
    EXPECT_EQ(news().size(), told) << "nothing has changed";

    // The subscription and what was collected are kept.
    start_adaes();
    EXPECT_EQ(call("GET", one).status, 200);
    EXPECT_EQ(load_now({{"dnn", "edge1"}}).at("platAnalytics").at("eesConn"), 3);
    EXPECT_EQ(call("DELETE", one, nullptr, other).status, 403);
    EXPECT_EQ(call("DELETE", one).status, 204);
    EXPECT_EQ(call("GET", one).status, 404);

    // A site that is silent is not available.
    ees_.reset();
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            return load_now({{"destinationEesId", "ees-here"}})
                       .value("/eesAnalytics/eesUnavailPer"_json_pointer, 0) == 100;
        },
        20s));
}

TEST_F(Adaes, AnEdgeServerReportsItsLoadToWhoAsks) {
    start_ecs(0);
    start_ees(false);
    ASSERT_TRUE(nf_test::wait_registered("AF", "ss-adccf-dc"));
    const auto at = std::string(kEes) + "/ss-adccf-dc/v1/subscriptions";
    json wanted{{"dataColEvnId", "EDGE_PLATFORM"},
                {"dataColReq",
                 {{"dataFormat", "JSON"}, {"repFreq", 1}, {"abstraction", 0}, {"accuracy", 100}}},
                {"notifUri", outside + "/news"}};
    auto wrong = wanted;
    wrong["dataColEvnId"] = "WEATHER";
    EXPECT_EQ(call("POST", at, wrong).status, 400);
    EXPECT_EQ(call("POST", at, wanted, "").status, 401);
    const auto created = call("POST", at, wanted);
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_GT(json::parse(created.body).at("duration").get<int>(), 0) << "it ends some time";
    const auto one = location_of(created);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return news().size() >= 2; }, 15s));
    EXPECT_EQ(json::parse(news()[0].at("dataOutput").at("dataOutput").get<std::string>()),
              (json{{"eesConn", 0}, {"eas", json::object()}}));
    EXPECT_EQ(call("PUT", one, wanted, other).status, 403);
    EXPECT_EQ(call("PATCH", one, {{"duration", 5}}).status, 415);
    const auto patched =
        call("PATCH", one, {{"duration", 1}}, std::nullopt, "application/merge-patch+json");
    EXPECT_EQ(patched.status, 200) << patched.body;
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return call("GET", one).status == 404; }, 10s));
}

TEST_F(Adaes, ApplicationsLeaveASiteThatHasTooMany) {
    start_adaes();
    start_ecs(2);
    ASSERT_TRUE(nf_test::wait_registered("AF", "eecs-ae"));
    // The next site, in the other data network.
    const auto servers = std::string(kEcs) + "/eecs-eesregistration/v1/registrations";
    ASSERT_EQ(call("POST",
                   servers,
                   {{"eesProf",
                     {{"eesId", "ees-far"},
                      {"endPt", {{"uri", outside}}},
                      {"easIds", {"game.example.com"}},
                      {"appLocs", {"dnai-far"}},
                      {"svcContSupp", {"SOURCE_EES_EXECUTED"}},
                      {"eecRegConf", false}}}})
                  .status,
              201);
    // Only a server in the data network may ask about it.
    const auto events = std::string(kEcs) + "/eecs-ae/v1/subscriptions";
    json wanted{{"requestorId", "ees-far"},
                {"events", {"EDN_OVERLOAD"}},
                {"ednInfo", {{"dnn", "edge1"}}},
                {"notifUri", outside + "/news"}};
    EXPECT_EQ(call("POST", events, wanted).status, 400);
    EXPECT_EQ(call("POST", events, wanted, other).status, 403);
    wanted["ednInfo"]["dnn"] = "edge2";
    EXPECT_EQ(call("POST", events, wanted).status, 400) << "it has no limit";

    start_ees(true);
    ASSERT_EQ(call("POST",
                   std::string(kEes) + "/eees-easregistration/v1/registrations",
                   {{"easProf", game("here")}})
                  .status,
              201);
    play(1, 2, true);
    std::this_thread::sleep_for(5s);
    EXPECT_EQ(moved(), 0) << "two are not too many";
    play(3, 5, true);
    // 5 of 2: 60 percent have to go. The load may be seen while the third and fourth come.
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return moved() >= 1; }, 30s));
    std::this_thread::sleep_for(4s);
    const auto gone = moved();
    EXPECT_LE(gone, 3);
    std::this_thread::sleep_for(3s);
    EXPECT_EQ(moved(), gone) << "first the load has to show it";
}

} // namespace
