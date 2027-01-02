// ADR-1088, step A: groups, profiles and service data of vertical applications. First the rules,
// then the real seal with the real nrf over mTLS with OAuth2; its groups outlive a restart.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "TS29549_SS_GroupManagement.hpp"
#include "enabler_peers.hpp"
#include "groups.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "val_services.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

struct Memory : nf_config::StateMap {
    void put(const std::string& key, const std::string& value) override { kept[key] = value; }
    void remove(const std::string& key) override { kept.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {kept.begin(), kept.end()};
    }
    std::map<std::string, std::string> kept;
};

json user(const std::string& id) {
    return {{"valUserId", id}};
}
// The bus company has the service buses, the city has buses and trams.
json services_setting(const std::string& company, const std::string& city) {
    return {
        {{"id", "buses"},
         {"servers", {company, city}},
         {"users",
          {{{"val_user_id", "ann"}, {"val_ue_id", "bus-1"}, {"profile", "driver"}},
           {{"val_ue_id", "bus-2"}, {"service_information", "line 8"}}}}},
        {{"id", "trams"},
         {"servers", {city}},
         {"users", {{{"val_user_id", "ann"}, {"profile", "inspector"}}, {{"val_user_id", "bo"}}}}}};
}
json group(const std::string& id, json more = json::object()) {
    json out{{"valGroupId", id}, {"valGrpConf", "channel 4"}};
    out.update(more);
    return out;
}

class SealGroups : public ::testing::Test {
protected:
    const seal::ValServices services_ =
        *seal::parse_val_services(services_setting("company", "city"));
    Memory memory_;
    seal::Groups groups_{memory_, 3, nullptr, "lan.example"};

    int created(const std::string& caller, const json& document) {
        const auto out = groups_.create(services_, caller, document);
        last_ = out.has_value() ? out->id : out.error().where;
        return out.has_value() ? 201 : out.error().status;
    }
    std::string last_; // the ID of the group, or what was wrong
};

TEST_F(SealGroups, OnlyWhoActsForTheServicesMakesAGroup) {
    EXPECT_EQ(created("stranger", group("g1")), 403);
    EXPECT_EQ(created("company", group("g1", {{"valServiceIds", {"trams"}}})), 403);
    EXPECT_EQ(created("company", group("g1", {{"members", {user("ann")}}})), 201);
    EXPECT_EQ(groups_.read(services_, "company", last_)->at("valServiceIds"), json({"buses"}))
        << "the only service of the caller";
    EXPECT_EQ(created("city", group("g2")), 400) << "two services, and none is named";
    EXPECT_EQ(last_, "/valServiceIds");
}

TEST_F(SealGroups, AGroupHasUsersOfItsServicesOnly) {
    const auto with = [&](json members) {
        return created("company", group("g1", {{"members", std::move(members)}}));
    };
    EXPECT_EQ(with({user("ann"), user("bo")}), 400) << "bo takes the tram";
    EXPECT_EQ(last_, "/members/1");
    EXPECT_EQ(with({user("ann"), user("ann")}), 400);
    EXPECT_EQ(with({json::object()}), 400);
    EXPECT_EQ(with({user("bus-1")}), 400) << "the ID of a phone is not that of a user";
    EXPECT_EQ(with({user("ann"), {{"valUeId", "bus-2"}}}), 201);
}

TEST_F(SealGroups, TheIdOfAGroupIsTheOnlyOneInAService) {
    EXPECT_EQ(created("company", group("g1")), 201);
    EXPECT_EQ(created("city", group("g1", {{"valServiceIds", {"buses", "trams"}}})), 403);
    EXPECT_EQ(created("city", group("g1", {{"valServiceIds", {"trams"}}})), 201);
    EXPECT_EQ(created("company", group("g2")), 201);
    EXPECT_EQ(created("company", group("g3")), 500) << "three are the most";
}

TEST_F(SealGroups, WhatIsNotOfferedIsSaid) {
    EXPECT_EQ(created("company", {{"valGroupId", "g1"}}), 400);
    EXPECT_EQ(last_, "/valGrpConf");
    EXPECT_EQ(created("company", group("g1", {{"com5GLanType", "IPV4"}})), 400);
    EXPECT_EQ(created("company", group("g1", {{"locInfo", json::object()}})), 400);
    EXPECT_EQ(created("company", group("g1", {{"suppFeat", "7"}, {"resUri", "x"}})), 201);
    const auto kept = *groups_.read(services_, "company", last_);
    EXPECT_EQ(kept.at("suppFeat"), "1");
    EXPECT_FALSE(kept.contains("resUri"));
}

TEST_F(SealGroups, ReadByOneServiceAndChangedByAll) {
    ASSERT_EQ(created("city", group("g1", {{"valServiceIds", {"buses", "trams"}}})), 201);
    const auto id = last_;
    EXPECT_TRUE(groups_.read(services_, "company", id).has_value());
    EXPECT_EQ(groups_.read(services_, "stranger", id).error().status, 403);
    EXPECT_EQ(groups_.change(services_, "company", id, {{"grpDesc", "x"}}).error().status, 403);
    EXPECT_EQ(groups_.remove(services_, "company", id).error().status, 403);
    const auto changed = groups_.change(services_, "city", id, {{"members", {user("bo")}}});
    ASSERT_TRUE(changed.has_value());
    EXPECT_EQ(changed->at("valGrpConf"), "channel 4");
    EXPECT_EQ(groups_.replace(services_, "city", id, group("g2")).error().where, "/valGroupId");
    EXPECT_EQ(groups_.change(services_, "city", id, {{"members", {user("eve")}}}).error().status,
              400);
    EXPECT_EQ(groups_.read(services_, "city", id)->at("members"), json({user("bo")}));
    EXPECT_EQ(groups_.list(services_, "company", "", "trams").size(), 1U);
    EXPECT_EQ(groups_.list(services_, "company", "g9", "").size(), 0U);
    EXPECT_EQ(groups_.list(services_, "stranger", "", "").size(), 0U);
    EXPECT_TRUE(groups_.remove(services_, "city", id).has_value());
    EXPECT_EQ(groups_.read(services_, "city", id).error().status, 404);
}

// The network's side of 5G LAN groups, by its URI.
struct Network : seal::LanGroups {
    tl::expected<std::string, seal::Refusal> create(const json& params) override {
        if (refuses) {
            return tl::make_unexpected(seal::Refusal{.status = 503, .why = "no", .where = ""});
        }
        at["lan-1"] = params;
        return "lan-1";
    }
    tl::expected<std::string, seal::Refusal> change(const std::string& uri,
                                                    const json& params) override {
        at.at(uri) = params;
        return uri;
    }
    tl::expected<void, seal::Refusal> remove(const std::string& uri, const json& params) override {
        EXPECT_EQ(at.at(uri), params);
        at.erase(uri);
        return {};
    }
    bool refuses = false;
    std::map<std::string, json> at;
};

constexpr const char* kSystem = "97a498e3-fc92-5c94-8986-0333d06e4e47";
// As services_setting(), and the buses have a 5G LAN. bus-2 has no number.
json with_lan(json setting) {
    setting[0]["lan"] = {
        {"dnn", "depot"}, {"sst", 1}, {"sd", "00000a"}, {"os_id", kSystem}, {"app_ids", {"doors"}}};
    setting[0]["users"][0]["gpsi"] = "msisdn-9997000001";
    setting[0]["users"].push_back({{"val_ue_id", "gate"}, {"gpsi", "msisdn-9997000002"}});
    return setting;
}

TEST(SealLan, AGroupIsMadeInTheNetworkWithItsMembers) {
    const auto services = *seal::parse_val_services(with_lan(services_setting("company", "city")));
    Memory memory;
    Network network;
    seal::Groups groups(memory, 1, &network, "lan.example");
    const json gate{{"valUeId", "gate"}};
    const auto wanted = [](json more) {
        more["com5GLanType"] = "ETHERNET";
        return group("g1", std::move(more));
    };
    const auto where = [&](const std::string& caller, const json& document) {
        return groups.create(services, caller, document).error().where;
    };
    EXPECT_EQ(where("company", wanted({})), "/members") << "nobody is in it";
    EXPECT_EQ(where("company", wanted({{"members", {{{"valUeId", "bus-2"}}}}})), "/members/0");
    EXPECT_EQ(where("city", wanted({{"valServiceIds", {"trams"}}, {"members", {user("ann")}}})),
              "/com5GLanType");
    auto unstructured = wanted({{"members", {user("ann")}}});
    unstructured["com5GLanType"] = "UNSTRUCTURED";
    EXPECT_EQ(where("company", unstructured), "/com5GLanType");
    network.refuses = true;
    EXPECT_EQ(
        groups.create(services, "company", wanted({{"members", {user("ann")}}})).error().status,
        503);
    EXPECT_TRUE(memory.kept.empty()) << "no group that the network does not have";
    network.refuses = false;

    const auto made = groups.create(services, "company", wanted({{"members", {user("ann")}}}));
    ASSERT_TRUE(made.has_value()) << made.error().why;
    const auto name = made->document.at("extGrpId").get<std::string>();
    EXPECT_TRUE(name.ends_with("@lan.example"));
    EXPECT_EQ(
        network.at.at("lan-1"),
        json({{"exterGroupId", name},
              {"sessionType", "ETHERNET"},
              {"dnn", "depot"},
              {"snssai", {{"sst", 1}, {"sd", "00000a"}}},
              {"gpsis", {{"msisdn-9997000001", "msisdn-9997000001"}}},
              {"appDesps", {{kSystem, {{"osId", kSystem}, {"appIds", {{"doors", "doors"}}}}}}}}));
    ASSERT_TRUE(groups.change(services, "company", made->id, {{"members", {user("ann"), gate}}})
                    .has_value());
    EXPECT_EQ(network.at.at("lan-1").at("gpsis").size(), 2U);
    EXPECT_EQ(
        groups.change(services, "company", made->id, {{"com5GLanType", "IPV4"}}).error().where,
        "/com5GLanType");
    ASSERT_TRUE(
        groups.change(services, "company", made->id, {{"com5GLanType", nullptr}}).has_value());
    EXPECT_TRUE(network.at.empty()) << "the group stays, its LAN goes";
    ASSERT_TRUE(
        groups.change(services, "company", made->id, {{"com5GLanType", "IPV4"}}).has_value());
    ASSERT_TRUE(groups.remove(services, "company", made->id).has_value());
    EXPECT_TRUE(network.at.empty());
}

TEST(SealServices, ProfilesAndServiceData) {
    const auto services = *seal::parse_val_services(services_setting("company", "city"));
    const auto of_ann = seal::profiles(services, {"buses"}, user("ann"));
    ASSERT_EQ(of_ann.size(), 1U);
    EXPECT_EQ(of_ann[0], json({{"profileInformation", "driver"}, {"valTgtUe", user("ann")}}));
    EXPECT_EQ(seal::profiles(services, {"buses", "trams"}, user("ann")).size(), 2U);
    EXPECT_EQ(seal::profiles(services, {"buses"}, user("bo")), json::array());

    EXPECT_EQ(seal::service_data(services, {}, {"ann"}, {}),
              json({{{"valTgtUe", user("ann")}, {"valServIds", {"buses", "trams"}}}}));
    EXPECT_EQ(seal::service_data(services, {"bus-2"}, {}, {"buses"}),
              json({{{"valTgtUe", {{"valUeId", "bus-2"}}},
                     {"valServIds", {"buses"}},
                     {"valServSpecInfo", "line 8"}}}));
    EXPECT_EQ(seal::service_data(services, {}, {}, {}).size(), 3U);
    EXPECT_EQ(seal::service_data(services, {"bus-2"}, {}, {"trams"}), json::array());
}

TEST(SealServices, ASettingThatCannotBeIsRefused) {
    const auto wrong = [](const char* text) {
        return !seal::parse_val_services(json::parse(text)).has_value();
    };
    EXPECT_TRUE(wrong(R"([{"id": "a", "servers": []}, {"id": "a", "servers": []}])"));
    EXPECT_TRUE(wrong(R"([{"id": "a", "servers": [""]}])"));
    EXPECT_TRUE(wrong(R"([{"id": "a"}])"));
    EXPECT_TRUE(wrong(R"([{"id": "a", "servers": [], "users": [{"profile": "x"}]}])"));
    EXPECT_TRUE(wrong(R"([{"id": "a", "servers": [], "users": [{"val_user_id": "x"},
                                                              {"val_user_id": "x"}]}])"));
    EXPECT_FALSE(wrong("[]"));
}

std::string token_of(const std::string& instance_id) {
    nf_test::register_test_nf(instance_id, "AF");
    http2::ClientRequest req;
    req.method = "POST";
    req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body = "grant_type=client_credentials&nfInstanceId=" + instance_id +
               "&scope=ss-gm%20ss-upr%20ss-vsd&targetNfType=AF";
    const auto resp = nf_test::test_af_client().send(req);
    return resp.has_value() && resp->status == 200
               ? json::parse(resp->body).at("access_token").get<std::string>()
               : "";
}

// A Valkey without groups of an earlier run; empty: there is none.
std::string clean_valkey() {
    const char* env = std::getenv("SEAL_REDIS_URL");
    const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
    try {
        sw::redis::Redis redis(url);
        std::vector<std::string> keys;
        redis.keys("seal-test*", std::back_inserter(keys));
        for (const auto& key : keys) {
            redis.del(key);
        }
    } catch (const std::exception&) {
        return "";
    }
    return url;
}

// Makes the seal programs started after this use these settings.
void settings_of_seal(const std::string& valkey,
                      const json& services,
                      const json& servers,
                      const json& more = json::object()) {
    std::ifstream in(std::string(CONFIG_TEMPLATES) + "/seal.json");
    auto config = json::parse(in);
    config["state_name"] = "seal-test";
    config["redis_url"] = valkey;
    config["val_services"] = services;
    config["seal_servers"] = servers;
    config.merge_patch(more);
    const auto file = std::string(::testing::TempDir()) + "seal-test.json";
    std::ofstream(file) << config.dump();
    ::setenv("SEAL_CONFIG_FILE", file.c_str(), 1);
}

// Requests as an application server.
class Asker {
public:
    http2::ClientResponse operator()(const std::string& token,
                                     const std::string& method,
                                     const std::string& target,
                                     const json& body = json(),
                                     const char* type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = target.starts_with("https:") ? target : "https://127.0.0.1:7861" + target;
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        return resp ? *resp : http2::ClientResponse{};
    }

private:
    http2::Client client_{http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                           .key_path = CERTS_DIR "/af/key.pem",
                                           .ca_path = CERTS_DIR "/ca/ca.crt",
                                           .verify = {}}};
};

TEST(Seal, GroupsProfilesAndServiceDataOfARealServer) {
    const auto url = clean_valkey();
    if (url.empty()) {
        GTEST_SKIP() << "no Valkey";
    }
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    const std::string other_id = "6c9e5f3a-1d2b-4c8e-9a10-000000001088";
    const auto company = token_of(nf_test::kTestAfInstanceId);
    const auto stranger = token_of(other_id);
    ASSERT_FALSE(company.empty());
    ASSERT_FALSE(stranger.empty());

    settings_of_seal(url, services_setting(nf_test::kTestAfInstanceId, "city"), {other_id});
    std::optional<nf_test::SpawnedProcess> seal(std::in_place, SEAL_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    EXPECT_TRUE(nf_test::wait_registered("AF", "ss-gm"));

    Asker ask;
    const std::string groups = "/ss-gm/v1/group-documents";
    EXPECT_EQ(ask("", "GET", groups).status, 401);
    EXPECT_EQ(ask(stranger, "POST", groups, group("g1")).status, 403);
    EXPECT_EQ(ask(company, "POST", groups, {{"grpDesc", "no ID"}}).status, 400);
    const auto made =
        ask(company, "POST", groups, group("g1", {{"members", {user("ann")}}, {"suppFeat", "1"}}));
    ASSERT_EQ(made.status, 201) << made.body;
    const auto at = made.headers.find("location")->second;
    EXPECT_EQ(json::parse(made.body).at("resUri"), at);

    EXPECT_EQ(ask(company, "PATCH", at, {{"grpDesc", "line 4"}}).status, 415);
    const auto patched =
        ask(company, "PATCH", at, {{"grpDesc", "line 4"}}, "application/merge-patch+json");
    ASSERT_EQ(patched.status, 200) << patched.body;

    seal.reset(); // groups outlive a restart
    seal.emplace(SEAL_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    ::unsetenv("SEAL_CONFIG_FILE");
    const auto read = ask(company, "GET", at);
    ASSERT_EQ(read.status, 200) << read.body;
    EXPECT_EQ(json::parse(read.body).at("grpDesc"), "line 4");
    EXPECT_EQ(json::parse(ask(company, "GET", at + "?group-members=true").body),
              json({{"valGroupId", "g1"}, {"members", {user("ann")}}}));
    EXPECT_EQ(ask(company, "GET", at + "?group-members=yes").status, 400);
    EXPECT_EQ(json::parse(ask(company, "GET", groups + "?val-group-id=g1").body).size(), 1U);
    EXPECT_EQ(json::parse(ask(stranger, "GET", groups).body), json::array());
    EXPECT_EQ(ask(stranger, "GET", at).status, 403);

    const std::string profiles = "/ss-upr/v1/val-services";
    const std::string ann = "?val-tgt-ue=%7B%22valUserId%22%3A%22ann%22%7D";
    EXPECT_EQ(ask(company, "GET", profiles).status, 400);
    EXPECT_EQ(json::parse(ask(company, "GET", profiles + ann).body).at(0).at("profileInformation"),
              "driver");
    EXPECT_EQ(ask(company, "GET", profiles + ann + "&val-service-id=trams").status, 403);
    EXPECT_EQ(ask(stranger, "GET", profiles + ann).status, 403);

    const std::string data = "/ss-vsd/v1/val-servdata?val-tgt-users=ann&val-tgt-users=bo";
    EXPECT_EQ(ask(company, "GET", data).status, 403) << "no SEAL server";
    EXPECT_EQ(json::parse(ask(stranger, "GET", data).body).at("valServData").size(), 2U);

    EXPECT_EQ(ask(company, "DELETE", at).status, 204);
    EXPECT_EQ(ask(company, "DELETE", at).status, 404);
}

// The group is in the subscriber data, and goes with its members. Real nrf, udr, udm, nef and seal.
TEST(Seal, AFiveGLanGroupIsInTheSubscriberData) {
    const auto url = clean_valkey();
    if (url.empty()) {
        GTEST_SKIP() << "no Valkey";
    }
    settings_of_seal(
        url, with_lan(services_setting(nf_test::kTestAfInstanceId, "city")), json::array());
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::SpawnedProcess udm(UDM_PATH);
    std::optional<nf_test::SpawnedProcess> nef(std::in_place, NEF_PATH);
    nf_test::SpawnedProcess seal(SEAL_PATH);
    ::unsetenv("SEAL_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    ASSERT_TRUE(nf_test::wait_registered("UDR", "nudr-dr"));
    ASSERT_TRUE(nf_test::wait_registered("UDM", "nudm-pp"));
    nf_test::attach_test_tokens(nf_test::test_af_client());
    const auto at_udm = [&](const std::string& name) {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:7780/nudm-pp/v1/5g-vn-groups/" +
                  sbi_core::uri::encode_path_segment(name);
        const auto resp = nf_test::test_af_client().send(req);
        return resp && resp->status == 200 ? json::parse(resp->body) : json();
    };
    Asker ask;
    const auto token = token_of(nf_test::kTestAfInstanceId);
    const std::string groups = "/ss-gm/v1/group-documents";
    http2::ClientResponse made;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            made = ask(token,
                       "POST",
                       groups,
                       group("g1", {{"com5GLanType", "IPV4"}, {"members", {user("ann")}}}));
            return made.status == 201;
        },
        std::chrono::seconds(20)))
        << made.body;
    const auto at = made.headers.find("location")->second;
    const auto name = json::parse(made.body).at("extGrpId").get<std::string>();
    auto there = at_udm(name);
    ASSERT_FALSE(there.is_null());
    EXPECT_EQ(there.at("members"), json({"msisdn-9997000001"}));
    EXPECT_EQ(there.at("afInstanceId"), "seal");
    EXPECT_EQ(there.at("5gVnGroupData"),
              json({{"dnn", "depot"},
                    {"sNssai", {{"sst", 1}, {"sd", "00000a"}}},
                    {"pduSessionTypes", {"IPV4"}},
                    {"appDescriptors", {{{"osId", kSystem}, {"appId", "doors"}}}}}));

    const auto changed = ask(
        token, "PATCH", at, {{"members", {{{"valUeId", "gate"}}}}}, "application/merge-patch+json");
    ASSERT_EQ(changed.status, 200) << changed.body;
    EXPECT_EQ(at_udm(name).at("members"), json({"msisdn-9997000002"}));

    // Another application function may not take the group.
    http2::ClientRequest theft;
    theft.method = "POST";
    theft.url = "https://127.0.0.1:7790/3gpp-5glan-pp/v1/thief/subscriptions";
    theft.headers.emplace("content-type", "application/json");
    theft.body = json{{"suppFeat", "0"},
                      {"5gLanParams",
                       {{"exterGroupId", name},
                        {"sessionType", "IPV4"},
                        {"dnn", "depot"},
                        {"snssai", {{"sst", 1}}},
                        {"gpsis", {{"1", "msisdn-9997000009"}}},
                        {"appDesps", {{"1", {{"osId", kSystem}, {"appIds", {{"1", "x"}}}}}}}}}}
                     .dump();
    const auto refused = nf_test::test_af_client().send(theft);
    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(refused->status, 403) << refused->body;
    EXPECT_EQ(at_udm(name).at("members"), json({"msisdn-9997000002"}));

    nef.reset(); // the network cannot be reached: the group stays, here and there
    EXPECT_EQ(ask(token, "DELETE", at).status, 503);
    EXPECT_EQ(ask(token, "GET", at).status, 200);
    EXPECT_FALSE(at_udm(name).is_null());
    nef.emplace(NEF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7790));
    const auto ended = ask(token, "DELETE", at);
    EXPECT_EQ(ended.status, 204) << ended.body;
    EXPECT_TRUE(at_udm(name).is_null());
}

// TS 32.254 5.4.2.6: the application pays for each request, at the price of the API.
TEST(Seal, EachRequestIsCharged) {
    const auto url = clean_valkey();
    if (url.empty()) {
        GTEST_SKIP() << "no Valkey";
    }
    boost::asio::io_context ioc;
    http2::Server chf(ioc,
                      "127.0.0.1",
                      0,
                      http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                       .key_path = CERTS_DIR "/hello-nf/key.pem",
                                       .ca_path = CERTS_DIR "/ca/ca.crt",
                                       .verify = {}});
    std::mutex mutex;
    std::vector<json> charged;
    chf.add_route(
        "POST", "/nchf-convergedcharging/v3/chargingdata", [&](const http2::Request& req) {
            const std::lock_guard lock(mutex);
            charged.push_back(json::parse(req.body));
            return http2::Response::json(201, json{{"invocationSequenceNumber", 1}}.dump());
        });
    chf.start();
    const std::jthread serving([&ioc] { ioc.run(); });
    struct Stop {
        boost::asio::io_context& ioc;
        ~Stop() { ioc.stop(); }
    } const stop{ioc};
    settings_of_seal(url,
                     services_setting(nf_test::kTestAfInstanceId, "city"),
                     json::array(),
                     {{"exposure_charging",
                       {{"enabled", true},
                        {"chf_base_url", "https://127.0.0.1:" + std::to_string(chf.local_port())},
                        {"rating_groups", {{"ss-gm", 23}}}}}});
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    ASSERT_TRUE(nf_test::register_chf());
    nf_test::SpawnedProcess seal(SEAL_PATH);
    ::unsetenv("SEAL_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    EXPECT_TRUE(nf_test::wait_registered("AF", "ss-gm"));
    Asker ask;
    const auto made =
        ask(token_of(nf_test::kTestAfInstanceId), "POST", "/ss-gm/v1/group-documents", group("g1"));
    ASSERT_EQ(made.status, 201) << made.body;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex);
            return !charged.empty();
        },
        std::chrono::seconds(10)));
    const std::lock_guard lock(mutex);
    EXPECT_EQ(charged[0].at("nEFChargingInformation").at("aPIName"), "ss-gm");
    EXPECT_FALSE(charged[0].at("subscriberIdentifier").get<std::string>().empty());
    const auto& usage = charged[0].at("multipleUnitUsage")[0];
    EXPECT_EQ(usage.at("ratingGroup"), 23);
    EXPECT_EQ(usage.at("usedUnitContainer")[0].at("serviceSpecificUnits"), 1);
}

} // namespace
