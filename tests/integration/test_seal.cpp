// ADR-1088, step A: groups, profiles and service data of vertical applications. First the rules,
// then the real seal with the real nrf over mTLS with OAuth2; its groups outlive a restart.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <vector>

#include "TS29549_SS_GroupManagement.hpp"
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
    seal::Groups groups_{memory_, 3};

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

TEST(Seal, GroupsProfilesAndServiceDataOfARealServer) {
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
        GTEST_SKIP() << "no Valkey at " << url;
    }
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    const std::string other_id = "6c9e5f3a-1d2b-4c8e-9a10-000000001088";
    const auto company = token_of(nf_test::kTestAfInstanceId);
    const auto stranger = token_of(other_id);
    ASSERT_FALSE(company.empty());
    ASSERT_FALSE(stranger.empty());

    std::ifstream in(std::string(CONFIG_TEMPLATES) + "/seal.json");
    auto config = json::parse(in);
    config["state_name"] = "seal-test";
    config["redis_url"] = url;
    config["val_services"] = services_setting(nf_test::kTestAfInstanceId, "city");
    config["seal_servers"] = {other_id};
    const auto file = std::string(::testing::TempDir()) + "seal-test.json";
    std::ofstream(file) << config.dump();
    ::setenv("SEAL_CONFIG_FILE", file.c_str(), 1);
    std::optional<nf_test::SpawnedProcess> seal(std::in_place, SEAL_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    EXPECT_TRUE(nf_test::wait_registered("AF", "ss-gm"));

    http2::Client client(http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                          .key_path = CERTS_DIR "/af/key.pem",
                                          .ca_path = CERTS_DIR "/ca/ca.crt",
                                          .verify = {}});
    const auto ask = [&](const std::string& token,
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
        const auto resp = client.send(req);
        return resp ? *resp : http2::ClientResponse{};
    };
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

} // namespace
