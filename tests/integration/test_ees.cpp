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
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "charging.hpp"
#include "clients.hpp"
#include "discovery.hpp"
#include "registrations.hpp"
#include "scripted_bss.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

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
    EXPECT_EQ(ees::filter_error(asking({{"appGroupProfile", {{"appGrpId", "x"}}}})),
              "easDiscoveryFilter/appGroupProfile");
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
        change(cfg);
        std::ofstream(config) << cfg.dump(2);
        if (!nrf_.has_value()) {
            nrf_.emplace(NRF_PATH);
            nf_test::wait_tcp_listening(7777);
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
    }

    static std::string token_of(const std::string& instance_id) {
        nf_test::register_test_nf(instance_id, "AF");
        http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" + instance_id +
                   "&scope=eees-easregistration%20eees-easdiscovery%20eees-eecregistration&"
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
        return resp.has_value() ? *resp : http2::ClientResponse{};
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

} // namespace
