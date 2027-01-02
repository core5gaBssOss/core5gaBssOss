// ADR-1092, step E of SEAL: users that applications bring, and their keys.

#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <optional>
#include <string>

#include "keys.hpp"
#include "own_users.hpp"
#include "seal_testing.hpp"
#include "spawn_guard.hpp"
#include "val_services.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace seal_testing;

json users_of_buses(const json& targets) {
    return {{"valSvcConf", json::array({{{"valServiceId", "buses"}, {"idList", targets}}})}};
}
const json kCat{{"valUserId", "cat"}};

TEST(SealOwnUsers, ComeNextToThoseOfTheOperator) {
    const auto operators = *seal::parse_val_services(services_with_phones("company", "city"));
    Memory state;
    std::optional<seal::OwnUsers> users(
        std::in_place, state, seal::OwnUsers::Limits{.most = 2, .most_users = 3});
    const auto status = [&](const std::string& caller, const json& content) {
        const auto made = users->create(operators, caller, content);
        return made.has_value() ? 201 : made.error().status;
    };
    EXPECT_EQ(status("stranger", users_of_buses({kCat})), 403);
    EXPECT_EQ(status("company", users_of_buses({json::object()})), 400);
    EXPECT_EQ(status("company", users_of_buses({kCat, kCat, kCat, kCat})), 403) << "too many";
    const auto made = users->create(operators, "company", users_of_buses({kCat, user("ann")}));
    ASSERT_TRUE(made.has_value());

    const auto all = users->with(operators);
    const auto* buses = seal::find_service(all, "buses");
    ASSERT_NE(buses->find(kCat), nullptr);
    EXPECT_EQ(buses->find(user("ann"))->gpsi, kAnn) << "as the operator has it";
    EXPECT_EQ(buses->users.size(), 3U);
    EXPECT_EQ(seal::find_service(all, "trams")->find(kCat), nullptr);

    EXPECT_EQ(users->read("city", made->id).error().status, 403);
    EXPECT_EQ(users->list("company", {}).size(), 1U);
    EXPECT_EQ(users->list("company", {"other"}).size(), 0U);
    users.emplace(state, seal::OwnUsers::Limits{.most = 2, .most_users = 3}); // a restart
    EXPECT_NE(seal::find_service(users->with(operators), "buses")->find(kCat), nullptr);

    auto without = operators;
    without[0].servers.erase("company"); // the operator ends its contract
    EXPECT_EQ(seal::find_service(users->with(without), "buses")->find(kCat), nullptr);

    ASSERT_TRUE(
        users->replace(operators, "company", made->id, users_of_buses({user("dan")})).has_value());
    EXPECT_EQ(seal::find_service(users->with(operators), "buses")->find(kCat), nullptr);
    ASSERT_TRUE(users->end("company", made->id).has_value());
    EXPECT_EQ(seal::find_service(users->with(operators), "buses")->users.size(), 2U);
}

class SealKeys : public ::testing::Test {
protected:
    static constexpr aka_crypto::Aes256Key kKek{1, 2, 3};
    static inline const std::string kSecret = "bm90IGZvciBvdGhlcnM=";
    static json request(const std::string& payload, const json& target = nullptr) {
        json out{{"skmcUri", "https://company/keys"},
                 {"valServiceId", "buses"},
                 {"payloadId", "p1"},
                 {"payload", payload}};
        if (!target.is_null()) {
            out["valTgtUe"] = target;
        }
        return out;
    }
    seal::Keys::Settings settings_{.server_id = "https://seal", .most = 2, .largest = 100};
    seal::ValServices services_ =
        *seal::parse_val_services(services_with_phones("company", "city"));
    Memory state_;
    std::optional<seal::Keys> keys_{std::in_place, state_, settings_, kKek};
};

TEST_F(SealKeys, OnlyTheServersOfAServiceGetThem) {
    EXPECT_EQ(keys_->put(services_, "stranger", request(kSecret)).error().status, 403);
    EXPECT_EQ(keys_->put(services_, "company", request("")).error().status, 400);
    EXPECT_EQ(keys_->put(services_, "company", request(std::string(101, 'A'))).error().status, 400);
    EXPECT_EQ(keys_->put(services_, "company", request(kSecret, kCat)).error().status, 404);
    const auto put = keys_->put(services_, "company", request(kSecret, user("ann")));
    ASSERT_TRUE(put.has_value());
    EXPECT_EQ(*put,
              json({{"skmcUri", "https://company/keys"},
                    {"valServiceId", "buses"},
                    {"skmsId", "https://seal"},
                    {"valTgtUe", user("ann")},
                    {"payloadId", "p1"}}))
        << "the key is not in the answer";

    EXPECT_EQ(keys_->get(services_, "stranger", "buses", user("ann")).error().status, 403);
    EXPECT_EQ(keys_->get(services_, "city", "buses", nullptr).error().status, 404);
    const auto got = keys_->get(services_, "city", "buses", user("ann"));
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(got->at("keyInfo"), kSecret);
    EXPECT_EQ(got->at("valTgtUe"), user("ann"));
}

TEST_F(SealKeys, AreStoredEncrypted) {
    ASSERT_TRUE(keys_->put(services_, "company", request(kSecret)).has_value());
    ASSERT_TRUE(keys_->put(services_, "company", request(kSecret, user("ann"))).has_value());
    ASSERT_EQ(state_.kept.size(), 2U);
    for (const auto& [name, sealed] : state_.kept) {
        EXPECT_EQ(sealed.find(kSecret), std::string::npos);
    }
    keys_.emplace(state_, settings_, kKek); // a restart
    EXPECT_TRUE(keys_->get(services_, "city", "buses", nullptr).has_value());
    keys_.emplace(state_, settings_, aka_crypto::Aes256Key{9}); // another key file
    EXPECT_EQ(keys_->get(services_, "city", "buses", nullptr).error().status, 500);
    std::swap(state_.kept.begin()->second, state_.kept.rbegin()->second); // somebody moves them
    keys_.emplace(state_, settings_, kKek);
    EXPECT_EQ(keys_->get(services_, "city", "buses", nullptr).error().status, 500);
}

TEST_F(SealKeys, ThoseOfFormerUsersMakeRoom) {
    const json bus{{"valUeId", "bus-2"}};
    ASSERT_TRUE(keys_->put(services_, "company", request(kSecret)).has_value());
    ASSERT_TRUE(keys_->put(services_, "company", request(kSecret, user("ann"))).has_value());
    EXPECT_EQ(keys_->put(services_, "company", request(kSecret, bus)).error().status, 500);
    ASSERT_TRUE(keys_->put(services_, "company", request("bmV3", user("ann"))).has_value());
    auto later = services_;
    later[0].users.erase(later[0].users.begin()); // ann leaves the company
    EXPECT_TRUE(keys_->put(later, "company", request(kSecret, bus)).has_value());
    EXPECT_EQ(keys_->get(services_, "city", "buses", user("ann")).error().status, 404);
}

// A company brings its own user with a key and makes a group with them, with the real nrf and seal.
TEST(Seal, ACompanyBringsItsUsersAndTheirKeys) {
    const auto url = clean_valkey();
    if (url.empty()) {
        GTEST_SKIP() << "no Valkey";
    }
    const auto kek_file = std::string(::testing::TempDir()) + "seal-test.kek";
    std::ofstream(kek_file) << std::string(64, 'a');
    settings_of_seal(url,
                     services_setting(nf_test::kTestAfInstanceId, "city"),
                     json::array(),
                     {{"nef_base_url", ""}, {"keys_kek_file", kek_file}});
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    std::optional<nf_test::SpawnedProcess> seal(std::in_place, SEAL_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    EXPECT_TRUE(nf_test::wait_registered("AF", "ss-kir"));
    Asker ask;
    const auto token = token_of(nf_test::kTestAfInstanceId);
    const auto team = group("team", {{"members", {kCat}}});
    EXPECT_EQ(ask(token, "POST", "/ss-gm/v1/group-documents", team).status, 403)
        << "nobody knows this user yet";

    const auto made = ask(token, "POST", "/ss-ipp/v1/configurations", users_of_buses({kCat}));
    ASSERT_EQ(made.status, 201) << made.body;
    const auto at = made.headers.find("location")->second;
    const auto grouped = ask(token, "POST", "/ss-gm/v1/group-documents", team);
    EXPECT_EQ(grouped.status, 201) << grouped.body;
    EXPECT_EQ(json::parse(ask(token, "GET", "/ss-ipp/v1/configurations").body).size(), 1U);
    EXPECT_EQ(ask(token, "GET", "/ss-ipp/v1/configurations?val-server-id=city").status, 403);

    const auto set = ask(token,
                         "POST",
                         "/ss-kpp/v1/request",
                         {{"skmcUri", "https://company/keys"},
                          {"valServiceId", "buses"},
                          {"valTgtUe", kCat},
                          {"payload", "bm90IGZvciBvdGhlcnM="}});
    ASSERT_EQ(set.status, 200) << set.body;
    seal.reset();
    seal.emplace(SEAL_PATH);
    ::unsetenv("SEAL_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    const std::string records = "/ss-kir/v1/key-records?val-service-id=buses";
    const auto of_cat = records + "&val-tgt-ue=" + sbi_core::uri::encode_path_segment(kCat.dump());
    const auto key = ask(token, "GET", of_cat);
    ASSERT_EQ(key.status, 200) << key.body;
    EXPECT_EQ(json::parse(key.body).at("keyInfo"), "bm90IGZvciBvdGhlcnM=");
    EXPECT_EQ(ask(token, "GET", records).status, 404);
    EXPECT_EQ(ask(token, "GET", "/ss-kir/v1/key-records").status, 400);

    EXPECT_EQ(ask(token,
                  "PATCH",
                  at,
                  users_of_buses({{{"valUserId", "dan"}}}),
                  "application/merge-patch+json")
                  .status,
              200);
    EXPECT_EQ(ask(token, "GET", of_cat).status, 404) << "no user any more";
    EXPECT_EQ(ask(token, "DELETE", at).status, 204);
    EXPECT_EQ(ask(token, "GET", at).status, 404);
}

} // namespace
