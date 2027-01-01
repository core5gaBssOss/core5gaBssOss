// ADR-1032, step 1: the Edge Configuration Server through the real nrf, ecs and ees over mTLS with
// OAuth2, with a scripted NEF that says where a phone is and a phone that is told of changes.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "overload.hpp"
#include "partners.hpp"
#include "provisioning.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

const json kPlmn{{"mcc", "999"}, {"mnc", "70"}};
const json kOtherPlmn{{"mcc", "001"}, {"mnc", "01"}};
json tai(const char* tac) {
    return {{"plmnId", kPlmn}, {"tac", tac}};
}
json at(const char* tac) { // UserLocation
    return {{"nrLocation",
             {{"tai", tai(tac)}, {"ncgi", {{"plmnId", kPlmn}, {"nrCellId", "000000010"}}}}}};
}
// An EES with the game at its place, one tracking area.
json harbour() {
    return {{"eesId", "ees-harbour"},
            {"endPt", {{"uri", "https://harbour.edge.test"}}},
            {"easIds", {"game.example.com", "map.example.com"}},
            {"provId", "edge-one"},
            {"svcArea", {{"topServAr", {{"tais", {tai("000001")}}}}}},
            {"appLocs", {"dnai-harbour"}},
            {"svcContSupp", {"EEC_INITIATED"}},
            {"eecRegConf", false}};
}
json airport() {
    auto out = harbour();
    out["eesId"] = "ees-airport";
    out["endPt"] = {{"uri", "https://airport.edge.test"}};
    out["svcArea"]["topServAr"]["tais"] = {tai("000002")};
    out["appLocs"] = {"dnai-airport"};
    out["provId"] = "edge-two";
    return out;
}
json client_of(const char* server) {
    return {{"acId", "app"}, {"eass", {{{"easId", server}}}}};
}

bool serves(const json& profile, const json& request, const char* tac = nullptr) {
    auto wanted = ecs::wanted_of(request);
    if (tac != nullptr) {
        ecs::add_user_location(wanted.place, at(tac));
    }
    return ecs::serves(profile, wanted);
}

TEST(EcsProvisioning, AServerServesThePhonesInItsArea) {
    EXPECT_TRUE(serves(harbour(), json::object(), "000001"));
    EXPECT_FALSE(serves(harbour(), json::object(), "000002"));
    EXPECT_TRUE(serves(harbour(), json::object())) << "nobody knows where the phone is";
    auto everywhere = harbour();
    everywhere.erase("svcArea");
    EXPECT_TRUE(serves(everywhere, json::object(), "000002"));
    auto national = harbour();
    national["svcArea"]["topServAr"] = {{"plmnIds", {kPlmn}}};
    EXPECT_TRUE(serves(national, json::object(), "000002"));
    const auto in = [](const json& plmn) { return json{{"connInfo", {{{"plmnId", plmn}}}}}; };
    EXPECT_TRUE(serves(national, in(kPlmn)));
    EXPECT_FALSE(serves(national, in(kOtherPlmn)));
    EXPECT_TRUE(serves(harbour(), in(kPlmn))) << "the network does not say which area";
}

TEST(EcsProvisioning, AServerHasWhatOneApplicationNeeds) {
    const auto apps = [](json profiles) { return json{{"acProfs", std::move(profiles)}}; };
    EXPECT_TRUE(serves(harbour(), apps({client_of("game.example.com")})));
    EXPECT_FALSE(serves(harbour(), apps({client_of("film.example.com")})));
    EXPECT_TRUE(
        serves(harbour(), apps({client_of("film.example.com"), client_of("map.example.com")})));
    auto moving = client_of("game.example.com");
    moving["acSvcContSupp"] = {"EEC_INITIATED"};
    EXPECT_TRUE(serves(harbour(), apps({moving})));
    moving["acSvcContSupp"] = {"SOURCE_EAS_DECIDED"};
    EXPECT_FALSE(serves(harbour(), apps({moving})));

    EXPECT_TRUE(serves(harbour(), {{"ecspIds", {"edge-one"}}}));
    EXPECT_FALSE(serves(harbour(), {{"ecspIds", {"edge-two"}}}));
    EXPECT_FALSE(serves(harbour(), {{"eecSvcContSupp", {"SOURCE_EES_EXECUTED"}}}));
    EXPECT_FALSE(serves(harbour(), {{"satelliteId", "sat-1"}}));
    auto flying = harbour();
    flying["ueServingSat"] = {{"satId", "sat-1"}};
    EXPECT_TRUE(serves(flying, {{"satelliteId", "sat-1"}}));

    auto closed = harbour();
    closed["allowedMNOsInfo"]["game.example.com"] = {kOtherPlmn};
    auto game = apps({client_of("game.example.com")});
    game["connInfo"] = {{{"plmnId", kPlmn}}};
    EXPECT_FALSE(serves(closed, game));
    game["connInfo"] = {{{"plmnId", kOtherPlmn}}};
    EXPECT_TRUE(serves(closed, game));
}

TEST(EcsProvisioning, AnAnswerSaysHowToReachEachDataNetwork) {
    const auto edns = ecs::parse_edns(json::parse(R"([
        {"dnn": "edge1", "snssai": {"sst": 1}, "dnais": ["dnai-harbour"],
         "tais": [{"plmnId": {"mcc": "999", "mnc": "70"}, "tac": "000001"}]},
        {"dnn": "edge2", "dnais": ["dnai-airport"]}])"));
    ASSERT_TRUE(edns.has_value()) << edns.error();
    const auto now = ecs::Clock::now();
    auto client = client_of("game.example.com");
    client["prefEcsps"] = {"edge-two"};
    const auto wanted = ecs::wanted_of({{"acProfs", {client}}});
    std::vector<ecs::Server> servers{{.profile = harbour(), .expires = now + 60s},
                                     {.profile = airport(), .expires = std::nullopt}};
    const auto out = ecs::edn_configuration(servers, wanted, *edns, now, 1h);
    ASSERT_EQ(out.size(), 2) << out;
    EXPECT_EQ(out[0].at("ednConInfo"), (json{{"dnn", "edge2"}})) << "the preferred provider first";
    EXPECT_EQ(out[0].at("lifeTime"), sbi_core::format_rfc3339(now + 1h));
    EXPECT_EQ(out[1].at("ednConInfo").at("snssai"), (json{{"sst", 1}}));
    EXPECT_EQ(out[1].at("lifeTime"), sbi_core::format_rfc3339(now + 60s)) << "then it is gone";
    const auto& server = out[1].at("eess").at(0);
    EXPECT_EQ(server.at("eesId"), "ees-harbour");
    EXPECT_EQ(server.at("easIds"), json({"game.example.com"})) << "only what was asked for";
    EXPECT_EQ(server.at("ecspInfo"), "edge-one");
    EXPECT_EQ(server.at("svcArea"), (json{{"nwAreaInfo", {{"tais", {tai("000001")}}}}}));

    servers[0].expires = now - 1s;
    EXPECT_EQ(ecs::edn_configuration(servers, wanted, *edns, now, 1h).size(), 1);
    EXPECT_FALSE(ecs::parse_edns(json::parse(R"([{"dnn": ""}])")).has_value());
    EXPECT_FALSE(ecs::parse_edns(json::parse(R"([{"dnn": "a", "typo": 1}])")).has_value());
}

TEST(EcsProvisioning, WhatItCannotDoIsNamed) {
    EXPECT_FALSE(ecs::not_supported({{"acProfs", {client_of("a")}}}));
    EXPECT_FALSE(ecs::not_supported({{"eecTriggerRequest", false}}));
    EXPECT_EQ(ecs::not_supported({{"eecTriggerRequest", true}}), "eecTriggerRequest");
    EXPECT_EQ(
        ecs::not_supported({{"appInfo", {{{"acProf", client_of("a")}, {"appGroupProfile", {}}}}}}),
        "appInfo/appGroupProfile");
    EXPECT_FALSE(ecs::profile_error(harbour()));
    for (const auto& [name, value] :
         std::map<std::string, json>{{"eesId", ""},
                                     {"provId", ""},
                                     {"endPt", json::object()},
                                     {"allowedMNOsInfo", {{"film.example.com", {kPlmn}}}}}) {
        auto profile = harbour();
        profile[name] = value;
        EXPECT_TRUE(ecs::profile_error(profile)) << name;
    }
}

constexpr const char* kBase = "https://127.0.0.1:7859";
constexpr const char* kRegistrations = "/eecs-eesregistration/v1/registrations";
constexpr const char* kSubscriptions = "/eecs-serviceprovisioning/v1/subscriptions";
constexpr const char* kPhone = "msisdn-99970000101";

class Ecs : public ::testing::Test {
protected:
    static http2::TlsConfig tls_of(const char* nf) {
        return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
                .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
                .ca_path = CERTS_DIR "/ca/ca.crt",
                .verify = {}};
    }

    Ecs() : outside_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        // The NEF: a report at once, and where to send the next.
        outside_.add_route("POST",
                           "/3gpp-monitoring-event/v1/{af}/subscriptions",
                           [this](const http2::Request& req) {
                               auto body = json::parse(req.body);
                               const std::lock_guard lock(mutex_);
                               const auto id = std::to_string(++asked);
                               if (body.at("monitoringType") == "LOCATION_REPORTING") {
                                   body["monitoringEventReport"] = {
                                       {"monitoringType", "LOCATION_REPORTING"},
                                       {"locationInfo", {{"userLocation", at(place.c_str())}}}};
                                   if (!body.contains("maximumNumberOfReports")) {
                                       follow_uri = body.at("notificationDestination");
                                   }
                               }
                               open[id] = body;
                               auto resp = http2::Response::json(201, body.dump());
                               resp.headers.emplace(
                                   "location", "/3gpp-monitoring-event/v1/af/subscriptions/" + id);
                               return resp;
                           });
        outside_.add_route("DELETE",
                           "/3gpp-monitoring-event/v1/{af}/subscriptions/{id}",
                           [this](const http2::Request& req) {
                               const std::lock_guard lock(mutex_);
                               http2::Response resp;
                               resp.status = open.erase(req.path_params.at("id")) != 0 ? 204 : 404;
                               return resp;
                           });
        outside_.add_route("POST", "/phone", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            told.push_back(json::parse(req.body));
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        // The server of another provider, for a phone here (ADR-1045).
        outside_.add_route("POST", "/eecs-esp/v1/request", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            asked_partner.push_back(json::parse(req.body));
            http2::Response none;
            none.status = 404;
            return partner_has.is_null()
                       ? none
                       : http2::Response::json(
                             200, json{{"ednConfigInfo", json::array({partner_has})}}.dump());
        });
        outside_.start();
        for (int i = 0; i < 3; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
        outside_base = "https://127.0.0.1:" + std::to_string(outside_.local_port());
    }
    ~Ecs() override {
        ees_.reset();
        ecs_.reset();
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    void SetUp() override {
        const char* env = std::getenv("ECS_REDIS_URL");
        const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
        try {
            sw::redis::Redis redis(url);
            for (const char* pattern : {"ecs-test*", "ees-ecstest*"}) {
                std::vector<std::string> keys;
                redis.keys(pattern, std::back_inserter(keys));
                for (const auto& key : keys) {
                    redis.del(key);
                }
            }
        } catch (const std::exception&) {
            GTEST_SKIP() << "no Valkey at " << url;
        }
        ::setenv("EES_REDIS_URL", url.c_str(), 1);
    }
    static std::string write(const char* from, const char* name, const json& change) {
        std::ifstream in(from);
        auto cfg = json::parse(in);
        cfg.merge_patch(change);
        const auto path = std::string(::testing::TempDir()) + name;
        std::ofstream(path) << cfg.dump(2);
        return path;
    }
    void start(json change = json::object()) {
        change["state_name"] = "ecs-test";
        change["nef_base_url"] = outside_base;
        config_ = write(ECS_CONFIG_TEMPLATE, "ecs.json", change);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nf_test::register_test_nf("6c9e5f3a-1d2b-4c8e-9a10-0000000010e0", "NEF");
        restart();
        ASSERT_TRUE(nf_test::wait_registered("AF", "eecs-eesregistration"));
        mine = token_of(nf_test::kTestAfInstanceId);
        other = token_of("6c9e5f3a-1d2b-4c8e-9a10-000000001032");
        ASSERT_FALSE(mine.empty());
        ASSERT_FALSE(other.empty());
    }
    void restart() {
        ecs_.reset();
        ::setenv("ECS_CONFIG_FILE", config_.c_str(), 1);
        ecs_.emplace(ECS_PATH);
        ::unsetenv("ECS_CONFIG_FILE");
        nf_test::wait_tcp_listening(7859);
    }
    void start_ees() {
        const auto config = write(EES_CONFIG_TEMPLATE,
                                  "ees-of-ecs.json",
                                  {{"state_name", "ees-ecstest"},
                                   {"ecs",
                                    {{"enabled", true},
                                     {"base_url", kBase},
                                     {"lifetime_seconds", 10},
                                     {"profile", {{"eesId", "ees-real"}}}}}});
        ::setenv("EES_CONFIG_FILE", config.c_str(), 1);
        ees_.emplace(EES_PATH);
        ::unsetenv("EES_CONFIG_FILE");
        nf_test::wait_tcp_listening(7845);
        ASSERT_TRUE(nf_test::wait_registered("AF", "eees-easregistration"));
    }
    void stop_ees() { ees_.reset(); }

    static std::string token_of(const std::string& instance_id) {
        nf_test::register_test_nf(instance_id, "AF");
        http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" + instance_id +
                   "&scope=eecs-eesregistration%20eecs-serviceprovisioning%20"
                   "eecs-targeteesdiscovery%20eecs-esp%20eecs-eim%20eecs-ecsdiscovery%20"
                   "eees-easregistration%20eees-easinfoprov&targetNfType=AF";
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
        req.url = path.starts_with("https") ? path : kBase + path;
        const auto used = token.value_or(mine);
        if (!used.empty()) {
            req.headers.emplace("authorization", "Bearer " + used);
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }
    static std::string location_of(const http2::ClientResponse& created) {
        const auto it = created.headers.find("location");
        return it == created.headers.end() ? "" : it->second;
    }
    http2::ClientResponse add(json profile, std::optional<std::string> token = std::nullopt) {
        return call("POST", kRegistrations, {{"eesProf", std::move(profile)}}, std::move(token));
    }
    http2::ClientResponse ask(json request) {
        request["eecId"] = "phone-1";
        return call("POST", "/eecs-serviceprovisioning/v1/request", request);
    }
    json subscription(const char* server = "game.example.com") const {
        return {{"eecId", "phone-1"},
                {"ueId", kPhone},
                {"acProfs", {client_of(server)}},
                {"notificationDestination", outside_base + "/phone"}};
    }
    static std::vector<std::string> servers_in(const json& answer) {
        std::vector<std::string> out;
        for (const auto& network : answer.at("ednCnfgInfo")) {
            for (const auto& server : network.at("eess")) {
                out.push_back(server.at("eesId"));
            }
        }
        return out;
    }
    std::vector<json> news() {
        const std::lock_guard lock(mutex_);
        return told;
    }
    bool told_times(std::size_t times) {
        return nf_test::wait_until_ready([&] { return news().size() >= times; }, 15s);
    }
    std::string phone_uri() {
        const std::lock_guard lock(mutex_);
        return follow_uri;
    }
    std::size_t open_at_nef() {
        const std::lock_guard lock(mutex_);
        return open.size();
    }

    using Names = std::vector<std::string>;
    std::string mine, other, outside_base;
    std::string place = "000001";
    std::map<std::string, json> open; // subscriptions at the NEF
    std::string follow_uri;
    int asked = 0;
    std::vector<json> told;
    std::vector<json> asked_partner; // what our server sent it
    json partner_has;
    http2::Client client{tls_of("hello-nf")};

private:
    std::string config_;
    std::mutex mutex_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server outside_;
    std::vector<std::thread> threads_;
    std::optional<nf_test::SpawnedProcess> nrf_, ecs_, ees_;
};

TEST_F(Ecs, APhoneIsToldTheServerWhereItIs) {
    start({{"edge_data_networks",
            {{{"dnn", "edge1"}, {"dnais", {"dnai-harbour"}}},
             {{"dnn", "edge2"}, {"dnais", {"dnai-airport"}}}}}});
    EXPECT_EQ(ask(json::object()).status, 204) << "no server yet";
    ASSERT_EQ(add(harbour()).status, 201);
    ASSERT_EQ(add(airport()).status, 201);

    // It says itself where it is.
    const json game{{"acProfs", {client_of("game.example.com")}},
                    {"locInf", {{"userLocation", at("000002")}}}};
    const auto answer = ask(game);
    ASSERT_EQ(answer.status, 200) << answer.body;
    const auto found = json::parse(answer.body);
    EXPECT_EQ(servers_in(found), Names{"ees-airport"});
    EXPECT_EQ(found["ednCnfgInfo"][0]["ednConInfo"]["dnn"], "edge2");
    EXPECT_EQ(asked, 0);

    // The NEF says it, and keeps nothing of the question.
    const auto from_nef = ask({{"ueId", kPhone}});
    ASSERT_EQ(from_nef.status, 200) << from_nef.body;
    EXPECT_EQ(servers_in(json::parse(from_nef.body)), Names{"ees-harbour"});
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(open_at_nef(), 0);

    EXPECT_EQ(ask({{"acProfs", {client_of("film.example.com")}}}).status, 204);
    EXPECT_EQ(
        ask({{"acProfs", {client_of("a")}}, {"appInfo", {{{"acProf", client_of("a")}}}}}).status,
        400);
    EXPECT_EQ(call("POST", "/eecs-serviceprovisioning/v1/request", {{"eecId", "a"}}, "").status,
              401);
}

TEST_F(Ecs, AServerFindsAnotherForAPhoneThatMoves) {
    start();
    ASSERT_EQ(add(harbour()).status, 201);
    ASSERT_EQ(add(airport()).status, 201);
    const auto target = [&](const std::string& more) {
        return call("GET",
                    "/eecs-targeteesdiscovery/v1/ees-profiles?ees-id=ees-harbour"
                    "&eas-id=game.example.com" +
                        more);
    };
    const auto where = [](const char* tac) {
        return "&ue-location=" + sbi_core::uri::encode_query_value(
                                     json{{"nwAreaInfo", {{"tais", {tai(tac)}}}}}.dump());
    };
    const auto found = target(where("000002") + "&ac-svc-cont-supp=EEC_INITIATED");
    ASSERT_EQ(found.status, 200) << found.body;
    EXPECT_EQ(servers_in(json::parse(found.body)), Names{"ees-airport"});
    EXPECT_EQ(target("&target-dnai=dnai-airport").status, 200);
    EXPECT_EQ(target("&target-dnai=dnai-harbour").status, 404) << "that is where it comes from";
    EXPECT_EQ(target(where("000003")).status, 404);
    EXPECT_EQ(target("&acrScenarios=SOURCE_EES_EXECUTED&srvContSupp=true").status, 404);
    EXPECT_EQ(target("&mcc=999&mnc=70").status, 200);
    EXPECT_EQ(target("&bdl-id=b").status, 400);
    EXPECT_EQ(target("&ue-location=x").status, 400);
    EXPECT_EQ(call("GET", "/eecs-targeteesdiscovery/v1/ees-profiles?ees-id=a").status, 400);
}

TEST_F(Ecs, ASubscriberIsToldWhenItMovesAndWhenServersChange) {
    start();
    EXPECT_EQ(call("POST", kSubscriptions, subscription()).status, 403) << "no server serves it";
    const auto first = add(harbour());
    ASSERT_EQ(first.status, 201);
    ASSERT_EQ(add(airport()).status, 201);

    auto without = subscription();
    without.erase("notificationDestination");
    EXPECT_EQ(call("POST", kSubscriptions, without).status, 400);
    const auto created = call("POST", kSubscriptions, subscription());
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_TRUE(json::parse(created.body).contains("expTime"));
    const auto uri = location_of(created);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !phone_uri().empty(); }, 15s));
    EXPECT_TRUE(news().empty()) << "nothing has changed";

    // It moves to the airport.
    const json report{{"monitoringEventReports",
                       {{{"monitoringType", "LOCATION_REPORTING"},
                         {"locationInfo", {{"userLocation", at("000002")}}}}}}};
    EXPECT_EQ(call("POST", phone_uri(), report, "").status, 204);
    ASSERT_TRUE(told_times(1));
    EXPECT_EQ(news()[0].at("subId"), uri.substr(uri.rfind('/') + 1));
    EXPECT_EQ(servers_in(news()[0]), Names{"ees-airport"});

    // The harbour has a new address, which is nothing to it; then the airport has.
    auto moved = harbour();
    moved["endPt"] = {{"uri", "https://harbour2.edge.test"}};
    EXPECT_EQ(call("PUT", location_of(first), {{"eesProf", moved}}).status, 200);
    auto renewed = airport();
    renewed["endPt"] = {{"uri", "https://airport2.edge.test"}};
    ASSERT_EQ(add(renewed).status, 201) << "it takes the place of its old registration";
    ASSERT_TRUE(told_times(2));
    EXPECT_EQ(news()[1]["ednCnfgInfo"][0]["eess"][0]["endPt"], renewed["endPt"]);

    // After a restart it knows the phone, the place and what it has told.
    restart();
    std::this_thread::sleep_for(2s);
    EXPECT_EQ(news().size(), 2);
    EXPECT_EQ(call("DELETE", uri).status, 204);
    EXPECT_EQ(call("DELETE", uri).status, 404);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return open_at_nef() == 0; }, 15s))
        << "the phone is not followed any more";
}

TEST_F(Ecs, ARegistrationAndASubscriptionAreTheirOwners) {
    start({{"providers",
            {{"edge-one", {std::string(nf_test::kTestAfInstanceId)}},
             {"edge-two", {std::string(nf_test::kTestAfInstanceId)}}}}});
    const auto patch = [&](const std::string& uri, const json& body) {
        return call("PATCH", uri, body, std::nullopt, "application/merge-patch+json");
    };
    EXPECT_EQ(add(harbour(), other).status, 403) << "not its provider";
    const auto created = add(harbour());
    ASSERT_EQ(created.status, 201) << created.body;
    const auto uri = location_of(created);
    EXPECT_EQ(json::parse(call("GET", uri).body).at("eesProf"), harbour());
    EXPECT_EQ(call("GET", uri, nullptr, other).status, 403);
    EXPECT_EQ(call("DELETE", uri, nullptr, other).status, 403);
    EXPECT_EQ(call("PUT", uri, {{"eesProf", airport()}}).status, 400) << "another eesId";
    EXPECT_EQ(call("PATCH", uri, {{"expTime", nullptr}}).status, 415);
    EXPECT_EQ(patch(uri, {{"expTime", "2020-01-01T00:00:00Z"}}).status, 400);

    const auto subscribed = call("POST", kSubscriptions, subscription());
    ASSERT_EQ(subscribed.status, 201) << subscribed.body;
    const auto phone = location_of(subscribed);
    auto changed = subscription("map.example.com");
    EXPECT_EQ(call("PUT", phone, changed, other).status, 403);
    EXPECT_EQ(call("PUT", phone, changed).status, 200);
    changed["ueId"] = "msisdn-99970000102";
    EXPECT_EQ(call("PUT", phone, changed).status, 400) << "the phone cannot change";
    EXPECT_EQ(patch(phone, {{"acProfs", {client_of("film.example.com")}}}).status, 403);

    // Both end when they are not renewed.
    const auto soon = [] {
        return json{{"expTime", sbi_core::format_rfc3339(std::chrono::system_clock::now() + 3s)}};
    };
    const auto patched = patch(phone, soon());
    ASSERT_EQ(patched.status, 200) << patched.body;
    EXPECT_EQ(json::parse(patched.body)["acProfs"][0]["eass"][0]["easId"], "map.example.com");
    ASSERT_EQ(patch(uri, soon()).status, 200);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return call("GET", uri).status == 404; }, 10s));
    EXPECT_EQ(call("DELETE", phone).status, 404);
    EXPECT_EQ(ask(json::object()).status, 204);
}

TEST_F(Ecs, ARealEesTellsItWhichApplicationsItHas) {
    start();
    start_ees();
    const json film{{"acProfs", {client_of("film.example.com")}}};
    EXPECT_EQ(ask(film).status, 204);
    const json server{
        {"easProf", {{"easId", "film.example.com"}, {"endPt", {{"fqdn", "film.edge.test"}}}}}};
    const std::string ees = "https://127.0.0.1:7845";
    const auto created = call("POST", ees + "/eees-easregistration/v1/registrations", server);
    ASSERT_EQ(created.status, 201) << created.body;
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return ask(film).status == 200; }, 20s));
    const auto found = json::parse(ask(film).body)["ednCnfgInfo"][0]["eess"][0];
    EXPECT_EQ(found["eesId"], "ees-real");
    EXPECT_EQ(found["endPt"]["uri"], ees) << "where the phone goes on";

    // It is renewed before its 10 seconds are over, and comes back after the ECS was away.
    std::this_thread::sleep_for(11s);
    EXPECT_EQ(ask(film).status, 200);
    restart();
    EXPECT_EQ(ask(film).status, 200);
    EXPECT_EQ(call("DELETE", location_of(created)).status, 204);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return ask(film).status == 204; }, 20s));
    EXPECT_EQ(ask(json::object()).status, 200) << "the server itself is there still";
    stop_ees();
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return ask(json::object()).status == 204; }, 20s));
}

// ADR-1057: the phones of a group tell the EES which server they chose.
TEST_F(Ecs, AGroupHasOneServerWhoeverChoosesFirst) {
    start();
    start_ees();
    const std::string ees = "https://127.0.0.1:7845";
    const auto add_server = [&](const char* name) {
        return call("POST",
                    ees + "/eees-easregistration/v1/registrations",
                    {{"easProf", {{"easId", "game.example.com"}, {"endPt", {{"fqdn", name}}}}}});
    };
    const auto first = add_server("one.edge.test");
    ASSERT_EQ(first.status, 201);
    ASSERT_EQ(add_server("two.edge.test").status, 201);
    const auto choose = [&](const char* name) {
        return call("POST",
                    ees + "/eees-easinfoprov/v1/declare",
                    {{"eecId", "phone-1"},
                     {"acId", "game-client"},
                     {"reqType", "EAS_SELECTION"},
                     {"appGrpId", "team-red"},
                     {"selEasIds", {"game.example.com"}},
                     {"selEasEndPoints", {{{"fqdn", name}}}}});
    };
    // The EES has to be known at the ECS first.
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return choose("one.edge.test").status == 204; }, 20s));
    EXPECT_EQ(choose("one.edge.test").status, 204);
    const auto second = choose("two.edge.test");
    ASSERT_EQ(second.status, 200) << second.body;
    EXPECT_EQ(json::parse(second.body), (json{{"comEasEndpoint", {{"fqdn", "one.edge.test"}}}}))
        << "of this EES, so without comEesEndpoint";

    // When it goes the group is free again.
    ASSERT_EQ(call("DELETE", location_of(first)).status, 204);
    EXPECT_TRUE(
        nf_test::wait_until_ready([&] { return choose("two.edge.test").status == 204; }, 25s));

    // Another EES is first.
    ASSERT_EQ(add(harbour()).status, 201);
    const json theirs{{"appGroupId", "team-blue"},
                      {"easId", "game.example.com"},
                      {"easEndpoints", {{{"fqdn", "far.edge.test"}}}},
                      {"eesEndpoint", {{"uri", "https://harbour.edge.test"}}}};
    ASSERT_EQ(
        call("POST", "/eecs-eim/v1/bindings", {{"requestorId", "ees-harbour"}, {"binding", theirs}})
            .status,
        201);
    const auto away = call("POST",
                           ees + "/eees-easinfoprov/v1/declare",
                           {{"eecId", "phone-2"},
                            {"acId", "game-client"},
                            {"reqType", "EAS_SELECTION"},
                            {"appGrpId", "team-blue"},
                            {"selEasIds", {"game.example.com"}}});
    ASSERT_EQ(away.status, 200) << away.body;
    const auto told_it = json::parse(away.body);
    EXPECT_EQ(told_it["comEasEndpoint"], theirs["easEndpoints"][0]);
    EXPECT_EQ(told_it["comEesEndpoint"], theirs["eesEndpoint"]);
}

// ADR-1045. The partner's server is played by `other`.
constexpr const char* kPartner = "6c9e5f3a-1d2b-4c8e-9a10-000000001032";
constexpr const char* kPartnerSubscriptions = "/eecs-esp/v1/subscriptions";

// ADR-1078
TEST(EcsOverload, TheShareThatHasToMove) {
    EXPECT_EQ(ecs::relocation_ratio(10, 0), 0) << "no limit";
    EXPECT_EQ(ecs::relocation_ratio(10, 10), 0);
    EXPECT_EQ(ecs::relocation_ratio(4, 2), 50);
    EXPECT_EQ(ecs::relocation_ratio(3, 2), 34) << "33 percent would leave too many";
    const auto edn = [](int most) { return json{{"dnn", "edge1"}, {"max_connections", most}}; };
    EXPECT_TRUE(ecs::parse_edns(json::array({edn(5)})).has_value());
    EXPECT_FALSE(ecs::parse_edns(json::array({edn(-1)})).has_value());
    EXPECT_FALSE(ecs::parse_edns(json::array({edn(5), edn(6)})).has_value())
        << "which of them counts?";
}

TEST(EcsPartners, WhatAnAgreementSays) {
    const auto parsed = ecs::parse_partners(json::parse(R"([
        {"name": "a", "ecs_base_url": "https://a.test", "caller": "id-a", "federation_id": "f",
         "shares": ["edge-one"], "networks": [{"mcc": "001", "mnc": "01"}],
         "offers": {"p": ["film.example.com"]}, "snssai": {"sst": 1}, "dnn": "edge"},
        {"name": "b", "ecs_base_url": "https://b.test"}])"));
    ASSERT_TRUE(parsed.has_value()) << parsed.error();
    const auto& a = parsed->at(0);
    EXPECT_EQ(ecs::partner_of(*parsed, "id-a"), &a);
    EXPECT_EQ(ecs::partner_of(*parsed, ""), nullptr) << "b may not ask";
    EXPECT_EQ(ecs::shared_with(a, {{.profile = harbour()}, {.profile = airport()}}).size(), 1U);
    EXPECT_EQ(
        ecs::shared_with(parsed->at(1), {{.profile = harbour()}, {.profile = airport()}}).size(),
        2U);
    const auto wanted = [](const char* server, const json& plmn) {
        return ecs::wanted_of(
            {{"acProfs", {client_of(server)}}, {"connInfo", {{{"plmnId", plmn}}}}});
    };
    EXPECT_TRUE(ecs::may_serve(a, wanted("film.example.com", kOtherPlmn)));
    EXPECT_FALSE(ecs::may_serve(a, wanted("film.example.com", kPlmn)));
    EXPECT_FALSE(ecs::may_serve(a, wanted("game.example.com", kOtherPlmn)));
    EXPECT_TRUE(ecs::may_serve(parsed->at(1), wanted("game.example.com", kPlmn)));
    EXPECT_TRUE(ecs::in_federation(a, json::object()));
    EXPECT_FALSE(ecs::in_federation(a, {{"fedInfo", {{{"federationId", "g"}}}}}));
    EXPECT_EQ(ecs::ecs_profile(a), json::parse(R"({"endPt": {"uri": "https://a.test"},
        "suppPlmns": [{"plmnId": {"mcc": "001", "mnc": "01"},
                       "suppEcsps": [{"ecspId": "p", "easIds": ["film.example.com"]}],
                       "pduConf": {"snssai": {"sst": 1}, "dnn": "edge"}}]})"));
    for (const auto* wrong :
         {R"({})",
          R"([{"name": "a"}])",
          R"([{"name": "a", "ecs_base_url": "http://a"}])",
          R"([{"name": "a", "ecs_base_url": "https://a", "dnn": "x"}])",
          R"([{"name": "a", "ecs_base_url": "https://a", "offers": {"p": []}}])",
          R"([{"name": "a", "ecs_base_url": "https://a", "caller": "x"},
                                  {"name": "b", "ecs_base_url": "https://b", "caller": "x"}])"}) {
        EXPECT_FALSE(ecs::parse_partners(json::parse(wrong)).has_value()) << wrong;
    }
}

TEST_F(Ecs, APartnerSeesOnlyWhatTheAgreementShares) {
    start({{"partners",
            {{{"name", "north"},
              {"ecs_base_url", outside_base},
              {"caller", kPartner},
              {"federation_id", "north-south"},
              {"shares", {"edge-one"}}}}}});
    ASSERT_EQ(add(airport()).status, 201);
    const auto request = [&](json body, const std::string& token) {
        return call("POST", "/eecs-esp/v1/request", body, token);
    };
    EXPECT_EQ(request(json::object(), mine).status, 403) << "no agreement with this caller";
    EXPECT_EQ(request({{"fedInfo", {{{"federationId", "x"}}}}}, other).status, 403);
    EXPECT_EQ(request(json::object(), other).status, 404) << "the airport is not shared";

    const json subscription{{"notifUri", outside_base + "/phone"},
                            {"fedInfo", {{{"federationId", "north-south"}}}},
                            {"acProfs", {client_of("game.example.com")}}};
    const auto created = call("POST", kPartnerSubscriptions, subscription, other);
    ASSERT_EQ(created.status, 201) << created.body;
    EXPECT_TRUE(json::parse(created.body).contains("expTime"));
    const auto uri = location_of(created);

    ASSERT_EQ(add(harbour()).status, 201);
    ASSERT_TRUE(told_times(1));
    EXPECT_EQ(news()[0].at("subscId"), uri.substr(uri.rfind('/') + 1));
    const auto networks = news()[0].at("ednConfigInfo");
    ASSERT_EQ(networks.size(), 1U);
    ASSERT_EQ(networks[0].at("eess").size(), 1U);
    EXPECT_EQ(networks[0].at("eess")[0].at("eesId"), "ees-harbour");
    const auto found = request({{"locInfo", {{"userLocation", at("000001")}}}}, other);
    ASSERT_EQ(found.status, 200) << found.body;
    EXPECT_EQ(json::parse(found.body)["ednConfigInfo"][0]["eess"][0]["eesId"], "ees-harbour");
    EXPECT_TRUE(asked_partner.empty()) << "a partner's question is not passed on";

    EXPECT_EQ(call("GET", uri, nullptr, mine).status, 403);
    EXPECT_EQ(call("PATCH", uri, json{{"expTime", "2000-01-01T00:00:00Z"}}, other).status, 415);
    const auto patched = call("PATCH",
                              uri,
                              json{{"acProfs", {client_of("film.example.com")}}},
                              other,
                              "application/merge-patch+json");
    ASSERT_EQ(patched.status, 200) << patched.body;
    EXPECT_EQ(json::parse(patched.body)["acProfs"][0]["eass"][0]["easId"], "film.example.com");
    EXPECT_EQ(call("PUT", uri, subscription, other).status, 200);
    EXPECT_EQ(call("DELETE", uri, nullptr, other).status, 204);
    EXPECT_EQ(call("GET", uri, nullptr, other).status, 404);
}

TEST_F(Ecs, APartnerIsAskedWhenNoServerHereServesThePhone) {
    start({{"partners",
            {{{"name", "north"},
              {"ecs_base_url", outside_base},
              {"federation_id", "north-south"},
              {"provider", "north"},
              {"networks", {kPlmn}},
              {"offers", {{"edge-north", {"film.example.com"}}}}}}}});
    ASSERT_EQ(add(harbour()).status, 201);
    const json game{{"acProfs", {client_of("game.example.com")}},
                    {"locInf", {{"userLocation", at("000001")}}}};
    const json film{{"acProfs", {client_of("film.example.com")}},
                    {"locInf", {{"userLocation", at("000001")}}}};
    EXPECT_EQ(ask(game).status, 200);
    EXPECT_TRUE(asked_partner.empty()) << "we have one ourselves";
    EXPECT_EQ(ask(film).status, 204) << "the partner has none either";
    ASSERT_EQ(asked_partner.size(), 1U);
    EXPECT_EQ(asked_partner[0].at("fedInfo")[0].at("federationId"), "north-south");
    EXPECT_EQ(asked_partner[0].at("locInfo").at("userLocation"), at("000001"));
    EXPECT_EQ(asked_partner[0].at("acProfs")[0].at("eass")[0].at("easId"), "film.example.com");

    partner_has = {{"ednConInfo", {{"dnn", "edge-north"}}},
                   {"eess", {{{"eesId", "ees-north"}, {"endPt", {{"uri", "https://n.test"}}}}}}};
    const auto found = ask(film);
    ASSERT_EQ(found.status, 200) << found.body;
    EXPECT_EQ(servers_in(json::parse(found.body)), Names{"ees-north"});

    const auto discover = [&](json body) {
        body["ecsAddr"] = {{"uri", "https://asking.test"}};
        return call("POST", "/eecs-ecsdiscovery/v1/ecs-info/discover", body);
    };
    const auto partners = discover({{"acProfs", {client_of("film.example.com")}}});
    ASSERT_EQ(partners.status, 200) << partners.body;
    const auto info = json::parse(partners.body)["ecsInfo"][0]["ecs"];
    EXPECT_EQ(info["ecspId"], "north");
    EXPECT_EQ(info["endPt"]["uri"], outside_base);
    EXPECT_EQ(discover({{"acProfs", {client_of("game.example.com")}}}).status, 404);
    EXPECT_EQ(discover({{"notifUri", "https://a.test"}}).status, 400);
}

TEST_F(Ecs, AGroupOfPhonesHasOneCommonServer) {
    start();
    const std::string bindings = "/eecs-eim/v1/bindings";
    json binding{{"appGroupId", "team-1"},
                 {"easId", "game.example.com"},
                 {"easEndpoints", {{{"uri", "https://first.test"}}}},
                 {"ednInfo", {{"dnn", "edge"}}}};
    const auto store = [&](const json& what, const std::string& token) {
        return call("POST", bindings, {{"requestorId", "ees"}, {"binding", what}}, token);
    };
    const auto find = [&](const std::string& more, const std::string& token) {
        return call(
            "GET", bindings + "?requestor-id=ees&eas-id=game.example.com" + more, nullptr, token);
    };
    EXPECT_EQ(store(binding, mine).status, 404) << "it is not registered";
    EXPECT_EQ(find("&app-group-id=team-1", mine).status, 403);
    const auto registered = add(harbour());
    ASSERT_EQ(registered.status, 201);
    ASSERT_EQ(add(airport(), other).status, 201);

    EXPECT_EQ(find("&app-group-id=team-1", mine).status, 204);
    const auto created = store(binding, mine);
    ASSERT_EQ(created.status, 201) << created.body;
    const auto uri = location_of(created);
    auto second = binding;
    second["easEndpoints"] = {{{"uri", "https://second.test"}}};
    const auto refused = store(second, other);
    ASSERT_EQ(refused.status, 403) << refused.body;
    const auto problem = json::parse(refused.body);
    EXPECT_EQ(problem.at("cause"), "EXISTING_COMMON_EAS");
    EXPECT_EQ(problem.at("easEndpoints"), binding.at("easEndpoints"));
    const auto found = find("&app-group-id=team-1", other);
    ASSERT_EQ(found.status, 200) << found.body;
    EXPECT_EQ(json::parse(found.body).at("binding"), binding);
    EXPECT_EQ(find("", mine).status, 400);
    EXPECT_EQ(find("&app-group-id=team-1&eas-bdl-id=b", mine).status, 204);
    second["ednInfo"]["dnn"] = "other-edge";
    EXPECT_EQ(store(second, other).status, 201) << "in another data network";
    second["commEasBdlInfo"] = {{"easIdsList", {"a"}}, {"easEndpoints", {{"b", {{"fqdn", "b"}}}}}};
    EXPECT_EQ(store(second, other).status, 400);

    EXPECT_EQ(call("DELETE", uri, nullptr, other).status, 403);
    const json moved{{"easEndpoints", {{{"uri", "https://moved.test"}}}}};
    EXPECT_EQ(call("PATCH", uri, moved).status, 415);
    const auto patched = call("PATCH", uri, moved, mine, "application/merge-patch+json");
    ASSERT_EQ(patched.status, 200) << patched.body;
    EXPECT_EQ(json::parse(patched.body).at("easEndpoints"), moved.at("easEndpoints"));
    auto renamed = binding;
    renamed["appGroupId"] = "team-2";
    EXPECT_EQ(call("PUT", uri, renamed).status, 400);
    EXPECT_EQ(call("PUT", uri, binding).status, 200);
    restart();
    EXPECT_EQ(call("GET", uri).status, 200) << "it is kept";

    // The server that stored it goes away.
    ASSERT_EQ(call("DELETE", location_of(registered)).status, 204);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return call("GET", uri).status == 404; }, 15s));
}

} // namespace
